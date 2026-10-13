/* SPDX-License-Identifier: MIT */
/* A self-contained assembler for the GFX11 subset of AMDHSA kernels that
 * amdoss emits. Encodings follow the GFX11 ISA and were checked byte-for-byte
 * against llvm-mc for gfx1151 (tests/asm_encode.c). No clang, ld.lld, or other
 * external tool is required. */
#include <amdoss/asm.h>

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_OPERANDS = 8, MAX_LINE = 512 };

enum op_kind { OP_NONE, OP_VGPR, OP_VPAIR, OP_SGPR, OP_SPAIR, OP_LITERAL, OP_LABEL };

struct operand {
    enum op_kind kind;
    uint32_t value;
    char text[64];
};

/* Trailing instruction modifiers, parsed out of the operand text first. */
struct mods {
    uint32_t glc, slc, dlc, gds, offen, idxen;
    long long offset;              /* offset:N */
    uint32_t offset0, offset1;     /* offset0:N offset1:N (DS two-address forms) */
};

static void skip_space(const char **p) { while (**p == ' ' || **p == '\t') ++(*p); }

static int next_token(const char **p, char *out, size_t out_size) {
    skip_space(p);
    if (!**p) return -EINVAL;
    size_t n = 0;
    while (**p && **p != ',' && **p != '|') { if (n + 1 < out_size) out[n++] = **p; ++(*p); }
    while (n && (out[n - 1] == ' ' || out[n - 1] == '\t')) --n;
    out[n] = 0;
    if (**p == ',' || **p == '|') ++(*p);
    return n ? 0 : -EINVAL;
}

struct sreg_name { const char *name; uint32_t code; };
static const struct sreg_name sreg_names[] = {
    { "vcc_lo", 106 }, { "vcc_hi", 107 }, { "vcc", 106 },
    { "exec_lo", 126 }, { "exec_hi", 127 }, { "exec", 126 },
    { "m0", 125 }, { "null", 124 },
    { "flat_scratch_lo", 104 }, { "flat_scratch_hi", 105 },
    { "xnack_mask_lo", 102 }, { "xnack_mask_hi", 103 },
};

static int named_sgpr(const char *name, uint32_t *out) {
    for (size_t i = 0; i < sizeof(sreg_names) / sizeof(sreg_names[0]); ++i)
        if (strcmp(name, sreg_names[i].name) == 0) { *out = sreg_names[i].code; return 0; }
    return -ENOENT;
}

static int parse_operand(const char *tok, struct operand *out) {
    memset(out, 0, sizeof(*out));
    if (strlen(tok) >= sizeof(out->text)) return -ENAMETOOLONG;
    snprintf(out->text, sizeof(out->text), "%s", tok);
    if (tok[0] == 'v' && tok[1] == '[') {
        unsigned base = 0;
        if (sscanf(tok + 2, "%u:", &base) != 1) return -EINVAL;
        out->kind = OP_VPAIR; out->value = base; return 0;
    }
    if (tok[0] == 's' && tok[1] == '[') {
        unsigned base = 0;
        if (sscanf(tok + 2, "%u:", &base) != 1) return -EINVAL;
        out->kind = OP_SPAIR; out->value = base; return 0;
    }
    if (tok[0] == 'v' && tok[1] >= '0' && tok[1] <= '9') {
        char *end = NULL;
        unsigned long n = strtoul(tok + 1, &end, 10);
        if (*end || n > 255) return -EINVAL;
        out->kind = OP_VGPR; out->value = (uint32_t)n; return 0;
    }
    if (tok[0] == 's' && tok[1] >= '0' && tok[1] <= '9') {
        char *end = NULL;
        unsigned long n = strtoul(tok + 1, &end, 10);
        if (*end || n > 127) return -EINVAL;
        out->kind = OP_SGPR; out->value = (uint32_t)n; return 0;
    }
    uint32_t code = 0;
    if (!named_sgpr(tok, &code)) { out->kind = OP_SGPR; out->value = code; return 0; }
    out->kind = OP_LITERAL;
    char *end = NULL;
    errno = 0;
    long long v = strtoll(tok, &end, 0);
    if (!errno && end != tok && *end == 0) { out->value = (uint32_t)v; return 0; }
    float f = strtof(tok, &end);
    if (end != tok && *end == 0) { memcpy(&out->value, &f, 4); return 0; }
    out->kind = OP_LABEL;
    return 0;
}

static int sgpr_code(const struct operand *o, uint32_t *out) {
    if (o->kind != OP_SGPR && o->kind != OP_SPAIR) return -EINVAL;
    *out = o->value; return 0;
}

/* VOP src: SGPR 0..127, integer inline 128..192, negative inline 193..208,
 * float inline 240..247, VGPR 256..511, 255 = literal (returns 1). */
static int vop_src(const struct operand *o, uint32_t *out, uint32_t *lit) {
    if (o->kind == OP_VGPR) { *out = 256u + o->value; return 0; }
    if (o->kind == OP_VPAIR) { *out = 256u + o->value; return 0; }
    if (o->kind == OP_SGPR) { *out = o->value; return 0; }
    if (o->kind == OP_LITERAL) {
        uint32_t v = o->value;
        if (v <= 64) { *out = 128u + v; return 0; }
        if (v >= 0xfffffff0u) { *out = 192u + (0u - v); return 0; }   /* -1..-16 */
        /* The GFX11 float inline set is 0.5, -0.5, 1, -1, 2, -2, 4, -4 and
         * the reciprocal pi/4 constant (0x3e22f983), in that order at 240..248. */
        if (v == 0x3f000000u) { *out = 240u; return 0; }
        if (v == 0xbf000000u) { *out = 241u; return 0; }
        if (v == 0x3f800000u) { *out = 242u; return 0; }
        if (v == 0xbf800000u) { *out = 243u; return 0; }
        if (v == 0x40000000u) { *out = 244u; return 0; }
        if (v == 0xc0000000u) { *out = 245u; return 0; }
        if (v == 0x40800000u) { *out = 246u; return 0; }
        if (v == 0xc0800000u) { *out = 247u; return 0; }
        if (v == 0x3e22f983u) { *out = 248u; return 0; }
        *out = 255u; *lit = v; return 1;
    }
    return -EINVAL;
}

/* VOP src0/src1 in VOP2/VOPC: no literal; SGPR/VGPR/integer inline. */
static int vop_srcn(const struct operand *o, uint32_t *out) {
    if (o->kind == OP_VGPR) { *out = 256u + o->value; return 0; }
    if (o->kind == OP_VPAIR) { *out = 256u + o->value; return 0; }
    if (o->kind == OP_SGPR) { *out = o->value; return 0; }
    if (o->kind == OP_LITERAL) {
        uint32_t v = o->value;
        if (v <= 64) { *out = 128u + v; return 0; }
        if (v >= 0xfffffff0u) { *out = 192u + (0u - v); return 0; }   /* -1..-16 */
        static const uint32_t floats[] = { 0x3f000000u, 0xbf000000u, 0x3f800000u,
                                           0xbf800000u, 0x40000000u, 0xc0000000u,
                                           0x40800000u, 0xc0800000u, 0x3e22f983u };
        for (uint32_t i = 0; i < 9; ++i)
            if (v == floats[i]) { *out = 240u + i; return 0; }
        return -EINVAL;
    }
    return -EINVAL;
}

static uint32_t sop1(uint32_t op, uint32_t sdst, uint32_t ss0) {
    return (2u << 30) | (0x7Du << 23) | (sdst << 16) | (op << 8) | ss0;
}
static uint32_t sop2(uint32_t op, uint32_t sdst, uint32_t ss0, uint32_t ss1) {
    return (2u << 30) | (op << 23) | (sdst << 16) | (ss0 << 8) | ss1;
}
static uint32_t sopc(uint32_t op, uint32_t ss0, uint32_t ss1) {
    return (2u << 30) | (0x7Eu << 23) | (op << 16) | (ss1 << 8) | ss0;
}
static uint32_t sopp(uint32_t op, uint32_t imm) {
    return (2u << 30) | (0x7Fu << 23) | (op << 16) | (imm & 0xFFFFu);
}
static uint32_t sopk(uint32_t op, uint32_t sdst, uint32_t imm) {
    return (0xBu << 28) | (op << 23) | (sdst << 16) | (imm & 0xFFFFu);
}
/* Scalar operands use the same inline-constant scheme as VOP sources: 0..64
 * and -1..-16 are inline (128..208), the float constants follow, and
 * everything else uses the 255 escape with a trailing literal word. */
static int sop_src(const struct operand *o, uint32_t *code, uint32_t *lit) {
    if (sgpr_code(o, code) == 0) return 0;
    if (o->kind != OP_LITERAL) return -EINVAL;
    uint32_t v = o->value;
    if (v <= 64) { *code = 128u + v; return 0; }
    if (v >= 0xfffffff0u) { *code = 192u + (0u - v); return 0; }
    static const uint32_t floats[] = { 0x3f000000u, 0xbf000000u, 0x3f800000u,
                                       0xbf800000u, 0x40000000u, 0xc0000000u,
                                       0x40800000u, 0xc0800000u, 0x3e22f983u };
    for (uint32_t i = 0; i < 9; ++i)
        if (v == floats[i]) { *code = 240u + i; return 0; }
    *code = 255u; *lit = v; return 1;
}
static uint32_t vop1(uint32_t op, uint32_t vdst, uint32_t src0) {
    return (0x3Fu << 25) | (vdst << 17) | ((op & 0xFFu) << 9) | (src0 & 0x1FFu);
}
/* VOP2/VOPC place the third assembly operand (VSRC1, VGPR-only) in bits
 * [16:9] and the second (SRC0, full operand encoding) in bits [8:0]. */
static uint32_t vop2(uint32_t op, uint32_t vdst, uint32_t src0, uint32_t vsrc1) {
    return (op << 25) | (vdst << 17) | ((vsrc1 & 0xFFu) << 9) | (src0 & 0x1FFu);
}
static uint32_t vopc(uint32_t op, uint32_t src0, uint32_t vsrc1) {
    /* The 9-bit compare opcode sits at [24:16] (bit 24 selects the cmpx
     * form); SRC0[8:0] and VSRC1[7:0] follow at [16:9] and [8:0]. */
    return (0x3Eu << 25) | ((op & 0x1FFu) << 16) | ((vsrc1 & 0xFFu) << 9) | (src0 & 0x1FFu);
}
static uint32_t vop3_w0(uint32_t op, uint32_t vdst, uint32_t sdst) {
    /* VOP3 word0: 0b110101 in [31:26], opcode [25:16], vdst [7:0]. Compare
     * forms write the mask to [7:0] (exec_lo for the cmpx variants); the
     * co/ci forms carry their carry-in mask SGPR in [15:8]. */
    uint32_t base = (0x35u << 26) | ((op & 0x3FFu) << 16);
    if (op < 0x100u) return base | (sdst & 0xFFu);
    return base | ((sdst & 0x7Fu) << 8) | (vdst & 0xFFu);
}
static uint32_t vop3_w1(uint32_t src0, uint32_t src1, uint32_t src2) {
    return (src0 & 0x1FFu) | ((src1 & 0x1FFu) << 9) | ((src2 & 0x1FFu) << 18);
}

struct name_op { const char *name; uint32_t op; };

#include "asm_tables.h"

static uint32_t table_op(const struct name_op *t, size_t n, const char *name, int *found) {
    for (size_t i = 0; i < n; ++i)
        if (strcmp(name, t[i].name) == 0) { *found = 1; return t[i].op; }
    *found = 0;
    return 0;
}

static int enc_sop1(const char *m, const struct operand *o, int n, uint32_t w[3]) {
    int found; uint32_t op = table_op(sop1_defs, sizeof(sop1_defs) / sizeof(*sop1_defs), m, &found);
    if (!found) return 0;
    if (n != 2 && n != 1) return -EINVAL;
    uint32_t sdst, ss0 = 0;
    /* s_setpc_b64 and s_rfe_b64 have no destination: their one operand is
     * the source, and the destination field stays zero. */
    if (n == 1 && (!strcmp(m, "s_setpc_b64") || !strcmp(m, "s_rfe_b64"))) {
        uint32_t lit0 = 0;
        int nl = sop_src(&o[0], &ss0, &lit0);
        if (nl != 0) return nl < 0 ? nl : -EINVAL;
        w[0] = sop1(op, 0, ss0);
        return 1;
    }
    if (sgpr_code(&o[0], &sdst)) return -EINVAL;
    if (n == 1) { w[0] = sop1(op, sdst, 0); return 1; }
    uint32_t lit = 0;
    int need_lit = sop_src(&o[1], &ss0, &lit);
    if (need_lit < 0) return need_lit;
    w[0] = sop1(op, sdst, ss0);
    if (need_lit) { w[1] = lit; return 2; }
    return 1;
}

static int enc_sop2(const char *m, const struct operand *o, int n, uint32_t w[3]) {
    int found; uint32_t op = table_op(sop2_defs, sizeof(sop2_defs) / sizeof(*sop2_defs), m, &found);
    if (!found) return 0;
    if (n != 3) return -EINVAL;
    uint32_t sdst, ss0, ss1;
    if (sgpr_code(&o[0], &sdst)) return -EINVAL;
    /* SOP2 word layout: sdst[22:16], ss0[15:8] = third operand, ss1[7:0] = second. */
    uint32_t lit = 0;
    int need_lit = sop_src(&o[1], &ss1, &lit);
    if (need_lit < 0) return need_lit;
    uint32_t lit2 = 0;
    int need_lit2 = sop_src(&o[2], &ss0, &lit2);
    if (need_lit2 < 0) return need_lit2;
    /* SOP2 has room for one literal; two operands may share it only when
     * they are the same value. */
    if (need_lit && need_lit2 && lit != lit2) return -EINVAL;
    w[0] = sop2(op, sdst, ss0, ss1);
    if (need_lit || need_lit2) { w[1] = need_lit ? lit : lit2; return 2; }
    return 1;
}

static int enc_sopc(const char *m, const struct operand *o, int n, uint32_t w[3]) {
    int found; uint32_t op = table_op(sopc_defs, sizeof(sopc_defs) / sizeof(*sopc_defs), m, &found);
    if (!found) return 0;
    if (n != 2) return -EINVAL;
    uint32_t ss0, ss1;
    uint32_t lit = 0, lit2 = 0;
    int need_lit = sop_src(&o[0], &ss0, &lit);
    if (need_lit < 0) return need_lit;
    int need_lit2 = sop_src(&o[1], &ss1, &lit2);
    if (need_lit2 < 0) return need_lit2;
    if (need_lit && need_lit2 && lit != lit2) return -EINVAL;
    w[0] = sopc(op, ss0, ss1);
    if (need_lit || need_lit2) { w[1] = need_lit ? lit : lit2; return 2; }
    return 1;
}

static int enc_vop1(const char *m, const struct operand *o, int n, uint32_t w[3]) {
    if (!strcmp(m, "v_readfirstlane_b32")) m = "v_readfirstlane_b32_e32";
    int found; uint32_t op = table_op(vop1_defs, sizeof(vop1_defs) / sizeof(*vop1_defs), m, &found);
    if (!found) return 0;
    if (!strcmp(m, "v_nop_e32") || !strcmp(m, "v_nop") || !strcmp(m, "v_pipeflush")) { w[0] = vop1(op, 0, 0); return 1; }
    /* v_cvt_pkrtz_f16_f32_e32 is a two-source op encoded with the 0x5E
     * prefix: [31:24]=0x5E, vdst[23:17], 0[16], vsrc1[15:9], src0-VGPR
     * flag[8], src0 code[7:0]. */
    if (!strcmp(m, "v_cvt_pkrtz_f16_f32_e32")) {
        if (n != 3 || o[0].kind != OP_VGPR || o[2].kind != OP_VGPR) return -EINVAL;
        uint32_t src0, is_vgpr = 0;
        if (o[1].kind == OP_VGPR) { src0 = o[1].value; is_vgpr = 1; }
        else if (o[1].kind == OP_SGPR) src0 = o[1].value;
        else return -EINVAL;
        w[0] = (0x5Eu << 24) | (o[0].value << 17) | (o[2].value << 9) |
               (is_vgpr << 8) | (src0 & 0xFFu);
        return 1;
    }
    if (n < 1 || n > 2) return -EINVAL;
    /* v_readfirstlane_b32 writes an SGPR; every other VOP1 writes a VGPR. */
    if (!strcmp(m, "v_readfirstlane_b32_e32") || !strcmp(m, "v_readfirstlane_b32")) {
        uint32_t sdst;
        if (n != 2 || sgpr_code(&o[0], &sdst)) return -EINVAL;
        uint32_t src0 = 0, lit = 0;
        int need_lit = vop_src(&o[1], &src0, &lit);
        if (need_lit < 0) return need_lit;
        if (need_lit) return -EINVAL;
        w[0] = vop1(op, sdst, src0);
        return 1;
    }
    if (o[0].kind != OP_VGPR) return -EINVAL;
    uint32_t src0 = 0, lit = 0;
    int need_lit = 0;
    if (n == 2) { int r = vop_src(&o[1], &src0, &lit); if (r < 0) return r; need_lit = r; }
    w[0] = vop1(op, o[0].value, src0);
    if (need_lit) { w[1] = lit; return 2; }
    return 1;
}

static int enc_vop2(const char *m, const struct operand *o, int n, uint32_t w[3]) {
    int found; uint32_t op = table_op(vop2_defs, sizeof(vop2_defs) / sizeof(*vop2_defs), m, &found);
    if (!found) return 0;
    /* v_fmamk_f32 vdst, src0, K, vsrc1 and v_fmaak_f32 vdst, src0, vsrc1, K
     * take a 32-bit literal K in the word after the instruction. */
    int is_fmamk = !strcmp(m, "v_fmamk_f32"), is_fmaak = !strcmp(m, "v_fmaak_f32");
    if (is_fmamk || is_fmaak) {
        if (n != 4 || o[0].kind != OP_VGPR) return -EINVAL;
        const struct operand *kop = &o[is_fmamk ? 2 : 3], *vop = &o[is_fmamk ? 3 : 2];
        if (kop->kind != OP_LITERAL || vop->kind != OP_VGPR) return -EINVAL;
        uint32_t src0, unused = 0;
        if (vop_src(&o[1], &src0, &unused) != 0) return -EINVAL;
        w[0] = vop2(op, o[0].value, src0, vop->value);
        w[1] = kop->value;
        return 2;
    }
    /* v_add_co_ci_u32_e32 vdst, sdst, src0, vsrc1, ssrc2 uses the ordinary
     * VOP2 layout; sdst and ssrc2 are the implicit VCC pair and carry no
     * bits of their own, so the assembler only validates them. */
    int is_ci = !strcmp(m, "v_add_co_ci_u32_e32") || !strcmp(m, "v_sub_co_ci_u32_e32") ||
                !strcmp(m, "v_subrev_co_ci_u32_e32");
    if (is_ci) {
        if (n != 5 || o[0].kind != OP_VGPR || o[3].kind != OP_VGPR) return -EINVAL;
        uint32_t sdst, src0, ssrc2;
        if (sgpr_code(&o[1], &sdst) || sdst != 106) return -EINVAL;
        if (vop_srcn(&o[2], &src0)) return -EINVAL;
        if (sgpr_code(&o[4], &ssrc2) || ssrc2 != 106) return -EINVAL;
        w[0] = vop2(op, o[0].value, src0, o[3].value);
        return 1;
    }
    int want = 3;
    /* v_cndmask_b32_e32 carries a 4th, ignored mask operand (implicit VCC). */
    int is_cndmask = !strcmp(m, "v_cndmask_b32_e32");
    if (is_cndmask) want = 4;
    if (n != want) return -EINVAL;
    if (o[0].kind != OP_VGPR) return -EINVAL;
    if (is_cndmask) {
        uint32_t mask;
        if (sgpr_code(&o[3], &mask) || mask != 106) return -EINVAL;
    }
    /* o[1] is SRC0 (any operand form); o[2] is VSRC1, which is VGPR only. */
    uint32_t src0, vsrc1, lit = 0;
    int need_lit = vop_src(&o[1], &src0, &lit);
    if (need_lit < 0) return need_lit;
    if (o[2].kind != OP_VGPR) return -EINVAL;
    vsrc1 = o[2].value;
    w[0] = vop2(op, o[0].value, src0, vsrc1);
    if (need_lit) { w[1] = lit; return 2; }
    return 1;
}

static int enc_vopc(const char *m, const struct operand *o, int n, uint32_t w[3]) {
    int found; uint32_t op = table_op(vopc_defs, sizeof(vopc_defs) / sizeof(*vopc_defs), m, &found);
    /* The v_cmpx_* e32 forms share the v_cmp_* e32 opcode with bit 24 set and
     * write EXEC_LO implicitly, so they take one fewer operand. */
    char cmpname[64];
    int is_cmpx = 0;
    if (!found && !strncmp(m, "v_cmpx_", 7)) {
        snprintf(cmpname, sizeof(cmpname), "v_cmp_%s", m + 7);
        op = table_op(vopc_defs, sizeof(vopc_defs) / sizeof(*vopc_defs), cmpname, &found);
        if (found) { op |= 0x100u; is_cmpx = 1; }
    }
    if (!found) return 0;
    int idx = 0;
    if (is_cmpx) {
        if (n != 2) return -EINVAL;   /* sources only; EXEC_LO is implicit */
    } else {
        if (n != 3) return -EINVAL;
        uint32_t sdst;
        if (sgpr_code(&o[0], &sdst)) return -EINVAL;
        if (sdst != 106) return -EINVAL;  /* e32 writes VCC implicitly */
        idx = 1;
    }
    uint32_t src0, vsrc1;
    if (vop_srcn(&o[idx], &src0)) return -EINVAL;
    if (o[idx + 1].kind != OP_VGPR) return -EINVAL;   /* VSRC1 is VGPR only */
    vsrc1 = o[idx + 1].value;
    w[0] = vopc(op, src0, vsrc1);
    return 1;
}

static int enc_vop3(const char *m, const struct operand *o, int n, uint32_t w[3]) {
    int found; uint32_t op = table_op(vop3_defs, sizeof(vop3_defs) / sizeof(*vop3_defs), m, &found);
    /* The v_cmpx_* mnemonics share the v_cmp_* opcode with bit 7 set. */
    char cmpname[64];
    if (!found && !strncmp(m, "v_cmpx_", 7)) {
        snprintf(cmpname, sizeof(cmpname), "v_cmp_%s", m + 7);
        op = table_op(vop3_defs, sizeof(vop3_defs) / sizeof(*vop3_defs), cmpname, &found);
        if (found) op |= 0x80u;
    }
    if (!found) return 0;
    if (n < 2 || n > 5) return -EINVAL;
    /* VOP3 compare forms occupy opcodes 0x000-0x0FF. The v_cmp_* family
     * writes an explicit SGPR mask (the first operand); the v_cmpx_* family
     * writes the implicit EXEC mask and has no mask operand, so its first
     * operand is the source. Both carry the mask in word0[7:0]. */
    int is_cmp = op < 0x100u;
    int is_cmpx = is_cmp && strstr(m, "cmpx_") != NULL;
    uint32_t vdst = 0, sdst = 0, src0 = 0, src1 = 0, src2 = 0, lit = 0;
    int idx = 0;
    if (is_cmp && !is_cmpx) {
        if (sgpr_code(&o[idx], &sdst)) return -EINVAL;
        ++idx;
    } else if (is_cmpx) {
        sdst = 0x7E;   /* implicit EXEC_LO destination */
    } else {
        if (o[idx].kind == OP_VGPR || o[idx].kind == OP_VPAIR) vdst = o[idx].value;
        else if (!strcmp(m, "v_readlane_b32") && o[idx].kind == OP_SGPR) vdst = o[idx].value;
        else return -EINVAL;
        ++idx;
        /* The two-destination integer VALU forms (carry-out and carry-in)
         * take an explicit sdst after vdst: v_add_co_u32, v_sub_co_u32,
         * v_add_co_ci_u32_e64, v_sub_co_ci_u32_e64. Plain VOP3 ops do not. */
        int two_dest = strstr(m, "co_") != NULL || !strncmp(m, "v_mad_u64_", 10) ||
                       !strncmp(m, "v_mad_i64_", 10);
        if (two_dest && idx + 1 < n && (o[idx].kind == OP_SGPR || o[idx].kind == OP_SPAIR)) {
            sdst = o[idx].value;
            ++idx;
        }
    }
    int r = vop_src(&o[idx], &src0, &lit);
    if (r < 0) return r;
    int need_lit = r;
    ++idx;
    if (idx < n) { if (vop_srcn(&o[idx], &src1)) return -EINVAL; ++idx; }
    if (idx < n) {
        if (o[idx].kind == OP_SGPR || o[idx].kind == OP_SPAIR) src2 = o[idx].value;
        else if (vop_srcn(&o[idx], &src2)) return -EINVAL;
        ++idx;
    }
    w[0] = vop3_w0(op, vdst, sdst);
    w[1] = vop3_w1(src0, src1, src2);
    if (need_lit) { w[2] = lit; return 3; }
    return 2;
}

/* ---- SOPP / SOPK ---- */

/* VOP3P: packed math, dot products and WMMA. Word 0 holds the opcode in
 * [22:16] under the 0xCC prefix; the default op_sel_hi of all ones is word 0
 * bit 14 and word 1 bits [28:27]. WMMA operands name register ranges by
 * their first register. Modifier operands (op_sel, neg_lo) are not
 * supported and are rejected rather than ignored. */
static int enc_vop3p(const char *m, const struct operand *o, int n, uint32_t w[3]) {
    int found; uint32_t op = table_op(vop3p_defs, sizeof(vop3p_defs) / sizeof(*vop3p_defs), m, &found);
    if (!found) return 0;
    int is_wmma = !strncmp(m, "v_wmma_", 7);
    if (n < 3 || n > 4) return -EINVAL;
    if (o[0].kind != OP_VGPR && o[0].kind != OP_VPAIR) return -EINVAL;
    uint32_t src[3] = { 0, 0, 0 };
    for (int i = 1; i < n; ++i) {
        if (is_wmma && o[i].kind != OP_VPAIR) return -EINVAL;
        if (vop_srcn(&o[i], &src[i - 1])) return -EINVAL;
    }
    w[0] = (0xCCu << 24) | ((op & 0x7Fu) << 16) | (1u << 14) | (o[0].value & 0xFFu);
    w[1] = vop3_w1(src[0], src[1], src[2]) | (3u << 27);
    return 2;
}

static int enc_sopp(const char *m, const struct operand *o, int n, uint32_t w[3]) {
    uint32_t imm = 0;
    if (n >= 1 && o[0].kind == OP_LITERAL) imm = o[0].value;
    static const struct name_op defs[] = {
        { "s_nop", 0x00 }, { "s_setkill", 0x01 }, { "s_sethalt", 0x02 },
        { "s_sleep", 0x03 }, { "s_trap", 0x10 }, { "s_barrier", 0x3D },
        { "s_endpgm", 0x30 }, { "s_branch", 0x20 },
        { "s_cbranch_scc0", 0x21 }, { "s_cbranch_scc1", 0x22 },
        { "s_cbranch_vccz", 0x23 }, { "s_cbranch_vccnz", 0x24 },
        { "s_cbranch_execz", 0x25 }, { "s_cbranch_execnz", 0x26 },
        { "s_cbranch_cdbgsys", 0x27 },
        { "s_sendmsg", 0x36 },
    };
    int found; uint32_t op = table_op(defs, sizeof(defs) / sizeof(*defs), m, &found);
    if (found) {
        if (n >= 1 && o[0].kind != OP_LITERAL && o[0].kind != OP_LABEL)
            return -EINVAL;
        if (!strcmp(m, "s_sendmsg")) {
            /* The operand is text like "sendmsg(MSG_DEALLOC_VGPRS)". */
            const char *p = o[0].text;
            if (strstr(p, "DEALLOC_VGPRS")) imm = 3;
            else if (strstr(p, "INTERRUPT")) imm = 1;
            else if (strstr(p, "SYSTEM_DOWN")) imm = 3;
            else imm = 0;
        }
        w[0] = sopp(op, imm);
        return 1;
    }
    if (!strcmp(m, "s_clause")) {
        if (n != 1 || o[0].kind != OP_LITERAL) return -EINVAL;
        w[0] = sopp(0x05, o[0].value & 0xFFFFu);
        return 1;
    }
    if (!strcmp(m, "s_code_end")) { w[0] = sopp(0x1F, 0); return 1; }
    if (!strcmp(m, "s_icache_inv")) { w[0] = sopp(0x3C, 0); return 1; }
    if (!strcmp(m, "s_wait_idle")) { w[0] = sopp(0x0A, 0); return 1; }
    if (!strcmp(m, "s_setprio")) {
        if (n != 1 || o[0].kind != OP_LITERAL) return -EINVAL;
        w[0] = sopp(0x35, o[0].value & 0xFFFFu);
        return 1;
    }
    /* s_delay_alu instid0(X) [| instskip(Y)] [| instid1(Z)]:
     * instid0[3:0], instskip[6:4], instid1[10:7]. */
    if (!strcmp(m, "s_delay_alu")) {
        static const struct name_op ids[] = {
            { "NO_DEP", 0 }, { "VALU_DEP_1", 1 }, { "VALU_DEP_2", 2 },
            { "VALU_DEP_3", 3 }, { "VALU_DEP_4", 4 }, { "TRANS32_DEP_1", 5 },
            { "TRANS32_DEP_2", 6 }, { "TRANS32_DEP_3", 7 },
            { "FMA_ACCUM_CYCLE_1", 8 }, { "SALU_CYCLE_1", 9 },
            { "SALU_CYCLE_2", 10 }, { "SALU_CYCLE_3", 11 },
        };
        static const struct name_op skips[] = {
            { "SAME", 0 }, { "NEXT", 1 }, { "SKIP_1", 2 }, { "SKIP_2", 3 },
            { "SKIP_3", 4 }, { "SKIP_4", 5 },
        };
        uint32_t imm2 = 0;
        for (int i = 0; i < n; ++i) {
            const char *t = o[i].text;
            const char *open = strchr(t, '(');
            const char *close = open ? strchr(open, ')') : NULL;
            if (!open || !close) return -EINVAL;
            char arg[32];
            size_t len = (size_t)(close - open - 1);
            if (len >= sizeof(arg)) return -EINVAL;
            memcpy(arg, open + 1, len); arg[len] = 0;
            int f2;
            if (!strncmp(t, "instid0", 7)) {
                uint32_t v = table_op(ids, sizeof(ids) / sizeof(*ids), arg, &f2);
                if (!f2) return -EINVAL;
                imm2 |= v;
            } else if (!strncmp(t, "instskip", 8)) {
                uint32_t v = table_op(skips, sizeof(skips) / sizeof(*skips), arg, &f2);
                if (!f2) return -EINVAL;
                imm2 |= v << 4;
            } else if (!strncmp(t, "instid1", 7)) {
                uint32_t v = table_op(ids, sizeof(ids) / sizeof(*ids), arg, &f2);
                if (!f2) return -EINVAL;
                imm2 |= v << 7;
            } else return -EINVAL;
        }
        w[0] = sopp(0x07, imm2);
        return 1;
    }
    if (!strcmp(m, "s_waitcnt")) {
        if (n == 1 && o[0].kind == OP_LITERAL) { w[0] = sopp(0x09, o[0].value & 0xFFFFu); return 1; }
        /* Default counts ignore the counter (max). The operand text carries
         * "vmcnt(N)", "lgkmcnt(N)" and/or "expcnt(N)" fragments. */
        uint32_t vm = 0x3F, lgkm = 0x3F, exp = 7;
        /* The whole operand text may contain several counters, e.g.
         * "vmcnt(2) & lgkmcnt(3)"; scan each of the recorded tokens. */
        for (int i = 0; i < n; ++i) {
            const char *p = o[i].text;
            while ((p = strchr(p, '(')) != NULL) {
                const char *name = p;
                while (name > o[i].text && name[-1] != ' ' && name[-1] != '&') --name;
                uint32_t val = (uint32_t)strtoul(p + 1, NULL, 0);
                if (!strncmp(name, "vmcnt", 5)) vm = val;
                else if (!strncmp(name, "lgkmcnt", 7)) lgkm = val;
                else if (!strncmp(name, "expcnt", 6)) exp = val;
                ++p;
            }
        }
        w[0] = sopp(0x09, (exp & 7u) | ((lgkm & 0x3Fu) << 4) | ((vm & 0x3Fu) << 10));
        return 1;
    }
    return 0;
}

static int enc_sopk(const char *m, const struct operand *o, int n, uint32_t w[3]) {
    /* s_waitcnt_vmcnt/vscnt/expcnt/lgkmcnt take an ignored SGPR and a count. */
    static const struct name_op waitcnt_defs[] = {
        { "s_waitcnt_vscnt", 0x18 }, { "s_waitcnt_vmcnt", 0x19 },
        { "s_waitcnt_expcnt", 0x1A }, { "s_waitcnt_lgkmcnt", 0x1B },
    };
    int wf;
    uint32_t wop = table_op(waitcnt_defs, sizeof(waitcnt_defs) / sizeof(*waitcnt_defs), m, &wf);
    if (wf) {
        if (n != 2 || o[1].kind != OP_LITERAL) return -EINVAL;
        w[0] = sopk(wop, 0x7C, o[1].value & 0xFFFFu);
        return 1;
    }
    if (n < 1 || n > 2) return 0;
    uint32_t sdst = 0, imm = 0;
    if (sgpr_code(&o[0], &sdst)) return 0;
    if (n == 2 && o[1].kind == OP_LITERAL) imm = o[1].value;
    static const struct name_op defs[] = {
        { "s_addk_i32", 0x0F }, { "s_mulk_i32", 0x10 },
        { "s_cmpk_eq_i32", 0x03 }, { "s_cmpk_lg_i32", 0x04 },
        { "s_cmpk_gt_i32", 0x05 }, { "s_cmpk_ge_i32", 0x06 },
        { "s_cmpk_le_i32", 0x08 }, { "s_cmpk_eq_u32", 0x09 },
        { "s_cmpk_lg_u32", 0x0A }, { "s_cmpk_gt_u32", 0x0B },
        { "s_cmpk_ge_u32", 0x0C }, { "s_cmpk_lt_u32", 0x0D },
        { "s_cmpk_le_u32", 0x0E },
    };
    int found; uint32_t op = table_op(defs, sizeof(defs) / sizeof(*defs), m, &found);
    if (!found) return 0;
    w[0] = sopk(op, sdst, imm);
    return 1;
}

/* ---- Memory instructions: SMEM, FLAT/GLOBAL/SCRATCH, DS, MUBUF ----
 * The opcode tables (asm_mem_tables.h) are generated from llvm-mc's
 * disassembler; each row records which assembly operand fills which encoded
 * register field, so these encoders are generic table walks. */

#include "asm_mem_tables.h"

/* Role ids used by the tables. */
enum { ROLE_VDST = 1, ROLE_VADDR = 2, ROLE_DATA0 = 3, ROLE_DATA1 = 4 };

static int is_off(const struct operand *o) {
    return o->kind == OP_LABEL && !strcmp(o->text, "off");
}

static int vgpr_like(const struct operand *o) { return o->kind == OP_VGPR || o->kind == OP_VPAIR; }

static const struct mem_def *find_mem(const struct mem_def *t, size_t n, const char *m) {
    for (size_t i = 0; i < n; ++i)
        if (!strcmp(m, t[i].name)) return &t[i];
    return NULL;
}

static int enc_smem(const char *m, const struct operand *o, int n, const struct mods *md,
                    uint32_t w[3]) {
    const struct mem_def *def = find_mem(smem_defs, sizeof(smem_defs) / sizeof(*smem_defs), m);
    if (!def) return 0;
    /* word0: [31:26]=0x3D, op[25:18], glc[14], dlc[13], sdata[12:6], sbase[5:0].
     * word1: soffset[31:25], 21-bit signed immediate offset[20:0]. */
    w[0] = (0x3Du << 26) | ((uint32_t)def->op << 18) | (md->glc << 14) | (md->dlc << 13);
    w[1] = 0;
    if (!def->has_args) return n == 0 ? 2 : -EINVAL;
    if (n != 3) return -EINVAL;
    if (o[0].kind != OP_SGPR && o[0].kind != OP_SPAIR) return -EINVAL;
    if (o[1].kind != OP_SPAIR) return -EINVAL;
    uint32_t offset = 0, soffset = 124u;   /* 124 is "null": no SGPR offset */
    if (o[2].kind == OP_SGPR) soffset = o[2].value;
    else if (o[2].kind == OP_LITERAL) {
        int32_t v = (int32_t)o[2].value;
        if (v < -0x100000 || v > 0xFFFFF) return -ERANGE;
        offset = (uint32_t)v & 0x1FFFFFu;
    } else return -EINVAL;
    w[0] |= ((o[0].value & 0x7Fu) << 6) | ((o[1].value / 2) & 0x3Fu);
    w[1] = (soffset << 25) | offset;
    return 2;
}

static int enc_flat(const char *m, const struct operand *o, int n, const struct mods *md,
                    uint32_t w[3]) {
    const struct flat_def *def = NULL;
    for (size_t i = 0; i < sizeof(flat_defs) / sizeof(*flat_defs); ++i)
        if (!strcmp(m, flat_defs[i].name)) { def = &flat_defs[i]; break; }
    if (!def) return 0;
    int has_saddr = def->seg != 0;
    int nreg = n - (has_saddr ? 1 : 0);
    /* Atomics list a destination only in their returning form, which must
     * set glc; the non-returning form must not. */
    unsigned skip = 0;
    int atomic = def->roles[0] == ROLE_VDST && strstr(m, "_atomic") != NULL;
    if (atomic && nreg == (int)def->nroles - 1) skip = 1;
    else if (nreg != (int)def->nroles) return -EINVAL;
    if (atomic && (skip ? md->glc : !md->glc)) return -EINVAL;

    uint32_t field[5] = { 0 }, sve = 0, saddr = 0x7Cu;   /* 0x7C: address is all in VADDR */
    for (unsigned i = skip; i < def->nroles; ++i) {
        const struct operand *op = &o[i - skip];
        unsigned role = def->roles[i];
        if (role == ROLE_VADDR && def->seg == 1 && is_off(op)) continue;   /* scratch via SADDR only */
        if (!vgpr_like(op)) return -EINVAL;
        field[role] = op->value;
        if (role == ROLE_VADDR && def->seg == 1) sve = 1;
    }
    if (has_saddr) {
        const struct operand *s = &o[nreg];
        if (s->kind == OP_SGPR || s->kind == OP_SPAIR) saddr = s->value;
        else if (!is_off(s)) return -EINVAL;
    }
    uint32_t offset;
    if (def->seg == 0) {
        if (md->offset < 0 || md->offset > 0xFFF) return -ERANGE;
        offset = (uint32_t)md->offset;
    } else {
        if (md->offset < -4096 || md->offset > 4095) return -ERANGE;
        offset = (uint32_t)md->offset & 0x1FFFu;
    }
    /* word0: [31:26]=0x37, op[25:18], seg[17:16], slc[15], glc[14], dlc[13],
     * offset[12:0]. word1: VDST[31:24], SVE[23], SADDR[22:16], VDATA[15:8], VADDR[7:0]. */
    w[0] = (0x37u << 26) | ((uint32_t)def->op << 18) | ((uint32_t)def->seg << 16) |
           (md->slc << 15) | (md->glc << 14) | (md->dlc << 13) | offset;
    w[1] = (field[ROLE_VDST] << 24) | (sve << 23) | (saddr << 16) |
           (field[ROLE_DATA0] << 8) | field[ROLE_VADDR];
    return 2;
}

static int enc_ds(const char *m, const struct operand *o, int n, const struct mods *md,
                  uint32_t w[3]) {
    const struct ds_def *def = NULL;
    for (size_t i = 0; i < sizeof(ds_defs) / sizeof(*ds_defs); ++i)
        if (!strcmp(m, ds_defs[i].name)) { def = &ds_defs[i]; break; }
    if (!def) return 0;
    if (n != (int)def->nroles) return -EINVAL;
    uint32_t field[5] = { 0 };
    for (int i = 0; i < n; ++i) {
        if (!vgpr_like(&o[i])) return -EINVAL;
        field[def->roles[i]] = o[i].value;
    }
    uint32_t offset;
    if (def->two_offsets) {
        if (md->offset0 > 0xFF || md->offset1 > 0xFF) return -ERANGE;
        offset = (md->offset1 << 8) | md->offset0;
    } else {
        if (md->offset < 0 || md->offset > 0xFFFF) return -ERANGE;
        offset = (uint32_t)md->offset;
    }
    /* word0: [31:26]=0x36, op[25:18], gds[17], offset[15:0] (or offset1[15:8],
     * offset0[7:0]). word1: VDST[31:24], DATA1[23:16], DATA0[15:8], ADDR[7:0]. */
    w[0] = (0x36u << 26) | ((uint32_t)def->op << 18) | (md->gds << 17) | offset;
    w[1] = (field[ROLE_VDST] << 24) | (field[ROLE_DATA1] << 16) |
           (field[ROLE_DATA0] << 8) | field[ROLE_VADDR];
    return 2;
}

static int enc_mubuf(const char *m, const struct operand *o, int n, const struct mods *md,
                     uint32_t w[3]) {
    const struct mem_def *def = find_mem(mubuf_defs, sizeof(mubuf_defs) / sizeof(*mubuf_defs), m);
    if (!def) return 0;
    if (md->offset < 0 || md->offset > 0xFFF) return -ERANGE;
    /* word0: [31:26]=0x38, op[25:18], slc[12], dlc[13], glc[14], offset[11:0].
     * word1: SOFFSET[31:24], IDXEN[23], OFFEN[22], SRSRC[20:16], VDATA[15:8], VADDR[7:0]. */
    w[0] = (0x38u << 26) | ((uint32_t)def->op << 18) | (md->glc << 14) | (md->dlc << 13) |
           (md->slc << 12) | (uint32_t)md->offset;
    w[1] = 0;
    if (!def->has_args) return n == 0 ? 2 : -EINVAL;
    if (n != 4) return -EINVAL;
    if (!vgpr_like(&o[0])) return -EINVAL;
    uint32_t vaddr = 0;
    if (is_off(&o[1])) {
        if (md->offen || md->idxen) return -EINVAL;
    } else if (vgpr_like(&o[1])) {
        if (!md->offen && !md->idxen) return -EINVAL;
        vaddr = o[1].value;
    } else return -EINVAL;
    if (o[2].kind != OP_SPAIR || o[2].value % 4) return -EINVAL;
    uint32_t soffset, lit = 0;
    int r = sop_src(&o[3], &soffset, &lit);
    if (r) return r < 0 ? r : -EINVAL;
    w[1] = (soffset << 24) | (md->idxen << 23) | (md->offen << 22) | ((o[2].value >> 2) << 16) |
           (o[0].value << 8) | vaddr;
    return 2;
}

/* Remove modifier words (glc, offset:N, ...) from the operand text and record
 * them. Words inside brackets or parentheses are never modifiers. Returns
 * zero, or a negative errno for a malformed modifier value. */
static int extract_mods(char *s, struct mods *md) {
    memset(md, 0, sizeof(*md));
    char *out = s;
    int depth = 0;
    for (char *p = s; *p;) {
        if (*p == ' ' || *p == '\t') { *out++ = *p++; continue; }
        char *word = p;
        while (*p && ((*p != ' ' && *p != '\t') || depth)) {
            if (*p == '[' || *p == '(') ++depth;
            else if ((*p == ']' || *p == ')') && --depth < 0) return -EINVAL;
            ++p;
        }
        if (depth) return -EINVAL;   /* unclosed bracket */
        size_t len = (size_t)(p - word);
        char buf[48];
        int taken = 1;
        if (len < sizeof(buf)) {
            memcpy(buf, word, len);
            buf[len] = 0;
            char *endp;
            if (!strcmp(buf, "glc")) md->glc = 1;
            else if (!strcmp(buf, "slc")) md->slc = 1;
            else if (!strcmp(buf, "dlc")) md->dlc = 1;
            else if (!strcmp(buf, "gds")) md->gds = 1;
            else if (!strcmp(buf, "offen")) md->offen = 1;
            else if (!strcmp(buf, "idxen")) md->idxen = 1;
            else if (!strncmp(buf, "offset:", 7) || !strncmp(buf, "offset0:", 8) ||
                     !strncmp(buf, "offset1:", 8)) {
                char *val = strchr(buf, ':') + 1;
                errno = 0;
                long long v = strtoll(val, &endp, 0);
                if (errno || endp == val || *endp) return -EINVAL;
                if (buf[6] == ':') md->offset = v;
                else if (v < 0 || v > 0xFF) return -ERANGE;
                else if (buf[6] == '0') md->offset0 = (uint32_t)v;
                else md->offset1 = (uint32_t)v;
            } else taken = 0;
        } else taken = 0;
        if (!taken) { memmove(out, word, len); out += len; }
        else while (out > s && (out[-1] == ' ' || out[-1] == '\t')) --out;
    }
    *out = 0;
    while (out > s && (out[-1] == ' ' || out[-1] == '\t')) *--out = 0;
    return 0;
}

/* Older spellings llvm-mc still accepts. */
static const char *canonical_mnemonic(const char *m) {
    static const struct { const char *alias, *name; } aliases[] = {
        { "s_andn2_b32", "s_and_not1_b32" }, { "s_andn2_b64", "s_and_not1_b64" },
        { "s_orn2_b32", "s_or_not1_b32" }, { "s_orn2_b64", "s_or_not1_b64" },
        { "s_andn2_saveexec_b32", "s_and_not1_saveexec_b32" },
        { "s_andn2_saveexec_b64", "s_and_not1_saveexec_b64" },
        { "s_orn2_saveexec_b32", "s_or_not1_saveexec_b32" },
        { "s_orn2_saveexec_b64", "s_or_not1_saveexec_b64" },
    };
    for (size_t i = 0; i < sizeof(aliases) / sizeof(*aliases); ++i)
        if (!strcmp(m, aliases[i].alias)) return aliases[i].name;
    return m;
}

int amdoss_asm_encode(const char *text, uint32_t words[3]) {
    char line[MAX_LINE];
    if (strlen(text) >= sizeof(line)) return -E2BIG;
    snprintf(line, sizeof(line), "%s", text);
    char *p = line;
    while (*p == ' ' || *p == '\t') ++p;

    char mnem[64];
    size_t mn = 0;
    while (*p && *p != ' ' && *p != '\t' && mn + 1 < sizeof(mnem)) mnem[mn++] = *p++;
    mnem[mn] = 0;
    if (!mn) return -EINVAL;
    const char *canonical = canonical_mnemonic(mnem);
    if (canonical != mnem) snprintf(mnem, sizeof(mnem), "%s", canonical);

    struct mods md;
    int mr = extract_mods(p, &md);
    if (mr) return mr;

    struct operand ops[MAX_OPERANDS];
    int nops = 0;
    const char *q = p;
    while (nops < MAX_OPERANDS) {
        char tok[96];
        const char *save = q;
        if (next_token(&q, tok, sizeof(tok))) { q = save; break; }
        if (parse_operand(tok, &ops[nops])) return -EINVAL;
        ++nops;
    }

    words[0] = words[1] = 0;
    int r;
    if ((r = enc_sop1(mnem, ops, nops, words))) return r;
    if ((r = enc_sop2(mnem, ops, nops, words))) return r;
    if ((r = enc_sopc(mnem, ops, nops, words))) return r;
    if ((r = enc_vop1(mnem, ops, nops, words))) return r;
    if ((r = enc_vop2(mnem, ops, nops, words))) return r;
    if ((r = enc_vopc(mnem, ops, nops, words))) return r;
    if ((r = enc_vop3(mnem, ops, nops, words))) return r;
    if ((r = enc_vop3p(mnem, ops, nops, words))) return r;
    if ((r = enc_smem(mnem, ops, nops, &md, words))) return r;
    if ((r = enc_flat(mnem, ops, nops, &md, words))) return r;
    if ((r = enc_ds(mnem, ops, nops, &md, words))) return r;
    if ((r = enc_mubuf(mnem, ops, nops, &md, words))) return r;
    if ((r = enc_sopk(mnem, ops, nops, words))) return r;
    if ((r = enc_sopp(mnem, ops, nops, words))) return r;
    return -ENOSYS;
}

/* ---- two-pass assembly ---- */

/* A label name must fit in struct operand's text so a branch can name it. */
enum { MAX_LABELS = 512, LABEL_NAME = 64 };

struct asm_label { char name[LABEL_NAME]; size_t offset; };

static int is_ident_char(int c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '$';
}

/* Drop ';' and "//" comments, in place. */
static void strip_comment(char *s) {
    for (char *p = s; *p; ++p) {
        if (*p == ';') { *p = 0; return; }
        if (p[0] == '/' && p[1] == '/') { *p = 0; return; }
    }
}

static int label_lookup(const struct asm_label *labels, int count,
                        const char *name, size_t *offset) {
    for (int i = 0; i < count; ++i)
        if (!strcmp(labels[i].name, name)) { *offset = labels[i].offset; return 0; }
    return -ENOENT;
}

/* A branch operand that names a label (rather than an immediate) is parsed
 * back out of the source line; returns 1 and fills name when found. */
static int branch_label_operand(const char *line, char *name, size_t name_size) {
    const char *p = line;
    while (*p && *p != ' ' && *p != '\t') ++p;
    char tok[96];
    const char *q = p;
    if (next_token(&q, tok, sizeof(tok))) return 0;
    struct operand o;
    if (parse_operand(tok, &o)) return 0;
    if (o.kind != OP_LABEL) return 0;
    snprintf(name, name_size, "%s", o.text);
    return 1;
}

static int is_branch_mnemonic(const char *line) {
    return !strncmp(line, "s_branch", 8) || !strncmp(line, "s_cbranch", 9);
}

static int diag_fail(struct amdoss_asm_diag *diag, unsigned line, const char *text, int err) {
    if (diag) {
        diag->line = line;
        snprintf(diag->text, sizeof(diag->text), "%s", text);
    }
    return err;
}

/* Walk the source once. Label offsets are recorded into labels (sized pass)
 * or used to patch branch displacements (resolve pass). When out is NULL the
 * pass only counts words; otherwise it writes little-endian machine code. */
static int assemble_pass(char *buf, struct asm_label *labels, int *nlabels,
                         unsigned char *out, size_t out_size, size_t *nwords,
                         int resolve, struct amdoss_asm_diag *diag) {
    char *line = buf;
    unsigned lineno = 0;
    for (;;) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        ++lineno;
        size_t line_len = strlen(line);
        while (line_len && (line[line_len - 1] == '\r' || line[line_len - 1] == ' '))
            line[--line_len] = 0;
        strip_comment(line);

        char *p = line;
        for (;;) {
            while (*p == ' ' || *p == '\t') ++p;
            if (!*p) break;

            char *q = p;
            while (is_ident_char((unsigned char)*q)) ++q;
            int is_label = q > p && *q == ':';

            /* ".text" is the only directive; it selects the one code section
             * and carries no machine code. Any other '.' word is a typo or an
             * unsupported directive, and silently skipping it would change
             * the program. */
            if (*p == '.' && !is_label) {
                if (!strcmp(p, ".text")) break;
                return diag_fail(diag, lineno, p, -EINVAL);
            }

            if (is_label) {
                *q = 0;
                if (!resolve) {
                    if (*nlabels >= MAX_LABELS) return diag_fail(diag, lineno, p, -E2BIG);
                    if (strlen(p) >= LABEL_NAME) return diag_fail(diag, lineno, p, -ENAMETOOLONG);
                    size_t existing;
                    if (!label_lookup(labels, *nlabels, p, &existing))
                        return diag_fail(diag, lineno, p, -EEXIST);
                    snprintf(labels[*nlabels].name, LABEL_NAME, "%s", p);
                    labels[*nlabels].offset = *nwords * 4;
                    ++*nlabels;
                }
                p = q + 1;
                continue;
            }

            uint32_t w[3] = { 0, 0, 0 };
            int n = amdoss_asm_encode(p, w);
            if (n < 0) return diag_fail(diag, lineno, p, n);

            if (resolve && is_branch_mnemonic(p)) {
                char name[LABEL_NAME];
                if (branch_label_operand(p, name, sizeof(name))) {
                    size_t target;
                    int r = label_lookup(labels, *nlabels, name, &target);
                    if (r) return diag_fail(diag, lineno, p, r);
                    int64_t disp = ((int64_t)target - (int64_t)(*nwords * 4 + 4)) / 4;
                    if (disp < -32768 || disp > 32767) return diag_fail(diag, lineno, p, -ERANGE);
                    w[0] = (w[0] & 0xFFFF0000u) | ((uint32_t)disp & 0xFFFFu);
                }
            }

            if (out) {
                if ((*nwords + (size_t)n) * 4 > out_size) return diag_fail(diag, lineno, p, -ENOSPC);
                for (int i = 0; i < n; ++i) {
                    uint32_t v = w[i];
                    unsigned char *dst = out + (*nwords + (size_t)i) * 4;
                    dst[0] = (unsigned char)(v & 0xFFu);
                    dst[1] = (unsigned char)((v >> 8) & 0xFFu);
                    dst[2] = (unsigned char)((v >> 16) & 0xFFu);
                    dst[3] = (unsigned char)((v >> 24) & 0xFFu);
                }
            }
            *nwords += (size_t)n;
            break;
        }
        if (!nl) break;
        line = nl + 1;
    }
    return 0;
}

int amdoss_asm_assemble_diag(const char *text, unsigned char *out, size_t out_size,
                             struct amdoss_asm_diag *diag) {
    if (diag) { diag->line = 0; diag->text[0] = 0; }
    if (!text || !out) return -EINVAL;
    size_t len = strlen(text);
    char *sizing = malloc(len + 1);
    char *resolving = malloc(len + 1);
    if (!sizing || !resolving) { free(sizing); free(resolving); return -ENOMEM; }
    memcpy(sizing, text, len + 1);
    memcpy(resolving, text, len + 1);

    struct asm_label labels[MAX_LABELS];
    int nlabels = 0;
    size_t words = 0;
    int r = assemble_pass(sizing, labels, &nlabels, NULL, 0, &words, 0, diag);
    if (r) goto done;
    if (words * 4 > out_size) { r = -ENOSPC; goto done; }
    size_t written = 0;
    r = assemble_pass(resolving, labels, &nlabels, out, out_size, &written, 1, diag);
    if (r) goto done;
    if (written != words) { r = -EIO; goto done; }
    r = (int)(words * 4);
done:
    free(sizing);
    free(resolving);
    return r;
}

int amdoss_asm_assemble(const char *text, unsigned char *out, size_t out_size) {
    return amdoss_asm_assemble_diag(text, out, out_size, NULL);
}
