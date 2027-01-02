/* SPDX-License-Identifier: MIT */
/* A self-contained assembler for the GFX11 subset of AMDHSA kernels that
 * kiln emits. Encodings follow the GFX11 ISA and were checked byte-for-byte
 * against llvm-mc for gfx1151 (tests/asm_encode.c). No clang, ld.lld, or other
 * external tool is required. */
#include <kiln/asm.h>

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
    uint32_t count;     /* registers named by a v[a:b] or s[a:b] range */
    uint32_t neg, abs;  /* VOP3 source modifiers: -x, |x|, neg(x), abs(x) */
    char text[192];
};

/* Trailing instruction modifiers, parsed out of the operand text first. */
struct mods {
    uint32_t glc, slc, dlc, gds, offen, idxen;
    long long offset;              /* offset:N */
    uint32_t offset0, offset1;     /* offset0:N offset1:N (DS two-address forms) */
    /* VALU modifiers. The *_set flags record that the text named the field,
     * so an encoder that has no such field can refuse it. */
    uint32_t clamp, omod, op_sel, op_sel_hi, neg_lo, neg_hi;
    int omod_set, op_sel_set, op_sel_hi_set, neg_lo_set, neg_hi_set;
    /* DPP control: the 9-bit control word, the row/bank masks, and the two
     * flag bits. dpp_set records that the instruction named a DPP control at
     * all, so an encoder that has no DPP form can refuse it. */
    uint32_t dpp_ctrl, dpp_row_mask, dpp_bank_mask, dpp_bound_ctrl, dpp_fi;
    int dpp_set, dpp_rm_set, dpp_bm_set;
};

/* Why the last encode on this thread failed, for kiln_asm_diag.message.
 * Encoders call reject() at the point they know the reason. */
static _Thread_local const char *last_reason;

static int reject(const char *why) { last_reason = why; return -EINVAL; }
static int reject_range(const char *why) { last_reason = why; return -ERANGE; }

static void skip_space(const char **p) { while (**p == ' ' || **p == '\t') ++(*p); }

static int next_token(const char **p, char *out, size_t out_size) {
    skip_space(p);
    if (!**p) return -EINVAL;
    size_t n = 0;
    /* '|' separates s_delay_alu fields, but a token that opens with '|'
     * (or '-|') is an absolute-value source, |x|, and runs to its closing
     * bar. */
    int bars = (**p == '|' || ((*p)[0] == '-' && (*p)[1] == '|')) ? 2 : 0;
    /* Commas inside parentheses (sendmsg(a, b, c), hwreg(r, o, s)) and
     * brackets (v[0:1], op_sel:[0,1]) belong to the token. */
    int depth = 0;
    while (**p && ((**p != ',' && (**p != '|' || bars)) || depth)) {
        if (**p == '(' || **p == '[') ++depth;
        else if ((**p == ')' || **p == ']') && depth) --depth;
        if (**p == '|') --bars;
        if (n + 1 < out_size) out[n++] = **p;
        ++(*p);
    }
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

/* Parse "a:b]" after the '[' of a register range. */
static int parse_range(const char *s, unsigned limit, struct operand *out) {
    char *end;
    unsigned long lo = strtoul(s, &end, 10);
    if (end == s || *end != ':') return reject("malformed register range");
    const char *hs = end + 1;
    unsigned long hi = strtoul(hs, &end, 10);
    if (end == hs || end[0] != ']' || end[1]) return reject("malformed register range");
    if (hi < lo || hi > limit) return reject_range("register range out of bounds");
    out->value = (uint32_t)lo;
    out->count = (uint32_t)(hi - lo + 1);
    return 0;
}

/* A token that names a number: optional sign, then a digit or '.'. Words
 * such as "inf" and "nan" are not numbers in assembly source. */
static int looks_numeric(const char *t) {
    if (*t == '-' || *t == '+') ++t;
    return (*t >= '0' && *t <= '9') || (*t == '.' && t[1] >= '0' && t[1] <= '9');
}

static int parse_operand(const char *tok, struct operand *out) {
    memset(out, 0, sizeof(*out));
    if (strlen(tok) >= sizeof(out->text)) return reject("operand too long");
    /* Source modifiers wrap the operand: -x, |x|, -|x|, neg(x), abs(x).
     * A leading '-' on a number is a negative literal, not a modifier. */
    char inner[192];
    uint32_t neg = 0, abs = 0;
    const char *t = tok;
    for (;;) {
        size_t len = strlen(t);
        if (t[0] == '-' && !looks_numeric(t)) { neg = 1; ++t; continue; }
        if (!strncmp(t, "neg(", 4) && len > 5 && t[len - 1] == ')') {
            neg = 1;
            snprintf(inner, sizeof(inner), "%.*s", (int)(len - 5), t + 4);
            t = inner;
            continue;
        }
        if (!strncmp(t, "abs(", 4) && len > 5 && t[len - 1] == ')') {
            abs = 1;
            snprintf(inner, sizeof(inner), "%.*s", (int)(len - 5), t + 4);
            t = inner;
            continue;
        }
        if (t[0] == '|' && len > 2 && t[len - 1] == '|') {
            abs = 1;
            snprintf(inner, sizeof(inner), "%.*s", (int)(len - 2), t + 1);
            t = inner;
            continue;
        }
        break;
    }
    if (neg || abs) {
        char copy[192];
        snprintf(copy, sizeof(copy), "%s", t);
        int r = parse_operand(copy, out);
        if (r) return r;
        if (out->kind == OP_LABEL) return reject("source modifiers need a register or constant");
        out->neg = neg;
        out->abs = abs;
        snprintf(out->text, sizeof(out->text), "%s", tok);
        return 0;
    }
    snprintf(out->text, sizeof(out->text), "%s", tok);
    out->count = 1;
    if (tok[0] == 'v' && tok[1] == '[') {
        out->kind = OP_VPAIR;
        return parse_range(tok + 2, 255, out);
    }
    if (tok[0] == 's' && tok[1] == '[') {
        out->kind = OP_SPAIR;
        /* s105 is the last SGPR GFX11 addresses by index; codes above it
         * name vcc, m0, exec and other special registers. */
        int r = parse_range(tok + 2, 105, out);
        if (r) return r;
        /* GFX11 SGPR tuples are aligned to two registers, or four for
         * tuples of four or more. */
        unsigned align = out->count >= 4 ? 4 : out->count >= 2 ? 2 : 1;
        if (out->value % align) return reject("misaligned SGPR range");
        return 0;
    }
    if (tok[0] == 'v' && tok[1] >= '0' && tok[1] <= '9') {
        char *end = NULL;
        unsigned long n = strtoul(tok + 1, &end, 10);
        if (*end) return reject("malformed VGPR");
        if (n > 255) return reject_range("VGPR index out of range");
        out->kind = OP_VGPR; out->value = (uint32_t)n; return 0;
    }
    if (tok[0] == 's' && tok[1] >= '0' && tok[1] <= '9') {
        char *end = NULL;
        unsigned long n = strtoul(tok + 1, &end, 10);
        if (*end) return reject("malformed SGPR");
        if (n > 105) return reject_range("SGPR index out of range");
        out->kind = OP_SGPR; out->value = (uint32_t)n; return 0;
    }
    uint32_t code = 0;
    if (!named_sgpr(tok, &code)) { out->kind = OP_SGPR; out->value = code; return 0; }
    if (looks_numeric(tok)) {
        out->kind = OP_LITERAL;
        char *end = NULL;
        errno = 0;
        long long v = strtoll(tok, &end, 0);
        if (end != tok && *end == 0) {
            /* A 32-bit field holds -2^31..2^32-1; anything wider would be
             * silently truncated. */
            if (errno || v < -2147483648LL || v > 0xFFFFFFFFLL)
                return reject_range("literal does not fit in 32 bits");
            out->value = (uint32_t)v;
            return 0;
        }
        float f = strtof(tok, &end);
        if (end != tok && *end == 0) { memcpy(&out->value, &f, 4); return 0; }
        return reject("malformed number");
    }
    out->kind = OP_LABEL;
    return 0;
}

static int sgpr_code(const struct operand *o, uint32_t *out) {
    if (o->kind != OP_SGPR && o->kind != OP_SPAIR) return -EINVAL;
    *out = o->value; return 0;
}

/* GFX11 inline constants: 0..64 at 128..192, -1..-16 at 193..208, and the
 * float set 0.5, -0.5, 1, -1, 2, -2, 4, -4, 1/(2*pi) at 240..248. Returns 1
 * and the operand code when v is inline, else 0. */
static int inline_constant(uint32_t v, uint32_t *code) {
    static const uint32_t floats[] = { 0x3f000000u, 0xbf000000u, 0x3f800000u,
                                       0xbf800000u, 0x40000000u, 0xc0000000u,
                                       0x40800000u, 0xc0800000u, 0x3e22f983u };
    if (v <= 64) { *code = 128u + v; return 1; }
    if (v >= 0xfffffff0u) { *code = 192u + (0u - v); return 1; }
    for (uint32_t i = 0; i < sizeof(floats) / sizeof(*floats); ++i)
        if (v == floats[i]) { *code = 240u + i; return 1; }
    return 0;
}

/* VOP src: SGPR 0..127, inline constants, VGPR 256..511, or 255 with a
 * trailing literal (returns 1). */
static int vop_src(const struct operand *o, uint32_t *out, uint32_t *lit) {
    if (o->kind == OP_VGPR || o->kind == OP_VPAIR) { *out = 256u + o->value; return 0; }
    if (o->kind == OP_SGPR || o->kind == OP_SPAIR) { *out = o->value; return 0; }
    if (o->kind != OP_LITERAL) return reject("expected a register or constant");
    if (inline_constant(o->value, out)) return 0;
    *out = 255u; *lit = o->value; return 1;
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
    if (o->kind != OP_LITERAL) return reject("expected an SGPR or constant");
    if (inline_constant(o->value, code)) return 0;
    *code = 255u; *lit = o->value; return 1;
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
#include "asm_mod_tables.h"

static uint32_t table_op(const struct name_op *t, size_t n, const char *name, int *found) {
    for (size_t i = 0; i < n; ++i)
        if (strcmp(name, t[i].name) == 0) { *found = 1; return t[i].op; }
    *found = 0;
    return 0;
}

static int imm16(const struct operand *o, uint32_t *out);
static int sendmsg_id(const char *text, uint32_t *out);
static int parse_dpp_mod(const char *buf, struct mods *md);

static int enc_sop1(const char *m, const struct operand *o, int n, uint32_t w[3]) {
    int found; uint32_t op = table_op(sop1_defs, sizeof(sop1_defs) / sizeof(*sop1_defs), m, &found);
    if (!found) return 0;
    uint32_t sdst, ss0 = 0;
    int src_only = !strcmp(m, "s_setpc_b64") || !strcmp(m, "s_rfe_b64");
    int dst_only = !strcmp(m, "s_getpc_b64");
    if (n != (src_only || dst_only ? 1 : 2)) return reject("wrong number of operands");
    /* s_setpc_b64 and s_rfe_b64 have no destination: their one operand is
     * the source, and the destination field stays zero. */
    if (src_only) {
        uint32_t lit0 = 0;
        int nl = sop_src(&o[0], &ss0, &lit0);
        if (nl != 0) return nl < 0 ? nl : reject("source must be an SGPR pair");
        w[0] = sop1(op, 0, ss0);
        return 1;
    }
    if (sgpr_code(&o[0], &sdst)) return reject("destination must be an SGPR");
    if (dst_only) { w[0] = sop1(op, sdst, 0); return 1; }
    /* s_sendmsg_rtn_* name the message in the source field. */
    if (!strncmp(m, "s_sendmsg_rtn_", 14)) {
        uint32_t msg;
        int r = o[1].kind == OP_LITERAL ? imm16(&o[1], &msg) : sendmsg_id(o[1].text, &msg);
        if (r) return r;
        if (msg > 0xFFu) return reject_range("message id out of range");
        w[0] = sop1(op, sdst, msg);
        return 1;
    }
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
    if (n != 3) return reject("wrong number of operands");
    uint32_t sdst, ss0, ss1;
    if (sgpr_code(&o[0], &sdst)) return reject("destination must be an SGPR");
    /* SOP2 word layout: sdst[22:16], ss0[15:8] = third operand, ss1[7:0] = second. */
    uint32_t lit = 0;
    int need_lit = sop_src(&o[1], &ss1, &lit);
    if (need_lit < 0) return need_lit;
    uint32_t lit2 = 0;
    int need_lit2 = sop_src(&o[2], &ss0, &lit2);
    if (need_lit2 < 0) return need_lit2;
    /* SOP2 has room for one literal; two operands may share it only when
     * they are the same value. */
    if (need_lit && need_lit2 && lit != lit2) return reject("only one unique literal is allowed");
    w[0] = sop2(op, sdst, ss0, ss1);
    if (need_lit || need_lit2) { w[1] = need_lit ? lit : lit2; return 2; }
    return 1;
}

static int enc_sopc(const char *m, const struct operand *o, int n, uint32_t w[3]) {
    int found; uint32_t op = table_op(sopc_defs, sizeof(sopc_defs) / sizeof(*sopc_defs), m, &found);
    if (!found) return 0;
    if (n != 2) return reject("wrong number of operands");
    uint32_t ss0, ss1;
    uint32_t lit = 0, lit2 = 0;
    int need_lit = sop_src(&o[0], &ss0, &lit);
    if (need_lit < 0) return need_lit;
    int need_lit2 = sop_src(&o[1], &ss1, &lit2);
    if (need_lit2 < 0) return need_lit2;
    if (need_lit && need_lit2 && lit != lit2) return reject("only one unique literal is allowed");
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
        if (n != 3 || o[0].kind != OP_VGPR || o[2].kind != OP_VGPR) return reject("expected vdst, src0, vsrc1");
        uint32_t src0, is_vgpr = 0;
        if (o[1].kind == OP_VGPR) { src0 = o[1].value; is_vgpr = 1; }
        else if (o[1].kind == OP_SGPR) src0 = o[1].value;
        else return reject("src0 must be a register");
        w[0] = (0x5Eu << 24) | (o[0].value << 17) | (o[2].value << 9) |
               (is_vgpr << 8) | (src0 & 0xFFu);
        return 1;
    }
    if (n < 1 || n > 2) return reject("wrong number of operands");
    /* v_readfirstlane_b32 writes an SGPR; every other VOP1 writes a VGPR. */
    if (!strcmp(m, "v_readfirstlane_b32_e32") || !strcmp(m, "v_readfirstlane_b32")) {
        uint32_t sdst;
        if (n != 2 || sgpr_code(&o[0], &sdst)) return reject("expected an SGPR destination and one source");
        uint32_t src0 = 0, lit = 0;
        int need_lit = vop_src(&o[1], &src0, &lit);
        if (need_lit < 0) return need_lit;
        if (need_lit) return reject("a literal is not allowed here");
        w[0] = vop1(op, sdst, src0);
        return 1;
    }
    if (o[0].kind != OP_VGPR && o[0].kind != OP_VPAIR) return reject("destination must be a VGPR");
    uint32_t src0 = 0, lit = 0;
    int need_lit = 0;
    if (n == 2) { int r = vop_src(&o[1], &src0, &lit); if (r < 0) return r; need_lit = r; }
    /* GFX11 True16 VOP1: bit 7 of a 16-bit VGPR operand selects .h instead of
     * v128..v255. Reject >= v128 on 16-bit operands so callers use _e64. */
    {
        int dst16 = 0, src16 = 0;
        if (!strcmp(m, "v_cvt_f32_f16_e32") || !strcmp(m, "v_cvt_f32_bf16_e32") ||
            !strcmp(m, "v_cvt_i32_i16_e32") || !strcmp(m, "v_cvt_u32_u16_e32")) {
            src16 = 1;
        } else if (!strcmp(m, "v_cvt_f16_f32_e32") || !strcmp(m, "v_cvt_bf16_f32_e32")) {
            dst16 = 1;
        } else if (strcmp(m, "v_cvt_pkrtz_f16_f32_e32") &&
                   strcmp(m, "v_mov_b16_e32") &&
                   (strstr(m, "_f16_e32") || strstr(m, "_bf16_e32") ||
                    strstr(m, "_i16_e32") || strstr(m, "_u16_e32") ||
                    strstr(m, "_b16_e32"))) {
            dst16 = 1;
            src16 = 1;
        }
        if (dst16 && o[0].value >= 128u)
            return reject("GFX11 True16 VOP1 destination must be v0..v127 (use _e64)");
        if (src16 && n == 2 && src0 >= 384u)
            return reject("GFX11 True16 VOP1 source must be v0..v127 (use _e64)");
    }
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
        if (n != 4 || o[0].kind != OP_VGPR) return reject("expected vdst, src0, K, vsrc1 (fmamk) or vdst, src0, vsrc1, K (fmaak)");
        const struct operand *kop = &o[is_fmamk ? 2 : 3], *vop = &o[is_fmamk ? 3 : 2];
        if (kop->kind != OP_LITERAL) return reject("K must be a constant");
        if (vop->kind != OP_VGPR) return reject("vsrc1 must be a VGPR");
        uint32_t src0, src0_lit = 0;
        int r = vop_src(&o[1], &src0, &src0_lit);
        if (r < 0) return r;
        /* src0 may itself be a literal only if it is K: both share the one
         * literal word. */
        if (r && src0_lit != kop->value) return reject("only one unique literal is allowed");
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
        if (n != 5) return reject("expected vdst, vcc_lo, src0, vsrc1, vcc_lo");
        if (o[0].kind != OP_VGPR || o[3].kind != OP_VGPR) return reject("vdst and vsrc1 must be VGPRs");
        uint32_t sdst, src0, ssrc2, lit = 0;
        if (sgpr_code(&o[1], &sdst) || sdst != 106) return reject("the e32 carry-out is implicitly vcc_lo");
        int need_lit = vop_src(&o[2], &src0, &lit);
        if (need_lit < 0) return need_lit;
        if (sgpr_code(&o[4], &ssrc2) || ssrc2 != 106) return reject("the e32 carry-in is implicitly vcc_lo");
        w[0] = vop2(op, o[0].value, src0, o[3].value);
        if (need_lit) { w[1] = lit; return 2; }
        return 1;
    }
    int want = 3;
    /* v_cndmask_b32_e32 carries a 4th, ignored mask operand (implicit VCC). */
    int is_cndmask = !strcmp(m, "v_cndmask_b32_e32");
    if (is_cndmask) want = 4;
    if (n != want) return reject("wrong number of operands");
    if (o[0].kind != OP_VGPR) return reject("destination must be a VGPR");
    if (is_cndmask) {
        uint32_t mask;
        if (sgpr_code(&o[3], &mask) || mask != 106) return reject("the e32 mask is implicitly vcc_lo");
    }
    /* o[1] is SRC0 (any operand form); o[2] is VSRC1, which is VGPR only. */
    uint32_t src0, vsrc1, lit = 0;
    int need_lit = vop_src(&o[1], &src0, &lit);
    if (need_lit < 0) return need_lit;
    if (o[2].kind != OP_VGPR) return reject("vsrc1 must be a VGPR");
    vsrc1 = o[2].value;
    /* GFX11 True16 VOP2: 16-bit VGPR operands only address v0..v127. */
    if ((strstr(m, "_f16_e32") || strstr(m, "_bf16_e32")) &&
        strcmp(m, "v_cvt_pk_rtz_f16_f32_e32") &&
        strcmp(m, "v_dot2acc_f32_f16_e32") &&
        strcmp(m, "v_dot2acc_f32_bf16_e32")) {
        if (o[0].value >= 128u || src0 >= 384u || vsrc1 >= 128u)
            return reject("GFX11 True16 VOP2 operands must be v0..v127 (use _e64)");
    }
    w[0] = vop2(op, o[0].value, src0, vsrc1);
    if (need_lit) { w[1] = lit; return 2; }
    return 1;
}

static int enc_vopc(const char *m, const struct operand *o, int n, uint32_t w[3]) {
    int found; uint32_t op = table_op(vopc_defs, sizeof(vopc_defs) / sizeof(*vopc_defs), m, &found);
    /* The v_cmpx_* e32 forms share the v_cmp_* e32 opcode with bit 24 set and
     * write EXEC_LO implicitly, so they take one fewer operand. */
    int is_cmpx = 0;
    if (!found && !strncmp(m, "v_cmpx_", 7)) {
        char cmpname[64];
        snprintf(cmpname, sizeof(cmpname), "v_cmp_%s", m + 7);
        op = table_op(vopc_defs, sizeof(vopc_defs) / sizeof(*vopc_defs), cmpname, &found);
        if (found) { op |= 0x100u; is_cmpx = 1; }
    }
    if (!found) return 0;
    int idx = 0;
    if (is_cmpx) {
        if (n != 2) return reject("v_cmpx_*_e32 takes two sources; exec_lo is implicit");
    } else {
        if (n != 3) return reject("wrong number of operands");
        uint32_t sdst;
        if (sgpr_code(&o[0], &sdst) || sdst != 106) return reject("the e32 compare writes vcc_lo implicitly");
        idx = 1;
    }
    /* src0 may be a 32-bit literal, carried in the next word as for VOP1/VOP2. */
    uint32_t src0, vsrc1, lit = 0;
    int need_lit = vop_src(&o[idx], &src0, &lit);
    if (need_lit < 0) return need_lit;
    if (o[idx + 1].kind != OP_VGPR && o[idx + 1].kind != OP_VPAIR) return reject("vsrc1 must be a VGPR");
    vsrc1 = o[idx + 1].value;
    /* GFX11 True16 VOPC: 16-bit compare operands only address v0..v127. */
    if (strstr(m, "_f16_e32") || strstr(m, "_bf16_e32") ||
        strstr(m, "_i16_e32") || strstr(m, "_u16_e32")) {
        int is_class = strstr(m, "_class_f16_e32") != NULL || strstr(m, "_class_bf16_e32") != NULL;
        if (src0 >= 384u || (!is_class && vsrc1 >= 128u))
            return reject("GFX11 True16 VOPC operands must be v0..v127 (use _e64)");
    }
    w[0] = vopc(op, src0, vsrc1);
    if (need_lit) { w[1] = lit; return 2; }
    return 1;
}

/* VOP3 forms that write a VGPR result and an SGPR carry or mask. */
static int vop3_two_dest(const char *m) {
    static const char *const names[] = {
        "v_add_co_u32", "v_sub_co_u32", "v_subrev_co_u32",
        "v_add_co_ci_u32_e64", "v_sub_co_ci_u32_e64", "v_subrev_co_ci_u32_e64",
        "v_mad_u64_u32", "v_mad_i64_i32", "v_div_scale_f32", "v_div_scale_f64",
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i)
        if (!strcmp(m, names[i])) return 1;
    return 0;
}

/* A VOP3 source: any operand form. Literals share one trailing word, so
 * every literal source must carry the same value. */
static int vop3_src(const struct operand *o, uint32_t *code, uint32_t *lit, int *have_lit) {
    uint32_t v = 0;
    int r = vop_src(o, code, &v);
    if (r < 0) return r;
    if (r) {
        if (*have_lit && *lit != v) return reject("only one unique literal is allowed");
        *lit = v;
        *have_lit = 1;
    }
    return 0;
}

/* Source modifiers of up to three operands as neg [63:61] and abs [10:8]
 * masks, bit i for source i. */
static void src_mods(const struct operand *o, int n, uint32_t *neg, uint32_t *abs) {
    *neg = *abs = 0;
    for (int i = 0; i < n && i < 3; ++i) {
        *neg |= o[i].neg << i;
        *abs |= o[i].abs << i;
    }
}

static int enc_vop3(const char *m, const struct operand *o, int n, const struct mods *md, uint32_t w[3]) {
    int found; uint32_t op = table_op(vop3_defs, sizeof(vop3_defs) / sizeof(*vop3_defs), m, &found);
    /* The v_cmpx_* mnemonics share the v_cmp_* opcode with bit 7 set. */
    char cmpname[64];
    const char *found_name = m;
    if (!found && !strncmp(m, "v_cmpx_", 7)) {
        snprintf(cmpname, sizeof(cmpname), "v_cmp_%s", m + 7);
        op = table_op(vop3_defs, sizeof(vop3_defs) / sizeof(*vop3_defs), cmpname, &found);
        if (found) { op |= 0x80u; found_name = cmpname; }
    }
    if (!found) return 0;
    if (n < 2 || n > 5) return reject("wrong number of operands");
    /* VOP3 compare forms occupy opcodes 0x000-0x0FF. The v_cmp_* family
     * writes an explicit SGPR mask (the first operand); the v_cmpx_* family
     * writes the implicit EXEC mask and has no mask operand, so its first
     * operand is the source. Both carry the mask in word0[7:0]. */
    int is_cmp = op < 0x100u;
    int is_cmpx = is_cmp && !strncmp(m, "v_cmpx_", 7);
    uint32_t vdst = 0, sdst = 0, src0 = 0, src1 = 0, src2 = 0, lit = 0;
    int have_lit = 0;
    int idx = 0;
    if (is_cmp && !is_cmpx) {
        if (sgpr_code(&o[idx], &sdst)) return reject("compare destination must be an SGPR");
        ++idx;
    } else if (is_cmpx) {
        sdst = 0x7E;   /* implicit EXEC_LO destination */
    } else {
        if (o[idx].kind == OP_VGPR || o[idx].kind == OP_VPAIR) vdst = o[idx].value;
        else if (!strcmp(m, "v_readlane_b32") && o[idx].kind == OP_SGPR) vdst = o[idx].value;
        else return reject("destination must be a VGPR");
        ++idx;
        /* The two-destination forms take an explicit SGPR after vdst. */
        if (vop3_two_dest(m)) {
            if (idx >= n || (o[idx].kind != OP_SGPR && o[idx].kind != OP_SPAIR))
                return reject("second destination must be an SGPR");
            sdst = o[idx].value;
            ++idx;
        }
    }
    if (idx >= n) return reject("missing source operand");
    uint32_t neg, abs;
    src_mods(&o[idx], n - idx, &neg, &abs);
    /* Which modifiers this opcode has, as llvm-mc accepts them. v_cmpx_*
     * share their v_cmp_* entry. */
    {
        int known;
        uint32_t allowed = table_op(vop3_mod_defs, sizeof(vop3_mod_defs) / sizeof(*vop3_mod_defs),
                                    found_name, &known);
        if (!known) allowed = 0;
        if (md->clamp && !(allowed & MOD_CLAMP)) return reject("this instruction takes no clamp");
        if (md->omod_set && !(allowed & MOD_OMOD)) return reject("this instruction takes no output modifier");
        if (md->op_sel_set && !(allowed & MOD_OPSEL)) return reject("this instruction takes no op_sel");
        if (neg && !(allowed & MOD_NEG)) return reject("this instruction takes no negated source");
        if (abs && !(allowed & MOD_ABS)) return reject("this instruction takes no absolute-value source");
    }
    for (int i = 0; i < idx; ++i)
        if (o[i].neg || o[i].abs) return reject("a destination takes no source modifier");
    if (md->op_sel_hi_set || md->neg_lo_set || md->neg_hi_set)
        return reject("op_sel_hi, neg_lo and neg_hi apply only to VOP3P");
    if (md->op_sel_set && md->op_sel_set != n - idx + 1)
        return reject("op_sel needs one flag per source plus the destination");
    /* op_sel puts source i's flag at bit 11+i and the destination's at 14. */
    uint32_t op_sel = 0;
    if (md->op_sel_set) {
        int ns = n - idx;
        op_sel = (md->op_sel & ((1u << ns) - 1)) | (((md->op_sel >> ns) & 1u) << 3);
    }
    uint32_t *srcs[3] = { &src0, &src1, &src2 };
    for (int s = 0; idx < n; ++s, ++idx) {
        if (s == 3) return reject("too many operands");
        int r = vop3_src(&o[idx], srcs[s], &lit, &have_lit);
        if (r) return r;
    }
    w[0] = vop3_w0(op, vdst, sdst);
    /* Compares keep their mask SGPR in [7:0] and have no output modifier. */
    if (is_cmp && md->omod_set) return reject("a compare takes no output modifier");
    w[0] |= (abs << 8) | (op_sel << 11) | (md->clamp << 15);
    w[1] = vop3_w1(src0, src1, src2) | (md->omod << 27) | (neg << 29);
    if (have_lit) { w[2] = lit; return 3; }
    return 2;
}

/* ---- SOPP / SOPK ---- */

/* VOP3P: packed math, dot products and WMMA. Word 0 holds the opcode in
 * [22:16] under the 0xCC prefix; the default op_sel_hi of all ones is word 0
 * bit 14 and word 1 bits [28:27]. WMMA operands name register ranges by
 * their first register. Modifier operands (op_sel, neg_lo) are not
 * supported and are rejected rather than ignored. */
static int enc_vop3p(const char *m, const struct operand *o, int n, const struct mods *md, uint32_t w[3]) {
    int found; uint32_t op = table_op(vop3p_defs, sizeof(vop3p_defs) / sizeof(*vop3p_defs), m, &found);
    if (!found) return 0;
    if (op > 0x7Fu) return reject("VOP3P opcode does not fit its 7-bit field");
    /* WMMA reads and writes register tuples; the packed and dot forms write
     * one VGPR. Packed ops select halves with op_sel (low result) and
     * op_sel_hi (high result) and negate them with neg_lo/neg_hi; the
     * v_fma_mix* forms reuse those fields per source, with neg_hi as abs. */
    int is_wmma = !strncmp(m, "v_wmma_", 7);
    int is_mix = !strncmp(m, "v_fma_mix", 9);
    if (n < 3 || n > 4) return reject("wrong number of operands");
    if (is_wmma ? o[0].kind != OP_VPAIR : o[0].kind != OP_VGPR)
        return reject(is_wmma ? "WMMA destination must be a VGPR range" : "destination must be one VGPR");
    int ns = n - 1;
    uint32_t all = (1u << ns) - 1;
    if (md->omod_set) return reject("VOP3P has no output modifier");
    if ((md->op_sel_set && md->op_sel_set != ns) || (md->op_sel_hi_set && md->op_sel_hi_set != ns) ||
        (md->neg_lo_set && md->neg_lo_set != ns) || (md->neg_hi_set && md->neg_hi_set != ns))
        return reject("VOP3P modifier lists need one flag per source");
    uint32_t neg, abs;
    src_mods(&o[1], ns, &neg, &abs);
    if (o[0].neg || o[0].abs) return reject("a destination takes no source modifier");
    if (!is_mix && abs) return reject("packed sources take no absolute value");
    if (is_mix && (md->neg_lo_set || md->neg_hi_set))
        return reject("v_fma_mix* takes -x and |x| rather than neg_lo/neg_hi");
    /* With no op_sel_hi list, packed ops read the high halves (all ones)
     * and v_fma_mix* reads 32-bit sources (all zeros). Flags for sources an
     * instruction lacks stay at their default of one. */
    uint32_t op_sel_hi = md->op_sel_hi_set ? md->op_sel_hi | (7u & ~all) : (is_mix ? 0 : 7u);
    uint32_t neg_lo = is_mix ? neg : md->neg_lo | neg;
    uint32_t neg_hi = is_mix ? abs : md->neg_hi;
    /* WMMA tuples take neg_lo/neg_hi lists and op_sel on the accumulator
     * only; whole-tuple -x or |x| does not exist. */
    if (is_wmma && (md->op_sel_hi_set || neg || (md->op_sel & 3u)))
        return reject("WMMA takes neg_lo, neg_hi and op_sel:[0,0,x] only");
    uint32_t src[3] = { 0, 0, 0 }, lit = 0;
    int have_lit = 0;
    for (int i = 1; i < n; ++i) {
        if (is_wmma && o[i].kind != OP_VPAIR) return reject("WMMA sources must be VGPR ranges");
        int r = vop3_src(&o[i], &src[i - 1], &lit, &have_lit);
        if (r) return r;
    }
    w[0] = (0xCCu << 24) | (op << 16) | (md->clamp << 15) | (((op_sel_hi >> 2) & 1u) << 14) |
           (md->op_sel << 11) | (neg_hi << 8) | o[0].value;
    w[1] = vop3_w1(src[0], src[1], src[2]) | ((op_sel_hi & 3u) << 27) | (neg_lo << 29);
    if (have_lit) { w[2] = lit; return 3; }
    return 2;
}

/* DPP (data-parallel primitives) add a cross-lane select to a VOP1, VOP2,
 * VOPC or VOP3 opcode. The 32-bit forms keep their ordinary first word but
 * replace the SRC0 field with the 0x0FA marker; the 64-bit forms keep their
 * two VOP3 words and add a third. The SRC0 VGPR index and the DPP control
 * then live in the next word: [7:0] src0, [16:8] control, [18] fi, [19]
 * bound_ctrl, [20..23] the four source sign/abs bits, [27:24] bank_mask and
 * [31:28] row_mask. All DPP sources must be VGPRs. */
static uint32_t dpp_word(uint32_t src0, uint32_t mod, const struct mods *md) {
    uint32_t control = md->dpp_ctrl | (md->dpp_fi << 10) | (md->dpp_bound_ctrl << 11) | (mod << 12);
    uint32_t rm = md->dpp_rm_set ? md->dpp_row_mask : 0xF;
    uint32_t bm = md->dpp_bm_set ? md->dpp_bank_mask : 0xF;
    return src0 | (control << 8) | (bm << 24) | (rm << 28);
}

static int enc_dpp(const char *m, const struct operand *o, int n, const struct mods *md, uint32_t w[3]) {
    if (!md->dpp_set) return reject("DPP needs a quad_perm or row_* control");
    if (md->op_sel_set || md->op_sel_hi_set || md->neg_lo_set || md->neg_hi_set)
        return reject("DPP takes no op_sel, neg_lo or neg_hi");
    int r;
    char name[64];
    size_t ml = strlen(m);
    /* The _dpp suffix is optional: llvm-mc infers DPP from the control. */
    if (ml >= 5 && !strcmp(m + ml - 4, "_dpp")) ml -= 4;
    snprintf(name, sizeof(name), "%.*s", (int)ml, m);
    if (ml >= 8 && !strcmp(name + ml - 4, "_e64")) {
        r = enc_vop3(name, o, n, md, w);
        if (r == 0) {
            name[strlen(name) - 4] = 0;   /* v_fma_f32 has no _e64 table entry */
            r = enc_vop3(name, o, n, md, w);
        }
        if (r <= 0) return r;
        uint32_t src0 = w[1] & 0x1FFu;
        if (src0 < 256u) return reject("DPP sources must be VGPRs");
        w[1] = (w[1] & ~0x1FFu) | 0x0FAu;
        w[2] = dpp_word(src0 - 256u, 0, md);
        return 3;
    }
    snprintf(name, sizeof(name), "%.*s_e32", (int)ml, m);
    if (md->clamp || md->omod_set) return reject("only the _e64 DPP form takes clamp or an output modifier");
    uint32_t src0;
    uint32_t mod = 0;
    /* Each class returns 0 when it does not know the opcode, so the first
     * nonzero result decides: a negative one is that class's operand error. */
    int cls = 0;
    if ((r = enc_vop1(name, o, n, w)) != 0) cls = 1;
    else if ((r = enc_vop2(name, o, n, w)) != 0) cls = 2;
    else if ((r = enc_vopc(name, o, n, w)) != 0) cls = 3;
    if (r < 0) return r;
    if (!cls) return reject("no DPP form for this instruction");
    if (cls == 1) {
        if (o[0].neg || o[0].abs || o[1].neg || o[1].abs) return reject("this DPP form takes no source modifier");
    } else if (cls == 2) {
        if (o[0].neg || o[0].abs) return reject("a destination takes no source modifier");
        mod = (o[1].neg << 0) | (o[1].abs << 1) | (o[2].neg << 2) | (o[2].abs << 3);
    } else {
        for (int i = 0; i < n; ++i)
            if (o[i].neg || o[i].abs) return reject("a compare DPP form takes no source modifier");
    }
    src0 = w[0] & 0x1FFu;
    if (src0 < 256u) return reject("DPP sources must be VGPRs");
    w[0] = (w[0] & ~0x1FFu) | 0x0FAu;
    w[1] = dpp_word(src0 - 256u, mod, md);
    return 2;
}

/* A 16-bit SOPP/SOPK immediate: an unsigned 0..0xFFFF or a signed
 * -0x8000..-1 value, as llvm-mc accepts. */
static int imm16(const struct operand *o, uint32_t *out) {
    if (o->kind != OP_LITERAL) return reject("expected a constant");
    int32_t v = (int32_t)o->value;
    if (o->value > 0xFFFFu && (v < -0x8000 || v > -1))
        return reject_range("immediate does not fit in 16 bits");
    *out = o->value & 0xFFFFu;
    return 0;
}

/* s_sendmsg message ids GFX11 accepts by name (others by number). */
static int sendmsg_id(const char *text, uint32_t *out) {
    static const struct name_op msgs[] = {
        { "MSG_INTERRUPT", 1 }, { "MSG_HS_TESSFACTOR", 2 }, { "MSG_DEALLOC_VGPRS", 3 },
        { "MSG_STALL_WAVE_GEN", 5 }, { "MSG_HALT_WAVES", 6 }, { "MSG_GS_ALLOC_REQ", 9 },
        { "MSG_RTN_GET_DOORBELL", 128 }, { "MSG_RTN_GET_DDID", 129 },
        { "MSG_RTN_GET_TMA", 130 }, { "MSG_RTN_GET_REALTIME", 131 },
        { "MSG_RTN_SAVE_WAVE", 132 }, { "MSG_RTN_GET_TBA", 133 },
    };
    size_t len = strlen(text);
    if (strncmp(text, "sendmsg(", 8) || len < 10 || text[len - 1] != ')')
        return reject("expected sendmsg(NAME[, OP[, STREAM]])");
    /* sendmsg(id[, op[, stream]]): id [3:0] (or [7:0] for the MSG_RTN_*
     * ids), op [6:4], stream [9:8]; id is a name or a number, op and stream
     * are numbers. */
    char args[64];
    size_t alen = len - 9;
    if (alen >= sizeof(args)) return reject("unknown message");
    memcpy(args, text + 8, alen); args[alen] = 0;
    static const unsigned limits[3] = { 0xFF, 7, 3 }, shifts[3] = { 0, 4, 8 };
    uint32_t value = 0;
    unsigned i = 0;
    for (char *save = NULL, *t = strtok_r(args, ",", &save); t; t = strtok_r(NULL, ",", &save), ++i) {
        while (*t == ' ') ++t;
        size_t tl = strlen(t);
        while (tl && t[tl - 1] == ' ') t[--tl] = 0;
        if (i == 3) return reject("sendmsg takes at most three fields");
        char *end;
        unsigned long v = strtoul(t, &end, 0);
        if (end == t || *end) {
            int found;
            if (i) return reject("sendmsg op and stream must be numbers");
            v = table_op(msgs, sizeof(msgs) / sizeof(*msgs), t, &found);
            if (!found) return reject("unknown message");
        }
        if (v > limits[i]) return reject_range("sendmsg field out of range");
        value |= (uint32_t)v << shifts[i];
    }
    if (!i) return reject("expected sendmsg(NAME[, OP[, STREAM]])");
    *out = value;
    return 0;
}

/* Parse "name(N)" counter text from s_waitcnt; v must be <= max. */
static int waitcnt_field(const char *t, const char *name, uint32_t max, uint32_t *v) {
    size_t nl = strlen(name);
    if (strncmp(t, name, nl) || t[nl] != '(') return 0;
    char *end;
    errno = 0;
    unsigned long x = strtoul(t + nl + 1, &end, 0);
    if (errno || end == t + nl + 1 || *end != ')' || end[1]) return reject("malformed counter");
    if (x > max) return reject_range("counter value too large");
    *v = (uint32_t)x;
    return 1;
}

static int is_branch(const char *m) {
    return !strcmp(m, "s_branch") || !strncmp(m, "s_cbranch_", 10);
}

static int enc_sopp(const char *m, const struct operand *o, int n, uint32_t w[3]) {
    static const struct name_op defs[] = {
        { "s_nop", 0x00 }, { "s_setkill", 0x01 }, { "s_sethalt", 0x02 },
        { "s_sleep", 0x03 }, { "s_set_inst_prefetch_distance", 0x04 },
        { "s_clause", 0x05 }, { "s_wait_event", 0x0B },
        { "s_trap", 0x10 }, { "s_round_mode", 0x11 }, { "s_denorm_mode", 0x12 },
        { "s_singleuse_vdst", 0x13 }, { "s_setprio", 0x35 }, { "s_branch", 0x20 },
        { "s_cbranch_scc0", 0x21 }, { "s_cbranch_scc1", 0x22 },
        { "s_cbranch_vccz", 0x23 }, { "s_cbranch_vccnz", 0x24 },
        { "s_cbranch_execz", 0x25 }, { "s_cbranch_execnz", 0x26 },
        { "s_cbranch_cdbgsys", 0x27 }, { "s_cbranch_cdbguser", 0x28 },
        { "s_cbranch_cdbgsys_or_user", 0x29 }, { "s_cbranch_cdbgsys_and_user", 0x2A },
        { "s_incperflevel", 0x38 }, { "s_decperflevel", 0x39 }, { "s_ttracedata_imm", 0x3B },
    };
    static const struct name_op bare[] = {
        { "s_endpgm", 0x30 }, { "s_barrier", 0x3D }, { "s_code_end", 0x1F },
        { "s_icache_inv", 0x3C }, { "s_wait_idle", 0x0A }, { "s_endpgm_saved", 0x31 },
        { "s_wakeup", 0x34 }, { "s_ttracedata", 0x3A },
    };
    int found;
    uint32_t op = table_op(bare, sizeof(bare) / sizeof(*bare), m, &found);
    if (found) {
        if (n) return reject("takes no operands");
        w[0] = sopp(op, 0);
        return 1;
    }
    op = table_op(defs, sizeof(defs) / sizeof(*defs), m, &found);
    if (found) {
        if (n != 1) return reject("takes one operand");
        uint32_t imm = 0;
        /* A branch may name a label; the second assembly pass patches the
         * displacement, so encode zero for now. */
        if (!(o[0].kind == OP_LABEL && is_branch(m))) {
            int r = imm16(&o[0], &imm);
            if (r) return r;
        }
        w[0] = sopp(op, imm);
        return 1;
    }
    if (!strcmp(m, "s_sendmsg") || !strcmp(m, "s_sendmsghalt")) {
        if (n != 1) return reject("takes one operand");
        uint32_t imm;
        int r = o[0].kind == OP_LITERAL ? imm16(&o[0], &imm) : sendmsg_id(o[0].text, &imm);
        if (r) return r;
        w[0] = sopp(m[9] ? 0x37 : 0x36, imm);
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
        static const struct { const char *name; const struct name_op *t; size_t n; unsigned shift; } fields[] = {
            { "instid0", ids, sizeof(ids) / sizeof(*ids), 0 },
            { "instskip", skips, sizeof(skips) / sizeof(*skips), 4 },
            { "instid1", ids, sizeof(ids) / sizeof(*ids), 7 },
        };
        if (n < 1 || n > 3) return reject("expected instid0(..) [| instskip(..)] [| instid1(..)]");
        if (n == 1 && o[0].kind == OP_LITERAL) {
            uint32_t raw;
            int r = imm16(&o[0], &raw);
            if (r) return r;
            w[0] = sopp(0x07, raw);
            return 1;
        }
        uint32_t imm = 0, seen = 0;
        for (int i = 0; i < n; ++i) {
            const char *t = o[i].text;
            size_t len = strlen(t);
            int matched = 0;
            for (unsigned f = 0; f < 3 && !matched; ++f) {
                size_t fl = strlen(fields[f].name);
                if (strncmp(t, fields[f].name, fl) || t[fl] != '(' || t[len - 1] != ')') continue;
                if (seen & (1u << f)) return reject("delay field repeated");
                char arg[32];
                size_t al = len - fl - 2;
                if (al >= sizeof(arg)) return reject("unknown delay value");
                memcpy(arg, t + fl + 1, al); arg[al] = 0;
                int ok;
                uint32_t v = table_op(fields[f].t, fields[f].n, arg, &ok);
                if (!ok) return reject("unknown delay value");
                imm |= v << fields[f].shift;
                seen |= 1u << f;
                matched = 1;
            }
            if (!matched) return reject("unknown delay field");
        }
        w[0] = sopp(0x07, imm);
        return 1;
    }
    if (!strcmp(m, "s_waitcnt_depctr")) {
        /* A 16-bit constant, or depctr_NAME(N) fields separated by spaces or
         * '&'. Unnamed fields keep their all-ones "no wait" value. */
        static const struct { const char *name; unsigned shift, width; } fields[] = {
            { "depctr_sa_sdst", 0, 1 }, { "depctr_va_vcc", 1, 1 }, { "depctr_vm_vsrc", 2, 3 },
            { "depctr_hold_cnt", 7, 1 }, { "depctr_va_ssrc", 8, 1 }, { "depctr_va_sdst", 9, 3 },
            { "depctr_va_vdst", 12, 4 },
        };
        if (n == 1 && o[0].kind == OP_LITERAL) {
            uint32_t raw;
            int r = imm16(&o[0], &raw);
            if (r) return r;
            w[0] = sopp(0x08, raw);
            return 1;
        }
        uint32_t imm = 0xFF9Fu, seen = 0;
        for (int i = 0; i < n; ++i) {
            char list[192];
            snprintf(list, sizeof(list), "%s", o[i].text);
            for (char *save = NULL, *t = strtok_r(list, " &", &save); t; t = strtok_r(NULL, " &", &save)) {
                size_t len = strlen(t), f;
                for (f = 0; f < sizeof(fields) / sizeof(*fields); ++f) {
                    size_t fl = strlen(fields[f].name);
                    if (!strncmp(t, fields[f].name, fl) && t[fl] == '(' && t[len - 1] == ')') break;
                }
                if (f == sizeof(fields) / sizeof(*fields)) return reject("unknown depctr field");
                if (seen & (1u << f)) return reject("depctr field repeated");
                seen |= 1u << f;
                char *end;
                unsigned long v = strtoul(t + strlen(fields[f].name) + 1, &end, 0);
                if (*end != ')' || end[1] || v >= (1ul << fields[f].width))
                    return reject_range("depctr value out of range");
                uint32_t mask = ((1u << fields[f].width) - 1) << fields[f].shift;
                imm = (imm & ~mask) | ((uint32_t)v << fields[f].shift);
            }
        }
        w[0] = sopp(0x08, imm);
        return 1;
    }
    if (!strcmp(m, "s_waitcnt")) {
        if (n == 1 && o[0].kind == OP_LITERAL) {
            uint32_t imm;
            int r = imm16(&o[0], &imm);
            if (r) return r;
            w[0] = sopp(0x09, imm);
            return 1;
        }
        /* Counters left unnamed keep their maximum, which means "don't wait".
         * Each token is "vmcnt(N)", "expcnt(N)" or "lgkmcnt(N)", separated by
         * spaces, '&' or ','. */
        uint32_t vm = 0x3F, lgkm = 0x3F, exp = 7;
        if (n < 1) return reject("expected counters");
        for (int i = 0; i < n; ++i) {
            char buf[192];
            snprintf(buf, sizeof(buf), "%s", o[i].text);
            for (char *t = strtok(buf, " &"); t; t = strtok(NULL, " &")) {
                int r = waitcnt_field(t, "vmcnt", 63, &vm);
                if (!r) r = waitcnt_field(t, "lgkmcnt", 63, &lgkm);
                if (!r) r = waitcnt_field(t, "expcnt", 7, &exp);
                if (r < 0) return r;
                if (!r) return reject("unknown counter");
            }
        }
        w[0] = sopp(0x09, exp | (lgkm << 4) | (vm << 10));
        return 1;
    }
    return 0;
}

/* hwreg(ID[, OFFSET, SIZE]): id [5:0], offset [10:6], size-1 [15:11]. ID is a
 * HW_REG_* name or a number; omitting OFFSET and SIZE selects all 32 bits. */
static int hwreg_operand(const struct operand *o, uint32_t *out) {
    static const struct name_op regs[] = {
        { "HW_REG_MODE", 1 }, { "HW_REG_STATUS", 2 }, { "HW_REG_TRAPSTS", 3 },
        { "HW_REG_GPR_ALLOC", 5 }, { "HW_REG_LDS_ALLOC", 6 }, { "HW_REG_IB_STS", 7 },
        { "HW_REG_SH_MEM_BASES", 15 }, { "HW_REG_PERF_SNAPSHOT_PC_LO", 18 },
        { "HW_REG_PERF_SNAPSHOT_PC_HI", 19 }, { "HW_REG_FLAT_SCR_LO", 20 },
        { "HW_REG_FLAT_SCR_HI", 21 }, { "HW_REG_HW_ID1", 23 }, { "HW_REG_HW_ID2", 24 },
        { "HW_REG_PERF_SNAPSHOT_DATA", 27 }, { "HW_REG_SHADER_CYCLES", 29 },
    };
    if (o->kind == OP_LITERAL) return imm16(o, out);
    const char *t = o->text;
    size_t len = strlen(t);
    if (strncmp(t, "hwreg(", 6) || len < 8 || t[len - 1] != ')')
        return reject("expected hwreg(ID[, OFFSET, SIZE])");
    char args[64];
    if (len - 7 >= sizeof(args)) return reject("hwreg operand too long");
    memcpy(args, t + 6, len - 7);
    args[len - 7] = 0;
    unsigned long f[3] = { 0, 0, 32 };
    unsigned i = 0;
    for (char *save = NULL, *a = strtok_r(args, ",", &save); a; a = strtok_r(NULL, ",", &save), ++i) {
        while (*a == ' ') ++a;
        size_t al = strlen(a);
        while (al && a[al - 1] == ' ') a[--al] = 0;
        if (i == 3) return reject("hwreg takes at most three fields");
        char *end;
        f[i] = strtoul(a, &end, 0);
        if (end == a || *end) {
            int found;
            if (i) return reject("hwreg offset and size must be numbers");
            f[i] = table_op(regs, sizeof(regs) / sizeof(*regs), a, &found);
            if (!found) return reject("unknown hardware register");
        }
    }
    if (i != 1 && i != 3) return reject("hwreg needs an id, or an id, offset and size");
    if (f[0] > 63 || f[1] > 31 || f[2] < 1 || f[2] > 32 || f[1] + f[2] > 32)
        return reject_range("hwreg field out of range");
    *out = (uint32_t)(f[0] | f[1] << 6 | (f[2] - 1) << 11);
    return 0;
}

static int enc_sopk(const char *m, const struct operand *o, int n, uint32_t w[3]) {
    /* s_waitcnt_vmcnt/vscnt/expcnt/lgkmcnt take a null SGPR and a count. */
    static const struct name_op waitcnt_defs[] = {
        { "s_waitcnt_vscnt", 0x18 }, { "s_waitcnt_vmcnt", 0x19 },
        { "s_waitcnt_expcnt", 0x1A }, { "s_waitcnt_lgkmcnt", 0x1B },
    };
    /* SGPR plus a 16-bit constant. */
    static const struct name_op defs[] = {
        { "s_movk_i32", 0x00 }, { "s_cmovk_i32", 0x02 },
        { "s_addk_i32", 0x0F }, { "s_mulk_i32", 0x10 },
        { "s_cmpk_eq_i32", 0x03 }, { "s_cmpk_lg_i32", 0x04 },
        { "s_cmpk_gt_i32", 0x05 }, { "s_cmpk_ge_i32", 0x06 },
        { "s_cmpk_lt_i32", 0x07 }, { "s_cmpk_le_i32", 0x08 },
        { "s_cmpk_eq_u32", 0x09 }, { "s_cmpk_lg_u32", 0x0A },
        { "s_cmpk_gt_u32", 0x0B }, { "s_cmpk_ge_u32", 0x0C },
        { "s_cmpk_lt_u32", 0x0D }, { "s_cmpk_le_u32", 0x0E },
    };
    /* SGPR (a pair for s_call_b64) plus a branch target: a label the second
     * pass resolves, or a word displacement. */
    static const struct name_op branch_defs[] = {
        { "s_call_b64", 0x14 }, { "s_subvector_loop_begin", 0x16 },
        { "s_subvector_loop_end", 0x17 },
    };
    int found;
    uint32_t op, sdst, imm;
    if (!strcmp(m, "s_version")) {
        if (n != 1) return reject("takes one 16-bit constant");
        int r = imm16(&o[0], &imm);
        if (r) return r;
        w[0] = sopk(0x01, 0, imm);
        return 1;
    }
    if (!strcmp(m, "s_getreg_b32") || !strcmp(m, "s_setreg_b32")) {
        int get = m[2] == 'g';
        if (n != 2) return reject(get ? "expected sdst, hwreg(...)" : "expected hwreg(...), ssrc");
        if (sgpr_code(&o[get ? 0 : 1], &sdst)) return reject("the register operand must be an SGPR");
        int r = hwreg_operand(&o[get ? 1 : 0], &imm);
        if (r) return r;
        w[0] = sopk(get ? 0x11 : 0x12, sdst, imm);
        return 1;
    }
    if (!strcmp(m, "s_setreg_imm32_b32")) {
        if (n != 2 || o[1].kind != OP_LITERAL) return reject("expected hwreg(...), a 32-bit constant");
        int r = hwreg_operand(&o[0], &imm);
        if (r) return r;
        w[0] = sopk(0x13, 0, imm);
        w[1] = o[1].value;
        return 2;
    }
    op = table_op(branch_defs, sizeof(branch_defs) / sizeof(*branch_defs), m, &found);
    if (found) {
        if (n != 2) return reject("expected an SGPR and a branch target");
        int pair = op == 0x14;
        if (pair ? o[0].kind != OP_SPAIR || o[0].count != 2 : o[0].kind != OP_SGPR)
            return reject(pair ? "s_call_b64 writes an SGPR pair" : "first operand must be an SGPR");
        if (sgpr_code(&o[0], &sdst)) return reject("first operand must be an SGPR");
        imm = 0;
        if (o[1].kind != OP_LABEL) {
            int r = imm16(&o[1], &imm);
            if (r) return r;
        }
        w[0] = sopk(op, sdst, imm);
        return 1;
    }
    int is_wait;
    op = table_op(waitcnt_defs, sizeof(waitcnt_defs) / sizeof(*waitcnt_defs), m, &is_wait);
    if (!is_wait) op = table_op(defs, sizeof(defs) / sizeof(*defs), m, &found);
    if (!is_wait && !found) return 0;
    if (n != 2) return reject("expected an SGPR and a 16-bit constant");
    if (sgpr_code(&o[0], &sdst)) return reject("first operand must be an SGPR");
    if (is_wait && sdst != 124) return reject("the counter register must be null");
    int r = imm16(&o[1], &imm);
    if (r) return r;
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
    if (!def->has_args) return n == 0 ? 2 : reject("takes no operands");
    if (n != 3) return reject("expected sdata, sbase, offset");
    if (o[0].kind != OP_SGPR && o[0].kind != OP_SPAIR) return reject("sdata must be SGPRs");
    if (o[1].kind != OP_SPAIR || o[1].count != (!strncmp(m, "s_buffer_", 9) ? 4u : 2u))
        return reject("sbase must be an aligned SGPR pair (a quad for buffer loads)");
    uint32_t offset = 0, soffset = 124u;   /* 124 is "null": no SGPR offset */
    if (o[2].kind == OP_SGPR) soffset = o[2].value;
    else if (o[2].kind == OP_LITERAL) {
        int32_t v = (int32_t)o[2].value;
        if (v < -0x100000 || v > 0xFFFFF) return reject_range("SMEM offset out of range");
        offset = (uint32_t)v & 0x1FFFFFu;
    } else return reject("offset must be an SGPR or constant");
    w[0] |= (o[0].value << 6) | (o[1].value / 2);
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
    else if (nreg != (int)def->nroles) return reject("wrong number of operands");
    if (atomic && skip && md->glc) return reject("a non-returning atomic must not use glc");
    if (atomic && !skip && !md->glc) return reject("a returning atomic must use glc");

    uint32_t field[5] = { 0 }, sve = 0, saddr = 0x7Cu;   /* 0x7C: address is all in VADDR */
    for (unsigned i = skip; i < def->nroles; ++i) {
        const struct operand *op = &o[i - skip];
        unsigned role = def->roles[i];
        if (role == ROLE_VADDR && def->seg == 1 && is_off(op)) continue;   /* scratch via SADDR only */
        if (!vgpr_like(op)) return reject("expected a VGPR");
        field[role] = op->value;
        if (role == ROLE_VADDR && def->seg == 1) sve = 1;
    }
    if (has_saddr) {
        const struct operand *s = &o[nreg];
        if (s->kind == OP_SGPR || s->kind == OP_SPAIR) saddr = s->value;
        else if (!is_off(s)) return reject("saddr must be an SGPR pair or off");
    }
    uint32_t offset;
    if (def->seg == 0) {
        if (md->offset < 0 || md->offset > 0xFFF) return reject_range("flat offset out of range");
        offset = (uint32_t)md->offset;
    } else {
        if (md->offset < -4096 || md->offset > 4095) return reject_range("offset out of range");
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
    if (n != (int)def->nroles) return reject("wrong number of operands");
    uint32_t field[5] = { 0 };
    for (int i = 0; i < n; ++i) {
        if (!vgpr_like(&o[i])) return reject("expected a VGPR");
        field[def->roles[i]] = o[i].value;
    }
    uint32_t offset;
    if (def->two_offsets) {
        if (md->offset) return reject("two-address DS forms take offset0/offset1");
        offset = (md->offset1 << 8) | md->offset0;
    } else {
        if (md->offset0 || md->offset1) return reject("offset0/offset1 need a two-address DS form");
        if (md->offset < 0 || md->offset > 0xFFFF) return reject_range("DS offset out of range");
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
    if (md->offset < 0 || md->offset > 0xFFF) return reject_range("MUBUF offset out of range");
    /* word0: [31:26]=0x38, op[25:18], slc[12], dlc[13], glc[14], offset[11:0].
     * word1: SOFFSET[31:24], IDXEN[23], OFFEN[22], SRSRC[20:16], VDATA[15:8], VADDR[7:0]. */
    w[0] = (0x38u << 26) | ((uint32_t)def->op << 18) | (md->glc << 14) | (md->dlc << 13) |
           (md->slc << 12) | (uint32_t)md->offset;
    w[1] = 0;
    if (!def->has_args) return n == 0 ? 2 : reject("takes no operands");
    if (n != 4) return reject("expected vdata, vaddr, srsrc, soffset");
    if (!vgpr_like(&o[0])) return reject("vdata must be VGPRs");
    uint32_t vaddr = 0;
    if (is_off(&o[1])) {
        if (md->offen || md->idxen) return reject("offen/idxen need a VGPR address");
    } else if (vgpr_like(&o[1])) {
        if (!md->offen && !md->idxen) return reject("a VGPR address needs offen or idxen");
        vaddr = o[1].value;
    } else return reject("vaddr must be a VGPR or off");
    if (o[2].kind != OP_SPAIR || o[2].count != 4) return reject("srsrc must be an aligned SGPR quad");
    uint32_t soffset, lit = 0;
    int r = sop_src(&o[3], &soffset, &lit);
    if (r) return r < 0 ? r : reject("soffset must be an SGPR or inline constant");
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
            else if ((*p == ']' || *p == ')') && --depth < 0) return reject("unbalanced brackets");
            ++p;
        }
        if (depth) return reject("unbalanced brackets");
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
            else if (!strncmp(buf, "quad_perm:[", 11) || !strncmp(buf, "row_", 4) ||
                     !strncmp(buf, "bank_mask:", 10) || !strncmp(buf, "row_mask:", 9) ||
                     !strcmp(buf, "bound_ctrl:0") || !strcmp(buf, "bound_ctrl:1") ||
                     !strcmp(buf, "fi:0") || !strcmp(buf, "fi:1")) {
                if (parse_dpp_mod(buf, md)) return -EINVAL;
            }
            else if (!strcmp(buf, "clamp")) md->clamp = 1;
            else if (!strcmp(buf, "mul:2")) { md->omod = 1; md->omod_set = 1; }
            else if (!strcmp(buf, "mul:4")) { md->omod = 2; md->omod_set = 1; }
            else if (!strcmp(buf, "div:2")) { md->omod = 3; md->omod_set = 1; }
            else if (!strncmp(buf, "op_sel:[", 8) || !strncmp(buf, "op_sel_hi:[", 11) ||
                     !strncmp(buf, "neg_lo:[", 8) || !strncmp(buf, "neg_hi:[", 8)) {
                /* A list of 0/1 flags, one per source (op_sel also has one
                 * for the destination); bit i is element i. */
                char *v = strchr(buf, '[') + 1;
                uint32_t bits = 0;
                unsigned count = 0;
                for (;;) {
                    if ((*v != '0' && *v != '1') || count == 4) return reject("malformed modifier list");
                    bits |= (uint32_t)(*v - '0') << count++;
                    ++v;
                    if (*v == ',') { ++v; continue; }
                    if (*v == ']' && !v[1]) break;
                    return reject("malformed modifier list");
                }
                if (buf[1] == 'p' && buf[6] == ':') { md->op_sel = bits; md->op_sel_set = (int)count; }
                else if (buf[1] == 'p') { md->op_sel_hi = bits; md->op_sel_hi_set = (int)count; }
                else if (buf[4] == 'l') { md->neg_lo = bits; md->neg_lo_set = (int)count; }
                else { md->neg_hi = bits; md->neg_hi_set = (int)count; }
            }
            else if (!strncmp(buf, "offset:", 7) || !strncmp(buf, "offset0:", 8) ||
                     !strncmp(buf, "offset1:", 8)) {
                const char *val = strchr(buf, ':') + 1;
                errno = 0;
                long long v = strtoll(val, &endp, 0);
                if (errno || endp == val || *endp) return reject("malformed offset");
                if (buf[6] == ':') md->offset = v;
                else if (v < 0 || v > 0xFF) return reject_range("offset0/offset1 out of range");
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

/* DPP control modifiers: quad_perm:[a,b,c,d], the row_* / wave_* selects,
 * row_mask/bank_mask and the bound_ctrl / fi flags. Fills the struct mods
 * fields. Returns 0 on success. */
static int parse_dpp_mod(const char *buf, struct mods *md) {
    if (!strncmp(buf, "row_mask:", 9)) {
        char *end;
        errno = 0;
        unsigned long v = strtoul(buf + 9, &end, 0);
        if (errno || end == buf + 9 || *end || v > 0xF) return reject_range("row_mask must be 0..0xf");
        md->dpp_row_mask = (uint32_t)v;
        md->dpp_rm_set = 1;
        return 0;
    }
    if (!strncmp(buf, "bank_mask:", 10)) {
        char *end;
        errno = 0;
        unsigned long v = strtoul(buf + 10, &end, 0);
        if (errno || end == buf + 10 || *end || v > 0xF) return reject_range("bank_mask must be 0..0xf");
        md->dpp_bank_mask = (uint32_t)v;
        md->dpp_bm_set = 1;
        return 0;
    }
    if (!strcmp(buf, "bound_ctrl:1") || !strcmp(buf, "bound_ctrl:0")) {
        md->dpp_bound_ctrl = buf[11] - '0';
        return 0;
    }
    if (!strcmp(buf, "fi:1") || !strcmp(buf, "fi:0")) {
        md->dpp_fi = buf[3] - '0';
        return 0;
    }
    if (!strncmp(buf, "quad_perm:[", 11)) {
        if (md->dpp_set) return reject("only one DPP control per instruction");
        unsigned p[4];
        const char *v = buf + 11;
        for (int i = 0; i < 4; ++i) {
            if (*v < '0' || *v > '3') return reject("quad_perm needs four lanes in 0..3");
            p[i] = (unsigned)(*v - '0');
            ++v;
            if (i < 3) { if (*v != ',') return reject("malformed quad_perm"); ++v; }
        }
        if (v[0] != ']' || v[1]) return reject("malformed quad_perm");
        md->dpp_ctrl = p[0] | (p[1] << 2) | (p[2] << 4) | (p[3] << 6);
        md->dpp_set = 1;
        return 0;
    }
    if (!strcmp(buf, "row_mirror")) { md->dpp_ctrl = 0x140; goto selected; }
    if (!strcmp(buf, "row_half_mirror")) { md->dpp_ctrl = 0x141; goto selected; }
    {
        static const struct { const char *name; uint32_t base; } rows[] = {
            { "row_shl:", 0x100 }, { "row_shr:", 0x110 }, { "row_ror:", 0x120 },
            { "row_share:", 0x150 }, { "row_xmask:", 0x160 },
        };
        for (size_t i = 0; i < sizeof(rows) / sizeof(*rows); ++i) {
            size_t nl = strlen(rows[i].name);
            if (strncmp(buf, rows[i].name, nl)) continue;
            char *end;
            errno = 0;
            unsigned long n = strtoul(buf + nl, &end, 0);
            if (errno || end == buf + nl || *end) return reject("malformed row select");
            /* row_shl/shr/ror take 1..15; row_share and row_xmask take 0..15. */
            unsigned long lo = rows[i].base == 0x150 || rows[i].base == 0x160 ? 0 : 1;
            if (n < lo || n > 15) return reject_range("row select out of range");
            md->dpp_ctrl = rows[i].base + (uint32_t)n;
            goto selected;
        }
    }
    return reject("unknown DPP control");
selected:
    if (md->dpp_set) return reject("only one DPP control per instruction");
    md->dpp_set = 1;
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

extern int kiln_asm_encode_gfx9(const char *text, uint32_t words[3]);
extern const char *kiln_asm_gfx9_last_error(void);
extern int kiln_asm_encode_gfx12(const char *text, uint32_t words[3]);
extern const char *kiln_asm_gfx12_last_error(void);

static _Thread_local enum kiln_isa g_last_isa = KILN_ISA_GFX11;

const char *kiln_asm_last_error(void) {
    if (g_last_isa == KILN_ISA_GFX942) {
        const char *e = kiln_asm_gfx9_last_error();
        return e ? e : "invalid GFX942 instruction";
    }
    if (g_last_isa == KILN_ISA_GFX12) {
        const char *e = kiln_asm_gfx12_last_error();
        return e ? e : "invalid GFX12 instruction";
    }
    return last_reason ? last_reason : "invalid instruction";
}

/* GFX11 VOPD dual-issue encoder: "<opX> ops :: <opY> ops".
 * Encoding:
 *   w0 = (0x32 << 26) | (opX << 22) | (opY << 17) | (vsrcX1 << 9) | srcX0
 *   w1 = (vdstX << 24) | ((vdstY >> 1) << 17) | (vsrcY1 << 9) | srcY0
 *   w2 = optional 32-bit literal (shared when both use the same literal). */
static int vopd_opcode(const char *m, int *is_unary, int *has_lit_k) {
    static const struct { const char *name; int op; int unary; int lit_k; } tbl[] = {
        { "v_dual_fmac_f32",          0, 0, 0 },
        { "v_dual_fmaak_f32",         1, 0, 1 },
        { "v_dual_fmamk_f32",         2, 0, 2 },
        { "v_dual_mul_f32",           3, 0, 0 },
        { "v_dual_add_f32",           4, 0, 0 },
        { "v_dual_sub_f32",           5, 0, 0 },
        { "v_dual_subrev_f32",        6, 0, 0 },
        { "v_dual_mul_dx9_zero_f32",  7, 0, 0 },
        { "v_dual_mov_b32",           8, 1, 0 },
        { "v_dual_cndmask_b32",       9, 0, 0 },
        { "v_dual_max_f32",          10, 0, 0 },
        { "v_dual_min_f32",          11, 0, 0 },
        { "v_dual_dot2acc_f32_f16",  12, 0, 0 },
        { "v_dual_add_nc_u32",       13, 0, 0 },
        { "v_dual_lshlrev_b32",      14, 0, 0 },
        { "v_dual_and_b32",          15, 0, 0 },
        { "v_dual_dot2acc_f32_bf16", 16, 0, 0 },
    };
    for (size_t i = 0; i < sizeof(tbl) / sizeof(*tbl); ++i) {
        if (!strcmp(m, tbl[i].name)) {
            *is_unary  = tbl[i].unary;
            *has_lit_k = tbl[i].lit_k;
            return tbl[i].op;
        }
    }
    return -1;
}

static int parse_vopd_half(const char *half_txt, int is_y,
                           uint32_t *op_out, uint32_t *vdst_out,
                           uint32_t *src0_out, uint32_t *vsrc1_out,
                           int *has_vsrc1_out, int *need_lit_out, uint32_t *lit_out) {
    const char *p = half_txt;
    while (*p == ' ' || *p == '\t') ++p;
    char mnem[64];
    size_t mn = 0;
    while (*p && *p != ' ' && *p != '\t' && mn + 1 < sizeof(mnem)) mnem[mn++] = *p++;
    mnem[mn] = 0;
    int is_unary = 0, lit_k = 0;
    int op = vopd_opcode(mnem, &is_unary, &lit_k);
    if (op < 0 || (!is_y && op > 15)) return reject("unknown VOPD mnemonic");

    struct operand ops[MAX_OPERANDS];
    int nops = 0;
    const char *q = p;
    while (nops < MAX_OPERANDS) {
        char tok[192];
        const char *save = q;
        if (next_token(&q, tok, sizeof(tok))) { q = save; break; }
        int pr = parse_operand(tok, &ops[nops]);
        if (pr) return pr;
        ++nops;
    }

    int want = is_unary ? 2 : (lit_k ? 4 : (op == 9 ? 4 : 3));
    if (nops != want) return reject("wrong number of operands for VOPD");
    if (ops[0].kind != OP_VGPR || ops[0].value > 255) return reject("VOPD destination must be a VGPR");
    *vdst_out = ops[0].value;
    *op_out   = (uint32_t)op;

    if (ops[1].kind == OP_VPAIR || ops[1].kind == OP_SPAIR)
        return reject("VOPD src0 must be a single register or constant");
    uint32_t s0 = 0, s0_lit = 0;
    int s0_need = vop_src(&ops[1], &s0, &s0_lit);
    if (s0_need < 0) return s0_need;
    *src0_out     = s0;
    *need_lit_out = s0_need;
    *lit_out      = s0_lit;

    if (is_unary) {
        *vsrc1_out     = 0;
        *has_vsrc1_out = 0;
    } else if (lit_k) {
        const struct operand *kop = &ops[lit_k == 2 ? 2 : 3];
        const struct operand *vop = &ops[lit_k == 2 ? 3 : 2];
        if (kop->kind != OP_LITERAL) return reject("VOPD fmaak/fmamk K must be a constant");
        if (vop->kind != OP_VGPR || vop->value > 255) return reject("VOPD vsrc1 must be a VGPR");
        if (*need_lit_out && *lit_out != kop->value) return reject("VOPD allows only one unique literal");
        *need_lit_out  = 1;
        *lit_out       = kop->value;
        *vsrc1_out     = vop->value;
        *has_vsrc1_out = 1;
    } else {
        if (ops[2].kind != OP_VGPR || ops[2].value > 255) return reject("VOPD vsrc1 must be a VGPR");
        if (op == 9) {
            uint32_t mask = 0;
            if (sgpr_code(&ops[3], &mask) || mask != 106) return reject("v_dual_cndmask_b32 mask must be vcc_lo");
        }
        *vsrc1_out     = ops[2].value;
        *has_vsrc1_out = 1;
    }
    return 0;
}

static int enc_vopd(const char *line, uint32_t w[3]) {
    const char *sep = strstr(line, "::");
    if (!sep) return 0;
    char left[MAX_LINE], right[MAX_LINE];
    size_t llen = (size_t)(sep - line);
    if (llen >= sizeof(left) || strlen(sep + 2) >= sizeof(right)) return reject("VOPD line too long");
    memcpy(left, line, llen);
    left[llen] = 0;
    snprintf(right, sizeof(right), "%s", sep + 2);

    uint32_t opX, dstX, srcX0, vsrcX1, litX = 0;
    uint32_t opY, dstY, srcY0, vsrcY1, litY = 0;
    int has_v1X = 0, need_litX = 0, has_v1Y = 0, need_litY = 0;
    int r = parse_vopd_half(left, 0, &opX, &dstX, &srcX0, &vsrcX1, &has_v1X, &need_litX, &litX);
    if (r) return r;
    r = parse_vopd_half(right, 1, &opY, &dstY, &srcY0, &vsrcY1, &has_v1Y, &need_litY, &litY);
    if (r) return r;

    if ((dstX & 1u) == (dstY & 1u))
        return reject("VOPD destinations must have opposite parity");
    if (srcX0 >= 256u && srcY0 >= 256u && ((srcX0 - 256u) & 3u) == ((srcY0 - 256u) & 3u))
        return reject("VOPD src0 VGPRs must use different banks");
    if (has_v1X && has_v1Y && (vsrcX1 & 3u) == (vsrcY1 & 3u))
        return reject("VOPD vsrc1 VGPRs must use different banks");
    if (need_litX && need_litY && litX != litY)
        return reject("VOPD allows only one unique literal");
    int sgprX = (srcX0 < 128u), sgprY = (srcY0 < 128u);
    if (sgprX && sgprY && srcX0 != srcY0)
        return reject("VOPD allows at most one unique SGPR");

    w[0] = (0x32u << 26) | (opX << 22) | (opY << 17) | (vsrcX1 << 9) | srcX0;
    w[1] = (dstX << 24) | ((dstY >> 1) << 17) | (vsrcY1 << 9) | srcY0;
    if (need_litX || need_litY) {
        w[2] = need_litX ? litX : litY;
        return 3;
    }
    return 2;
}

static int encode_line(const char *text, uint32_t words[3]) {
    char line[MAX_LINE];
    last_reason = NULL;
    if (strlen(text) >= sizeof(line)) { last_reason = "line too long"; return -E2BIG; }
    snprintf(line, sizeof(line), "%s", text);
    char *p = line;
    while (*p == ' ' || *p == '\t') ++p;
    if (strstr(p, "::")) return enc_vopd(p, words);

    char mnem[64];
    size_t mn = 0;
    while (*p && *p != ' ' && *p != '\t' && mn + 1 < sizeof(mnem)) mnem[mn++] = *p++;
    mnem[mn] = 0;
    if (!mn) return reject("missing mnemonic");
    const char *canonical = canonical_mnemonic(mnem);
    if (canonical != mnem) snprintf(mnem, sizeof(mnem), "%s", canonical);

    struct mods md;
    int mr = extract_mods(p, &md);
    if (mr) return mr;

    struct operand ops[MAX_OPERANDS];
    int nops = 0;
    const char *q = p;
    while (nops < MAX_OPERANDS) {
        char tok[192];
        const char *save = q;
        if (next_token(&q, tok, sizeof(tok))) { q = save; break; }
        /* GFX11 true16 halves: vN.l and vN.h. Only v_mov_b16 is a true16
         * instruction on gfx1151; the high half sets bit 7 of the VGPR field,
         * so only v0..v127 have addressable halves. */
        size_t tl = strlen(tok);
        int half = -1;
        if (tl > 3 && tok[0] == 'v' && tok[tl - 2] == '.' && (tok[tl - 1] == 'l' || tok[tl - 1] == 'h')) {
            if (strcmp(mnem, "v_mov_b16_e32")) return reject("16-bit register halves need v_mov_b16_e32");
            half = tok[tl - 1] == 'h';
            tok[tl - 2] = 0;
        }
        int pr = parse_operand(tok, &ops[nops]);
        if (pr) return pr;
        if (half >= 0) {
            if (ops[nops].kind != OP_VGPR) return reject("only VGPRs have 16-bit halves");
            if (ops[nops].value > 127) return reject_range("16-bit halves name v0..v127");
            ops[nops].value |= (uint32_t)half << 7;
        } else if (!strcmp(mnem, "v_mov_b16_e32") && ops[nops].kind == OP_VGPR) {
            return reject("v_mov_b16_e32 names VGPR halves as vN.l or vN.h");
        }
        ++nops;
    }

    words[0] = words[1] = 0;
    int r;
    /* A DPP instruction names a quad_perm/row_* control; its mnemonic may
     * also carry the explicit _dpp suffix. */
    size_t mlen = strlen(mnem);
    int dpp_form = md.dpp_set || (mlen > 4 && !strcmp(mnem + mlen - 4, "_dpp"));
    if (dpp_form) {
        if ((r = enc_dpp(mnem, ops, nops, &md, words))) return r;
        return -EINVAL;
    }
    /* Only VOP3 and VOP3P carry source and output modifiers. */
    int valu_mods = md.clamp || md.omod_set || md.op_sel_set || md.op_sel_hi_set ||
                    md.neg_lo_set || md.neg_hi_set;
    for (int i = 0; i < nops; ++i) valu_mods |= ops[i].neg || ops[i].abs;
    if (valu_mods) {
        if ((r = enc_vop3(mnem, ops, nops, &md, words))) return r;
        if ((r = enc_vop3p(mnem, ops, nops, &md, words))) return r;
        last_reason = "modifiers need a VOP3 (_e64) or VOP3P instruction";
        return -EINVAL;
    }
    if ((r = enc_sop1(mnem, ops, nops, words))) return r;
    if ((r = enc_sop2(mnem, ops, nops, words))) return r;
    if ((r = enc_sopc(mnem, ops, nops, words))) return r;
    if ((r = enc_vop1(mnem, ops, nops, words))) return r;
    if ((r = enc_vop2(mnem, ops, nops, words))) return r;
    if ((r = enc_vopc(mnem, ops, nops, words))) return r;
    if ((r = enc_vop3(mnem, ops, nops, &md, words))) return r;
    if ((r = enc_vop3p(mnem, ops, nops, &md, words))) return r;
    if ((r = enc_smem(mnem, ops, nops, &md, words))) return r;
    if ((r = enc_flat(mnem, ops, nops, &md, words))) return r;
    if ((r = enc_ds(mnem, ops, nops, &md, words))) return r;
    if ((r = enc_mubuf(mnem, ops, nops, &md, words))) return r;
    if ((r = enc_sopk(mnem, ops, nops, words))) return r;
    if ((r = enc_sopp(mnem, ops, nops, words))) return r;
    last_reason = "unknown mnemonic";
    return -ENOSYS;
}

/* A VALU mnemonic written without an encoding suffix, as compilers and llvm-mc
 * accept it: "v_mov_b32" rather than "v_mov_b32_e32". */
static int bare_valu_mnemonic(const char *m, size_t n) {
    static const char *const suffixes[] = { "_e32", "_e64", "_dpp", "_sdwa" };
    if (n < 3 || strncmp(m, "v_", 2)) return 0;
    for (size_t i = 0; i < sizeof(suffixes) / sizeof(*suffixes); ++i) {
        size_t sl = strlen(suffixes[i]);
        if (n > sl && !strncmp(m + n - sl, suffixes[i], sl)) return 0;
    }
    return 1;
}

int kiln_asm_encode_isa(enum kiln_isa isa, const char *text, uint32_t words[3]) {
    g_last_isa = isa;
    if (isa == KILN_ISA_GFX942)
        return kiln_asm_encode_gfx9(text, words);
    if (isa == KILN_ISA_GFX12)
        return kiln_asm_encode_gfx12(text, words);
    return kiln_asm_encode(text, words);
}

/* Encode one instruction. A bare VALU mnemonic that is not itself a table
 * entry picks its encoding the way llvm-mc does: the 32-bit form when the
 * operands fit it, otherwise VOP3. */
int kiln_asm_encode(const char *text, uint32_t words[3]) {
    g_last_isa = KILN_ISA_GFX11;
    int r = encode_line(text, words);
    if (r > 0) return r;
    const char *m = text;
    while (*m == ' ' || *m == '\t') ++m;
    size_t mn = strcspn(m, " \t");
    if (!bare_valu_mnemonic(m, mn) || strlen(text) + 4 >= MAX_LINE) return r;

    const char *first_reason = last_reason;
    const char *reason = NULL;
    int err = r;
    static const char *const forms[] = { "_e32", "_e64" };
    for (size_t i = 0; i < sizeof(forms) / sizeof(*forms); ++i) {
        char line[MAX_LINE];
        snprintf(line, sizeof(line), "%.*s%s%s", (int)(m - text + mn), text, forms[i], m + mn);
        int s = encode_line(line, words);
        if (s > 0) return s;
        /* Keep the most specific complaint: an operand error from a real
         * encoding beats "unknown mnemonic". VOP3 is the more general form, so
         * its reason wins over the 32-bit one. */
        if (s != -ENOSYS) { err = s; reason = last_reason; }
    }
    last_reason = reason ? reason : first_reason;
    return reason ? err : r;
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
 * back out of the source line; returns 1 and fills name when found. A label
 * longer than name_size cannot be one this assembler defined, so it is
 * reported like a missing label instead of encoding offset 0. */
static int branch_label_operand(const char *line, char *name, size_t name_size) {
    const char *p = line;
    while (*p && *p != ' ' && *p != '\t') ++p;
    char tok[192];
    const char *q = p;
    if (next_token(&q, tok, sizeof(tok))) return 0;
    struct operand o;
    if (parse_operand(tok, &o)) return 0;
    if (o.kind != OP_LABEL) return 0;
    if (strlen(o.text) >= name_size) return -ENAMETOOLONG;
    memcpy(name, o.text, strlen(o.text) + 1);
    return 1;
}

static int is_branch_mnemonic(const char *line) {
    return !strncmp(line, "s_branch", 8) || !strncmp(line, "s_cbranch", 9);
}

/* SOPK branch targets: s_call_b64 and the two subvector loop instructions.
 * Like s_branch, a label is resolved in the second pass; a plain number is
 * accepted as a word displacement. */
static int is_sopk_branch_mnemonic(const char *line) {
    return !strncmp(line, "s_call_b64", 10) || !strncmp(line, "s_subvector_loop_begin", 22) ||
           !strncmp(line, "s_subvector_loop_end", 20);
}

/* Find the comma-separated operand that is a label, wherever it sits. */
static int label_operand(const char *line, char *name, size_t name_size) {
    const char *p = line;
    while (*p && *p != ' ' && *p != '\t') ++p;
    for (;;) {
        char tok[192];
        const char *q = p;
        if (next_token(&q, tok, sizeof(tok))) return 0;
        struct operand o;
        if (!parse_operand(tok, &o) && o.kind == OP_LABEL) {
            if (strlen(o.text) >= name_size) return -ENAMETOOLONG;
            memcpy(name, o.text, strlen(o.text) + 1);
            return 1;
        }
        const char *comma = strchr(tok, ',');
        if (comma) { p = q - (strlen(tok) - (size_t)(comma - tok)); continue; }
        p = q;
        if (!*p) return 0;
    }
}

static int diag_fail(struct kiln_asm_diag *diag, unsigned line, const char *text, int err,
                     const char *why) {
    if (diag) {
        diag->line = line;
        snprintf(diag->text, sizeof(diag->text), "%s", text);
        snprintf(diag->message, sizeof(diag->message), "%s", why);
    }
    return err;
}

/* Walk the source once. Label offsets are recorded into labels (sized pass)
 * or used to patch branch displacements (resolve pass). When out is NULL the
 * pass only counts words; otherwise it writes little-endian machine code. */
static int assemble_pass(enum kiln_isa isa, char *buf, struct asm_label *labels, int *nlabels,
                         unsigned char *out, size_t out_size, size_t *nwords,
                         int resolve, struct kiln_asm_diag *diag) {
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
                return diag_fail(diag, lineno, p, -EINVAL, "unsupported directive");
            }

            if (is_label) {
                *q = 0;
                if (!resolve) {
                    if (*nlabels >= MAX_LABELS) return diag_fail(diag, lineno, p, -E2BIG, "too many labels");
                    if (strlen(p) >= LABEL_NAME) return diag_fail(diag, lineno, p, -ENAMETOOLONG, "label name too long");
                    size_t existing;
                    if (!label_lookup(labels, *nlabels, p, &existing))
                        return diag_fail(diag, lineno, p, -EEXIST, "duplicate label");
                    snprintf(labels[*nlabels].name, LABEL_NAME, "%s", p);
                    labels[*nlabels].offset = *nwords * 4;
                    ++*nlabels;
                }
                p = q + 1;
                continue;
            }

            uint32_t w[3] = { 0, 0, 0 };
            int n = kiln_asm_encode_isa(isa, p, w);
            if (n < 0) return diag_fail(diag, lineno, p, n, kiln_asm_last_error());

            if (resolve && is_branch_mnemonic(p)) {
                char name[LABEL_NAME];
                int lr = branch_label_operand(p, name, sizeof(name));
                if (lr < 0) return diag_fail(diag, lineno, p, lr, "label name too long");
                if (lr > 0) {
                    size_t target;
                    int r = label_lookup(labels, *nlabels, name, &target);
                    if (r) return diag_fail(diag, lineno, p, r, "undefined label");
                    int64_t disp = ((int64_t)target - (int64_t)(*nwords * 4 + 4)) / 4;
                    if (disp < -32768 || disp > 32767) return diag_fail(diag, lineno, p, -ERANGE, "branch target out of range");
                    w[0] = (w[0] & 0xFFFF0000u) | ((uint32_t)disp & 0xFFFFu);
                }
            }
            /* SOPK branch targets are the low 16 bits, relative to the next
             * instruction. s_call_b64 names an SGPR pair first, so the label
             * is found by scanning operands rather than assuming a position. */
            if (resolve && is_sopk_branch_mnemonic(p)) {
                char name[LABEL_NAME];
                int lr = label_operand(p, name, sizeof(name));
                if (lr < 0) return diag_fail(diag, lineno, p, lr, "label name too long");
                if (lr > 0) {
                    size_t target;
                    int r = label_lookup(labels, *nlabels, name, &target);
                    if (r) return diag_fail(diag, lineno, p, r, "undefined label");
                    int64_t disp = ((int64_t)target - (int64_t)(*nwords * 4 + 4)) / 4;
                    if (disp < -32768 || disp > 32767) return diag_fail(diag, lineno, p, -ERANGE, "branch target out of range");
                    w[0] = (w[0] & 0xFFFF0000u) | ((uint32_t)disp & 0xFFFFu);
                }
            }

            if (out) {
                if ((*nwords + (size_t)n) * 4 > out_size) return diag_fail(diag, lineno, p, -ENOSPC, "output buffer too small");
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

int kiln_asm_assemble_diag_isa(enum kiln_isa isa, const char *text,
                                 unsigned char *out, size_t out_size,
                                 struct kiln_asm_diag *diag) {
    if (diag) { diag->line = 0; diag->text[0] = 0; diag->message[0] = 0; }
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
    int r = assemble_pass(isa, sizing, labels, &nlabels, NULL, 0, &words, 0, diag);
    if (r) goto done;
    if (words * 4 > out_size) { r = diag_fail(diag, 0, "", -ENOSPC, "output buffer too small"); goto done; }
    size_t written = 0;
    r = assemble_pass(isa, resolving, labels, &nlabels, out, out_size, &written, 1, diag);
    if (r) goto done;
    if (written != words) { r = diag_fail(diag, 0, "", -EIO, "passes disagree on code size"); goto done; }
    r = (int)(words * 4);
done:
    free(sizing);
    free(resolving);
    return r;
}

int kiln_asm_assemble_isa(enum kiln_isa isa, const char *text,
                            unsigned char *out, size_t out_size) {
    return kiln_asm_assemble_diag_isa(isa, text, out, out_size, NULL);
}

int kiln_asm_assemble_diag(const char *text, unsigned char *out, size_t out_size,
                             struct kiln_asm_diag *diag) {
    return kiln_asm_assemble_diag_isa(KILN_ISA_GFX11, text, out, out_size, diag);
}

int kiln_asm_assemble(const char *text, unsigned char *out, size_t out_size) {
    return kiln_asm_assemble_diag_isa(KILN_ISA_GFX11, text, out, out_size, NULL);
}
