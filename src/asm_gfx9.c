/* SPDX-License-Identifier: MIT */
/* Cleanroom GFX942 (CDNA3, AMD Instinct MI300X / MI325X) AMDGCN encoder.
 * Encodings were verified byte-for-byte against ROCm LLVM llvm-mc -mcpu=gfx942
 * via tests/asm_gfx9_corpus.h. Zero external tools required at build or runtime. */
#include <amdoss/asm.h>

#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { G9_MAX_OPS = 8, G9_MAX_LINE = 512 };

enum g9_op_kind {
    G9_NONE = 0, G9_VGPR, G9_VPAIR, G9_AGPR, G9_APAIR,
    G9_SGPR, G9_SPAIR, G9_LITERAL, G9_LABEL
};

struct g9_op {
    enum g9_op_kind kind;
    uint32_t value;
    uint32_t count;
    uint32_t neg, abs;
    char text[192];
};

struct g9_mods {
    uint32_t sc0, sc1, nt, glc, slc, dlc, gds, offen, idxen;
    long long offset;
    uint32_t offset0, offset1;
    uint32_t clamp, omod, op_sel, op_sel_hi, neg_lo, neg_hi;
    int omod_set, op_sel_set, op_sel_hi_set, neg_lo_set, neg_hi_set;
    uint32_t cbsz, abid, blgp;
    uint32_t dpp_ctrl, dpp_row_mask, dpp_bank_mask, dpp_bound_ctrl, dpp_fi;
    int dpp_set, dpp_rm_set, dpp_bm_set;
};

struct name_op { const char *name; uint32_t op; };
struct ds_def { const char *name; uint8_t op, nroles, roles[4], two_offsets; };
struct flat_def { const char *name; uint8_t op, seg, nroles, roles[3]; };
struct mem_def { const char *name; uint8_t op, has_args; };

#include "asm_gfx9_tables.h"
#include "asm_gfx9_mem_tables.h"
#include "asm_gfx9_mod_tables.h"

static _Thread_local const char *g9_err;

const char *amdoss_asm_gfx9_last_error(void) { return g9_err; }
static int g9_rej(const char *m) { g9_err = m; return -EINVAL; }
static int g9_range(const char *m) { g9_err = m; return -ERANGE; }

static void g9_skip(const char **p) { while (**p == ' ' || **p == '\t') ++(*p); }

static int g9_next_tok(const char **p, char *out, size_t cap) {
    g9_skip(p);
    if (!**p) return -EINVAL;
    size_t n = 0;
    int bars = (**p == '|' || ((*p)[0] == '-' && (*p)[1] == '|')) ? 2 : 0;
    int depth = 0;
    while (**p && ((**p != ',' && (**p != '|' || bars)) || depth)) {
        if (**p == '(' || **p == '[') ++depth;
        else if ((**p == ')' || **p == ']') && depth) --depth;
        if (**p == '|') --bars;
        if (n + 1 < cap) out[n++] = **p;
        ++(*p);
    }
    while (n && (out[n - 1] == ' ' || out[n - 1] == '\t')) --n;
    out[n] = 0;
    if (**p == ',' || **p == '|') ++(*p);
    return n ? 0 : -EINVAL;
}

static int g9_looks_num(const char *t) {
    if (*t == '-' || *t == '+') ++t;
    return (*t >= '0' && *t <= '9') || (*t == '.' && t[1] >= '0' && t[1] <= '9');
}

/* GFX9 special SGPR codes (note m0=124, flat_scratch=102:103, max SGPR=101!). */
static int g9_named_sgpr(const char *name, uint32_t *out) {
    static const struct { const char *n; uint32_t c; } tbl[] = {
        { "vcc_lo", 106 }, { "vcc_hi", 107 }, { "vcc", 106 },
        { "flat_scratch_lo", 102 }, { "flat_scratch_hi", 103 }, { "flat_scratch", 102 },
        { "xnack_mask_lo", 104 }, { "xnack_mask_hi", 105 }, { "xnack_mask", 104 },
        { "m0", 124 },
        { "exec_lo", 126 }, { "exec_hi", 127 }, { "exec", 126 },
        { "scc", 253 },
    };
    for (size_t i = 0; i < sizeof(tbl) / sizeof(*tbl); ++i)
        if (!strcmp(name, tbl[i].n)) { *out = tbl[i].c; return 0; }
    return -ENOENT;
}

static int g9_parse_range(const char *s, unsigned limit, struct g9_op *o) {
    char *end;
    unsigned long lo = strtoul(s, &end, 10);
    if (end == s || *end != ':') return g9_rej("malformed register range");
    const char *hs = end + 1;
    unsigned long hi = strtoul(hs, &end, 10);
    if (end == hs || end[0] != ']' || end[1]) return g9_rej("malformed register range");
    if (hi < lo || hi > limit) return g9_range("register range out of bounds");
    o->value = (uint32_t)lo;
    o->count = (uint32_t)(hi - lo + 1);
    return 0;
}

static int g9_parse_op(const char *tok, struct g9_op *o) {
    memset(o, 0, sizeof(*o));
    if (strlen(tok) >= sizeof(o->text)) return g9_rej("operand too long");
    char inner[192];
    uint32_t neg = 0, abs = 0;
    const char *t = tok;
    for (;;) {
        size_t len = strlen(t);
        if (t[0] == '-' && !g9_looks_num(t)) { neg = 1; ++t; continue; }
        if (!strncmp(t, "neg(", 4) && len > 5 && t[len - 1] == ')') {
            neg = 1; snprintf(inner, sizeof(inner), "%.*s", (int)(len - 5), t + 4); t = inner; continue;
        }
        if (!strncmp(t, "abs(", 4) && len > 5 && t[len - 1] == ')') {
            abs = 1; snprintf(inner, sizeof(inner), "%.*s", (int)(len - 5), t + 4); t = inner; continue;
        }
        if (t[0] == '|' && len > 2 && t[len - 1] == '|') {
            abs = 1; snprintf(inner, sizeof(inner), "%.*s", (int)(len - 2), t + 1); t = inner; continue;
        }
        break;
    }
    if (neg || abs) {
        char copy[192];
        snprintf(copy, sizeof(copy), "%s", t);
        int r = g9_parse_op(copy, o);
        if (r) return r;
        if (o->kind == G9_LABEL) return g9_rej("source modifiers need a register or constant");
        o->neg = neg; o->abs = abs;
        snprintf(o->text, sizeof(o->text), "%s", tok);
        return 0;
    }
    snprintf(o->text, sizeof(o->text), "%s", tok);
    o->count = 1;
    if (tok[0] == 'v' && tok[1] == '[') { o->kind = G9_VPAIR; return g9_parse_range(tok + 2, 255, o); }
    if (tok[0] == 'a' && tok[1] == '[') { o->kind = G9_APAIR; return g9_parse_range(tok + 2, 255, o); }
    if (tok[0] == 's' && tok[1] == '[') {
        o->kind = G9_SPAIR;
        int r = g9_parse_range(tok + 2, 101, o);
        if (r) return r;
        unsigned align = o->count >= 4 ? 4 : o->count >= 2 ? 2 : 1;
        if (o->value % align) return g9_rej("misaligned SGPR range");
        return 0;
    }
    if ((tok[0] == 'v' || tok[0] == 'a') && tok[1] >= '0' && tok[1] <= '9') {
        char *end = NULL;
        unsigned long n = strtoul(tok + 1, &end, 10);
        if (*end) return g9_rej("malformed vector register");
        if (n > 255) return g9_range("VGPR/AccVGPR index out of range");
        o->kind = (tok[0] == 'a') ? G9_AGPR : G9_VGPR;
        o->value = (uint32_t)n;
        return 0;
    }
    if (tok[0] == 's' && tok[1] >= '0' && tok[1] <= '9') {
        char *end = NULL;
        unsigned long n = strtoul(tok + 1, &end, 10);
        if (*end) return g9_rej("malformed SGPR");
        if (n > 101) return g9_range("GFX9 SGPR index out of range (0..101)");
        o->kind = G9_SGPR; o->value = (uint32_t)n; return 0;
    }
    uint32_t code = 0;
    if (!g9_named_sgpr(tok, &code)) { o->kind = G9_SGPR; o->value = code; return 0; }
    if (g9_looks_num(tok)) {
        o->kind = G9_LITERAL;
        char *end = NULL;
        errno = 0;
        long long v = strtoll(tok, &end, 0);
        if (end != tok && *end == 0) {
            if (errno || v < -2147483648LL || v > 0xFFFFFFFFLL)
                return g9_range("literal does not fit in 32 bits");
            o->value = (uint32_t)v;
            return 0;
        }
        float f = strtof(tok, &end);
        if (end != tok && *end == 0) { memcpy(&o->value, &f, 4); return 0; }
        return g9_rej("malformed number");
    }
    o->kind = G9_LABEL;
    return 0;
}

static int g9_is_vgpr(const struct g9_op *o) { return o->kind == G9_VGPR || o->kind == G9_VPAIR; }
static int g9_is_agpr(const struct g9_op *o) { return o->kind == G9_AGPR || o->kind == G9_APAIR; }
static int g9_is_sgpr(const struct g9_op *o) { return o->kind == G9_SGPR || o->kind == G9_SPAIR; }

static int g9_inline_const(uint32_t v, uint32_t *code) {
    static const uint32_t flts[] = {
        0x3f000000u, 0xbf000000u, 0x3f800000u, 0xbf800000u,
        0x40000000u, 0xc0000000u, 0x40800000u, 0xc0800000u, 0x3e22f983u
    };
    if (v <= 64u) { *code = 128u + v; return 1; }
    if (v >= 0xfffffff0u) { *code = 192u + (0u - v); return 1; }
    for (uint32_t i = 0; i < sizeof(flts) / sizeof(*flts); ++i)
        if (v == flts[i]) { *code = 240u + i; return 1; }
    return 0;
}

static int g9_sop_src(const struct g9_op *o, uint32_t *code, uint32_t *lit) {
    if (g9_is_sgpr(o)) { *code = o->value; return 0; }
    if (o->kind != G9_LITERAL) return g9_rej("expected SGPR or constant");
    if (g9_inline_const(o->value, code)) return 0;
    *code = 255u; *lit = o->value; return 1;
}

static int g9_vop_src(const struct g9_op *o, uint32_t *code, uint32_t *lit) {
    if (g9_is_vgpr(o) || g9_is_agpr(o)) { *code = 256u + o->value; return 0; }
    if (g9_is_sgpr(o)) { *code = o->value; return 0; }
    if (o->kind != G9_LITERAL) return g9_rej("expected register or constant");
    if (g9_inline_const(o->value, code)) return 0;
    *code = 255u; *lit = o->value; return 1;
}

static uint32_t g9_table_op(const struct name_op *t, size_t n, const char *name, int *found) {
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = strcmp(name, t[mid].name);
        if (c == 0) { *found = 1; return t[mid].op; }
        if (c < 0) hi = mid; else lo = mid + 1;
    }
    *found = 0;
    return 0;
}

static int g9_parse_bitlist(const char *s, uint32_t *out) {
    if (*s != '[') return g9_rej("expected '['");
    ++s;
    uint32_t mask = 0;
    unsigned idx = 0;
    for (;;) {
        while (*s == ' ') ++s;
        if (*s != '0' && *s != '1') return g9_rej("bit list takes 0 or 1");
        if (*s == '1') mask |= 1u << idx;
        ++idx; ++s;
        while (*s == ' ') ++s;
        if (*s == ']') { ++s; break; }
        if (*s != ',') return g9_rej("malformed bit list");
        ++s;
    }
    if (*s) return g9_rej("trailing text in bit list");
    *out = mask;
    return 0;
}

static int g9_parse_dpp(const char *buf, struct g9_mods *md) {
    char *end;
    if (!strncmp(buf, "row_mask:", 9)) {
        unsigned long v = strtoul(buf + 9, &end, 0);
        if (end == buf + 9 || *end || v > 0xF) return g9_range("row_mask 0..0xf");
        md->dpp_row_mask = (uint32_t)v; md->dpp_rm_set = 1; return 0;
    }
    if (!strncmp(buf, "bank_mask:", 10)) {
        unsigned long v = strtoul(buf + 10, &end, 0);
        if (end == buf + 10 || *end || v > 0xF) return g9_range("bank_mask 0..0xf");
        md->dpp_bank_mask = (uint32_t)v; md->dpp_bm_set = 1; return 0;
    }
    if (!strcmp(buf, "bound_ctrl:0") || !strcmp(buf, "bound_ctrl:1")) {
        md->dpp_bound_ctrl = (uint32_t)(buf[11] - '0'); return 0;
    }
    if (!strncmp(buf, "quad_perm:[", 11)) {
        unsigned p[4];
        const char *v = buf + 11;
        for (int i = 0; i < 4; ++i) {
            if (*v < '0' || *v > '3') return g9_rej("quad_perm 0..3");
            p[i] = (unsigned)(*v - '0'); ++v;
            if (i < 3) { if (*v != ',') return g9_rej("malformed quad_perm"); ++v; }
        }
        if (v[0] != ']' || v[1]) return g9_rej("malformed quad_perm");
        md->dpp_ctrl = p[0] | (p[1] << 2) | (p[2] << 4) | (p[3] << 6);
        md->dpp_set = 1; return 0;
    }
    if (!strcmp(buf, "row_mirror")) { md->dpp_ctrl = 0x140; md->dpp_set = 1; return 0; }
    if (!strcmp(buf, "row_half_mirror")) { md->dpp_ctrl = 0x141; md->dpp_set = 1; return 0; }
    if (!strcmp(buf, "row_bcast:15")) { md->dpp_ctrl = 0x142; md->dpp_set = 1; return 0; }
    if (!strcmp(buf, "row_bcast:31")) { md->dpp_ctrl = 0x143; md->dpp_set = 1; return 0; }
    if (!strcmp(buf, "wave_shl:1")) { md->dpp_ctrl = 0x130; md->dpp_set = 1; return 0; }
    if (!strcmp(buf, "wave_rol:1")) { md->dpp_ctrl = 0x134; md->dpp_set = 1; return 0; }
    if (!strcmp(buf, "wave_shr:1")) { md->dpp_ctrl = 0x138; md->dpp_set = 1; return 0; }
    if (!strcmp(buf, "wave_ror:1")) { md->dpp_ctrl = 0x13C; md->dpp_set = 1; return 0; }
    static const struct { const char *p; uint32_t base; } rows[] = {
        { "row_shl:", 0x100 }, { "row_shr:", 0x110 }, { "row_ror:", 0x120 },
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(*rows); ++i) {
        size_t nl = strlen(rows[i].p);
        if (!strncmp(buf, rows[i].p, nl)) {
            unsigned long n = strtoul(buf + nl, &end, 0);
            if (end == buf + nl || *end || n < 1 || n > 15) return g9_range("row shift 1..15");
            md->dpp_ctrl = rows[i].base + (uint32_t)n; md->dpp_set = 1; return 0;
        }
    }
    return g9_rej("unknown DPP control");
}

static int g9_extract_mods(char *ops, struct g9_mods *md) {
    memset(md, 0, sizeof(*md));
    md->dpp_row_mask = 0xFu;
    md->dpp_bank_mask = 0xFu;
    char *p = ops;
    int seen = 0;
    while (*p) {
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        char *start = p;
        int depth = 0;
        while (*p && ((*p != ' ' && *p != '\t') || depth)) {
            if (*p == '(' || *p == '[') ++depth;
            else if ((*p == ')' || *p == ']') && depth) --depth;
            ++p;
        }
        char saved = *p;
        *p = 0;
        int is_mod = 0;
        char *end = NULL;
        if (!strcmp(start, "glc") || !strcmp(start, "sc0")) { md->glc = md->sc0 = 1; is_mod = 1; }
        else if (!strcmp(start, "sc1")) { md->sc1 = 1; is_mod = 1; }
        else if (!strcmp(start, "nt") || !strcmp(start, "slc")) { md->nt = md->slc = 1; is_mod = 1; }
        else if (!strcmp(start, "dlc")) { md->dlc = 1; is_mod = 1; }
        else if (!strcmp(start, "gds")) { md->gds = 1; is_mod = 1; }
        else if (!strcmp(start, "offen")) { md->offen = 1; is_mod = 1; }
        else if (!strcmp(start, "idxen")) { md->idxen = 1; is_mod = 1; }
        else if (!strcmp(start, "clamp")) { md->clamp = 1; is_mod = 1; }
        else if (!strcmp(start, "mul:2")) { md->omod = 1; md->omod_set = 1; is_mod = 1; }
        else if (!strcmp(start, "mul:4")) { md->omod = 2; md->omod_set = 1; is_mod = 1; }
        else if (!strcmp(start, "div:2")) { md->omod = 3; md->omod_set = 1; is_mod = 1; }
        else if (!strncmp(start, "offset:", 7)) {
            md->offset = strtoll(start + 7, &end, 0);
            if (end == start + 7 || *end) return g9_rej("bad offset:");
            is_mod = 1;
        } else if (!strncmp(start, "offset0:", 8)) {
            md->offset0 = (uint32_t)strtoul(start + 8, &end, 0);
            if (end == start + 8 || *end || md->offset0 > 255) return g9_range("offset0 0..255");
            is_mod = 1;
        } else if (!strncmp(start, "offset1:", 8)) {
            md->offset1 = (uint32_t)strtoul(start + 8, &end, 0);
            if (end == start + 8 || *end || md->offset1 > 255) return g9_range("offset1 0..255");
            is_mod = 1;
        } else if (!strncmp(start, "op_sel:", 7)) {
            if (g9_parse_bitlist(start + 7, &md->op_sel)) return -EINVAL;
            md->op_sel_set = 1; is_mod = 1;
        } else if (!strncmp(start, "op_sel_hi:", 10)) {
            if (g9_parse_bitlist(start + 10, &md->op_sel_hi)) return -EINVAL;
            md->op_sel_hi_set = 1; is_mod = 1;
        } else if (!strncmp(start, "neg_lo:", 7)) {
            if (g9_parse_bitlist(start + 7, &md->neg_lo)) return -EINVAL;
            md->neg_lo_set = 1; is_mod = 1;
        } else if (!strncmp(start, "neg_hi:", 7)) {
            if (g9_parse_bitlist(start + 7, &md->neg_hi)) return -EINVAL;
            md->neg_hi_set = 1; is_mod = 1;
        } else if (!strncmp(start, "cbsz:", 5)) {
            unsigned long v = strtoul(start + 5, &end, 0);
            if (end == start + 5 || *end || v > 7ul) return g9_range("cbsz 0..7");
            md->cbsz = (uint32_t)v; is_mod = 1;
        } else if (!strncmp(start, "index_key:", 10)) {
            unsigned long v = strtoul(start + 10, &end, 0);
            if (end == start + 10 || *end || v > 1ul) return g9_range("index_key 0..1");
            md->cbsz = (uint32_t)v; is_mod = 1;
        } else if (!strncmp(start, "abid:", 5)) {
            unsigned long v = strtoul(start + 5, &end, 0);
            if (end == start + 5 || *end || v > 15ul) return g9_range("abid 0..15");
            md->abid = (uint32_t)v; is_mod = 1;
        } else if (!strncmp(start, "blgp:", 5)) {
            unsigned long v = strtoul(start + 5, &end, 0);
            if (end == start + 5 || *end || v > 7ul) return g9_range("blgp 0..7");
            md->blgp = (uint32_t)v; is_mod = 1;
        } else if (!strncmp(start, "quad_perm:", 10) || !strncmp(start, "row_", 4) ||
                   !strncmp(start, "wave_", 5) || !strncmp(start, "bank_mask:", 10) ||
                   !strncmp(start, "bound_ctrl:", 11)) {
            if (g9_parse_dpp(start, md)) return -EINVAL;
            is_mod = 1;
        }
        *p = saved;
        if (is_mod) {
            if (!seen) { seen = 1; memset(start, ' ', (size_t)(p - start)); }
            else memset(start, ' ', (size_t)(p - start));
        }
    }
    return 0;
}

/* ---- Family encoders ---- */

static int g9_enc_sop1(const char *m, const struct g9_op *o, int n, uint32_t w[3]) {
    int found;
    uint32_t op = g9_table_op(gfx9_sop1_defs, sizeof(gfx9_sop1_defs) / sizeof(*gfx9_sop1_defs), m, &found);
    if (!found) return 0;
    int src_only = !strcmp(m, "s_setpc_b64") || !strcmp(m, "s_rfe_b64");
    int dst_only = !strcmp(m, "s_getpc_b64");
    if (n != (src_only || dst_only ? 1 : 2)) return g9_rej("wrong operand count for SOP1");
    uint32_t sdst = 0, ss0 = 0, lit = 0;
    if (src_only) {
        int nl = g9_sop_src(&o[0], &ss0, &lit);
        if (nl < 0) return nl;
        w[0] = (2u << 30) | (0x7Du << 23) | (op << 8) | ss0;
        if (nl) { w[1] = lit; return 2; }
        return 1;
    }
    if (!g9_is_sgpr(&o[0])) return g9_rej("SOP1 destination must be SGPR");
    sdst = o[0].value;
    if (dst_only) {
        w[0] = (2u << 30) | (0x7Du << 23) | (sdst << 16) | (op << 8);
        return 1;
    }
    int nl = g9_sop_src(&o[1], &ss0, &lit);
    if (nl < 0) return nl;
    w[0] = (2u << 30) | (0x7Du << 23) | (sdst << 16) | (op << 8) | ss0;
    if (nl) { w[1] = lit; return 2; }
    return 1;
}

static int g9_enc_sop2(const char *m, const struct g9_op *o, int n, uint32_t w[3]) {
    int found;
    uint32_t op = g9_table_op(gfx9_sop2_defs, sizeof(gfx9_sop2_defs) / sizeof(*gfx9_sop2_defs), m, &found);
    if (!found) return 0;
    if (n != 3) return g9_rej("SOP2 needs 3 operands");
    if (!g9_is_sgpr(&o[0])) return g9_rej("SOP2 destination must be SGPR");
    uint32_t ss0 = 0, ss1 = 0, l0 = 0, l1 = 0;
    int nl0 = g9_sop_src(&o[1], &ss0, &l0);
    if (nl0 < 0) return nl0;
    int nl1 = g9_sop_src(&o[2], &ss1, &l1);
    if (nl1 < 0) return nl1;
    if (nl0 && nl1 && l0 != l1) return g9_rej("SOP2 cannot take two distinct literals");
    w[0] = (2u << 30) | (op << 23) | (o[0].value << 16) | (ss1 << 8) | ss0;
    if (nl0 || nl1) { w[1] = nl0 ? l0 : l1; return 2; }
    return 1;
}

static int g9_enc_sopc(const char *m, const struct g9_op *o, int n, uint32_t w[3]) {
    int found;
    uint32_t op = g9_table_op(gfx9_sopc_defs, sizeof(gfx9_sopc_defs) / sizeof(*gfx9_sopc_defs), m, &found);
    if (!found) return 0;
    if (n != 2) return g9_rej("SOPC needs 2 operands");
    uint32_t ss0 = 0, ss1 = 0, l0 = 0, l1 = 0;
    int nl0 = g9_sop_src(&o[0], &ss0, &l0);
    if (nl0 < 0) return nl0;
    int nl1 = g9_sop_src(&o[1], &ss1, &l1);
    if (nl1 < 0) return nl1;
    if (nl0 && nl1 && l0 != l1) return g9_rej("SOPC cannot take two distinct literals");
    w[0] = (2u << 30) | (0x7Eu << 23) | (op << 16) | (ss1 << 8) | ss0;
    if (nl0 || nl1) { w[1] = nl0 ? l0 : l1; return 2; }
    return 1;
}

static int g9_enc_sopk(const char *m, const struct g9_op *o, int n, uint32_t w[3]) {
    static const struct name_op sopk[] = {
        { "s_movk_i32", 0x00 }, { "s_cmovk_i32", 0x01 },
        { "s_cmpk_eq_i32", 0x02 }, { "s_cmpk_lg_i32", 0x03 },
        { "s_cmpk_gt_i32", 0x04 }, { "s_cmpk_ge_i32", 0x05 },
        { "s_cmpk_lt_i32", 0x06 }, { "s_cmpk_le_i32", 0x07 },
        { "s_cmpk_eq_u32", 0x08 }, { "s_cmpk_lg_u32", 0x09 },
        { "s_cmpk_gt_u32", 0x0A }, { "s_cmpk_ge_u32", 0x0B },
        { "s_cmpk_lt_u32", 0x0C }, { "s_cmpk_le_u32", 0x0D },
        { "s_addk_i32", 0x0E }, { "s_mulk_i32", 0x0F },
    };
    uint32_t op = 0; int found = 0;
    for (size_t i = 0; i < sizeof(sopk) / sizeof(*sopk); ++i)
        if (!strcmp(m, sopk[i].name)) { op = sopk[i].op; found = 1; break; }
    if (!found) return 0;
    if (n != 2 || !g9_is_sgpr(&o[0]) || o[1].kind != G9_LITERAL)
        return g9_rej("SOPK needs sgpr, imm16");
    int32_t sv = (int32_t)o[1].value;
    if (o[1].value > 0xFFFFu && (sv < -32768 || sv > 32767))
        return g9_range("SOPK immediate out of 16-bit range");
    w[0] = (0xBu << 28) | (op << 23) | (o[0].value << 16) | (o[1].value & 0xFFFFu);
    return 1;
}

static int g9_parse_waitcnt(const char *rest, uint32_t *out) {
    while (*rest == ' ' || *rest == '\t') ++rest;
    if (g9_looks_num(rest)) {
        char *end = NULL;
        unsigned long v = strtoul(rest, &end, 0);
        while (*end == ' ' || *end == '\t') ++end;
        if (!*end && v <= 0xFFFFu) { *out = (uint32_t)v; return 0; }
    }
    /* GFX9 s_waitcnt bitfield: vm[3:0] | exp[2:0]<<4 | lgkm[3:0]<<8 | vm[5:4]<<14. */
    uint32_t vm = 63u, exp = 7u, lgkm = 15u;
    const char *p = rest;
    int any = 0;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '&' || *p == ',') ++p;
        if (!*p) break;
        unsigned v = 0;
        char *end = NULL;
        if (!strncmp(p, "vmcnt(", 6)) {
            v = (unsigned)strtoul(p + 6, &end, 0);
            if (*end != ')' || v > 63u) return g9_range("vmcnt 0..63");
            vm = v; p = end + 1; any = 1;
        } else if (!strncmp(p, "expcnt(", 7)) {
            v = (unsigned)strtoul(p + 7, &end, 0);
            if (*end != ')' || v > 7u) return g9_range("expcnt 0..7");
            exp = v; p = end + 1; any = 1;
        } else if (!strncmp(p, "lgkmcnt(", 8)) {
            v = (unsigned)strtoul(p + 8, &end, 0);
            if (*end != ')' || v > 15u) return g9_range("lgkmcnt 0..15");
            lgkm = v; p = end + 1; any = 1;
        } else {
            return g9_rej("unknown s_waitcnt field");
        }
    }
    if (!any) return g9_rej("empty s_waitcnt");
    *out = (vm & 0xFu) | ((exp & 0x7u) << 4) | ((lgkm & 0xFu) << 8) | (((vm >> 4) & 0x3u) << 14);
    return 0;
}

static int g9_enc_sopp(const char *m, const char *raw_rest, const struct g9_op *o, int n, uint32_t w[3]) {
    if (!strcmp(m, "s_waitcnt")) {
        uint32_t imm = 0;
        int r = g9_parse_waitcnt(raw_rest, &imm);
        if (r) return r;
        w[0] = (2u << 30) | (0x7Fu << 23) | (0x0Cu << 16) | (imm & 0xFFFFu);
        return 1;
    }
    static const struct { const char *name; uint32_t op; int noarg; } sopp[] = {
        { "s_nop", 0x00, 0 }, { "s_endpgm", 0x01, 1 },
        { "s_branch", 0x02, 0 }, { "s_wakeup", 0x03, 1 },
        { "s_cbranch_scc0", 0x04, 0 }, { "s_cbranch_scc1", 0x05, 0 },
        { "s_cbranch_vccz", 0x06, 0 }, { "s_cbranch_vccnz", 0x07, 0 },
        { "s_cbranch_execz", 0x08, 0 }, { "s_cbranch_execnz", 0x09, 0 },
        { "s_barrier", 0x0A, 1 }, { "s_sethalt", 0x0D, 0 },
        { "s_sleep", 0x0E, 0 }, { "s_setprio", 0x0F, 0 },
        { "s_icache_inv", 0x13, 1 }, { "s_trap", 0x12, 0 },
        { "s_setkill", 0x0B, 0 },
    };
    for (size_t i = 0; i < sizeof(sopp) / sizeof(*sopp); ++i) {
        if (strcmp(m, sopp[i].name)) continue;
        uint32_t imm = 0;
        if (sopp[i].noarg) {
            if (n != 0) return g9_rej("SOPP takes no operands");
        } else {
            if (n != 1) return g9_rej("SOPP needs 1 immediate");
            if (o[0].kind == G9_LITERAL) {
                int32_t sv = (int32_t)o[0].value;
                if (o[0].value > 0xFFFFu && (sv < -32768 || sv > 32767))
                    return g9_range("SOPP immediate out of 16-bit range");
                imm = o[0].value & 0xFFFFu;
            }
            else if (o[0].kind == G9_LABEL) imm = 0; /* resolved in pass 2 */
            else return g9_rej("SOPP needs immediate or label");
        }
        w[0] = (2u << 30) | (0x7Fu << 23) | (sopp[i].op << 16) | imm;
        return 1;
    }
    return 0;
}

static int g9_enc_vop1(const char *m, const struct g9_op *o, int n, uint32_t w[3]) {
    int found;
    uint32_t op = g9_table_op(gfx9_vop1_defs, sizeof(gfx9_vop1_defs) / sizeof(*gfx9_vop1_defs), m, &found);
    if (!found) return 0;
    if (!strcmp(m, "v_nop_e32") || !strcmp(m, "v_nop")) {
        if (n != 0) return g9_rej("v_nop takes no operands");
        w[0] = (0x3Fu << 25) | (op << 9);
        return 1;
    }
    if (n != 2) return g9_rej("VOP1 needs 2 operands");
    uint32_t vdst = 0, src0 = 0, lit = 0;
    if (!strcmp(m, "v_readfirstlane_b32") || !strcmp(m, "v_readfirstlane_b32_e32")) {
        if (!g9_is_sgpr(&o[0]) || !g9_is_vgpr(&o[1])) return g9_rej("v_readfirstlane_b32 needs sgpr, vgpr");
        w[0] = (0x3Fu << 25) | (o[0].value << 17) | (op << 9) | (256u + o[1].value);
        return 1;
    }
    if (!strcmp(m, "v_accvgpr_mov_b32")) {
        if (!g9_is_agpr(&o[0]) || !g9_is_agpr(&o[1])) return g9_rej("v_accvgpr_mov_b32 needs a, a");
        w[0] = (0x3Fu << 25) | (o[0].value << 17) | (op << 9) | (256u + o[1].value);
        return 1;
    }
    if (!g9_is_vgpr(&o[0])) return g9_rej("VOP1 destination must be VGPR");
    vdst = o[0].value;
    int nl = g9_vop_src(&o[1], &src0, &lit);
    if (nl < 0) return nl;
    w[0] = (0x3Fu << 25) | (vdst << 17) | ((op & 0xFFu) << 9) | (src0 & 0x1FFu);
    if (nl) { w[1] = lit; return 2; }
    return 1;
}

static int g9_enc_vop2(const char *m, const struct g9_op *o, int n, uint32_t w[3]) {
    int found;
    uint32_t op = g9_table_op(gfx9_vop2_defs, sizeof(gfx9_vop2_defs) / sizeof(*gfx9_vop2_defs), m, &found);
    if (!found) return 0;
    int is_co = !strcmp(m, "v_add_co_u32_e32") || !strcmp(m, "v_sub_co_u32_e32") ||
                !strcmp(m, "v_subrev_co_u32_e32");
    int is_ci = !strcmp(m, "v_addc_co_u32_e32") || !strcmp(m, "v_subb_co_u32_e32") ||
                !strcmp(m, "v_subbrev_co_u32_e32");
    int is_cnd = !strcmp(m, "v_cndmask_b32_e32");
    const struct g9_op *s0 = NULL, *s1 = NULL;
    if (is_co) {
        if (n != 4 || !g9_is_sgpr(&o[1]) || o[1].value != 106u) return g9_rej("VOP2 carry-out needs vcc");
        s0 = &o[2]; s1 = &o[3];
    } else if (is_ci) {
        if (n != 5 || !g9_is_sgpr(&o[1]) || o[1].value != 106u ||
            !g9_is_sgpr(&o[4]) || o[4].value != 106u) return g9_rej("VOP2 carry-in needs vcc");
        s0 = &o[2]; s1 = &o[3];
    } else if (is_cnd) {
        if (n != 4 || !g9_is_sgpr(&o[3]) || o[3].value != 106u) return g9_rej("v_cndmask_b32_e32 needs vcc");
        s0 = &o[1]; s1 = &o[2];
    } else {
        if (n != 3) return g9_rej("VOP2 needs 3 operands");
        s0 = &o[1]; s1 = &o[2];
    }
    if (!g9_is_vgpr(&o[0]) || !g9_is_vgpr(s1)) return g9_rej("VOP2 vdst/vsrc1 must be VGPR");
    uint32_t src0 = 0, lit = 0;
    int nl = g9_vop_src(s0, &src0, &lit);
    if (nl < 0) return nl;
    w[0] = (op << 25) | (o[0].value << 17) | ((s1->value & 0xFFu) << 9) | (src0 & 0x1FFu);
    if (nl) { w[1] = lit; return 2; }
    return 1;
}

static int g9_enc_vopc(const char *m, const struct g9_op *o, int n, uint32_t w[3]) {
    int cmpx = !strncmp(m, "v_cmpx_", 7);
    char base[72];
    if (cmpx) snprintf(base, sizeof(base), "v_cmp_%s", m + 7);
    else snprintf(base, sizeof(base), "%s", m);
    int found;
    uint32_t op = g9_table_op(gfx9_vopc_defs, sizeof(gfx9_vopc_defs) / sizeof(*gfx9_vopc_defs), base, &found);
    if (!found) return 0;
    if (cmpx) {
        /* GFX9 v_cmpx_* writes EXEC implicitly (and optionally vcc when 3 ops given). */
        op |= 0x10u;
        const struct g9_op *s0 = NULL, *s1 = NULL;
        if (n == 2) {
            s0 = &o[0]; s1 = &o[1];
        } else if (n == 3 && g9_is_sgpr(&o[0]) && o[0].value == 106u) {
            s0 = &o[1]; s1 = &o[2];
        } else {
            return g9_rej("GFX9 v_cmpx_*_e32 needs [vcc,] src0, vsrc1");
        }
        if (!g9_is_vgpr(s1)) return g9_rej("GFX9 VOPC_e32 vsrc1 must be VGPR");
        uint32_t src0 = 0, lit = 0;
        int nl = g9_vop_src(s0, &src0, &lit);
        if (nl < 0) return nl;
        w[0] = (0x3Eu << 25) | ((op & 0xFFu) << 17) | ((s1->value & 0xFFu) << 9) | (src0 & 0x1FFu);
        if (nl) { w[1] = lit; return 2; }
        return 1;
    }
    if (n != 3 || !g9_is_sgpr(&o[0]) || o[0].value != 106u || !g9_is_vgpr(&o[2]))
        return g9_rej("GFX9 VOPC_e32 needs vcc, src0, vsrc1");
    uint32_t src0 = 0, lit = 0;
    int nl = g9_vop_src(&o[1], &src0, &lit);
    if (nl < 0) return nl;
    w[0] = (0x3Eu << 25) | ((op & 0xFFu) << 17) | ((o[2].value & 0xFFu) << 9) | (src0 & 0x1FFu);
    if (nl) { w[1] = lit; return 2; }
    return 1;
}

static int g9_enc_dpp(const char *m, const struct g9_op *o, int n,
                      const struct g9_mods *md, uint32_t w[3]) {
    char base[72];
    size_t ml = strlen(m);
    if (ml > 4 && !strcmp(m + ml - 4, "_dpp"))
        snprintf(base, sizeof(base), "%.*s_e32", (int)(ml - 4), m);
    else
        snprintf(base, sizeof(base), "%s_e32", m);
    int f1 = 0, f2 = 0;
    uint32_t op1 = g9_table_op(gfx9_vop1_defs, sizeof(gfx9_vop1_defs) / sizeof(*gfx9_vop1_defs), base, &f1);
    uint32_t op2 = g9_table_op(gfx9_vop2_defs, sizeof(gfx9_vop2_defs) / sizeof(*gfx9_vop2_defs), base, &f2);
    if (f1 && n == 2) {
        if (!g9_is_vgpr(&o[0]) || !g9_is_vgpr(&o[1])) return g9_rej("DPP needs VGPRs");
        w[0] = (0x3Fu << 25) | (o[0].value << 17) | (op1 << 9) | 0xFAu;
        w[1] = (o[1].value & 0xFFu) | ((md->dpp_ctrl & 0x1FFu) << 8) |
               ((md->dpp_bound_ctrl ? 1u : 0u) << 19) |
               ((md->dpp_row_mask & 0xFu) << 28) | ((md->dpp_bank_mask & 0xFu) << 24);
        return 2;
    }
    if (f2 && n == 3) {
        if (!g9_is_vgpr(&o[0]) || !g9_is_vgpr(&o[1]) || !g9_is_vgpr(&o[2]))
            return g9_rej("DPP VOP2 needs VGPRs");
        w[0] = (op2 << 25) | (o[0].value << 17) | ((o[2].value & 0xFFu) << 9) | 0xFAu;
        w[1] = (o[1].value & 0xFFu) | ((md->dpp_ctrl & 0x1FFu) << 8) |
               ((md->dpp_bound_ctrl ? 1u : 0u) << 19) |
               ((md->dpp_row_mask & 0xFu) << 28) | ((md->dpp_bank_mask & 0xFu) << 24);
        return 2;
    }
    return g9_rej("unsupported GFX9 DPP mnemonic");
}

static int g9_enc_vop3(const char *m, const struct g9_op *o, int n,
                       const struct g9_mods *md, uint32_t w[3]) {
    int cmpx = !strncmp(m, "v_cmpx_", 7);
    char base[72];
    if (cmpx) snprintf(base, sizeof(base), "v_cmp_%s", m + 7);
    else snprintf(base, sizeof(base), "%s", m);
    int found;
    uint32_t op = g9_table_op(gfx9_vop3_defs, sizeof(gfx9_vop3_defs) / sizeof(*gfx9_vop3_defs), base, &found);
    if (!found) return 0;
    if (cmpx) op |= 0x10u;

    /* Determine VOP3 layout:
     * - op < 0x100: VOPC_e64: sdst, src0, src1
     * - carry-out / 64-bit mad: vdst, sdst, src0, src1[, src2]
     * - v_readlane_b32: sdst, vsrc0, ssrc1
     * - general VOP3: vdst, src0[, src1[, src2]] */
    uint32_t vdst = 0, sdst = 0;
    int first_src = 1;
    int is_sdst_vop3b = !strcmp(m, "v_add_co_u32_e64") || !strcmp(m, "v_sub_co_u32_e64") ||
                        !strcmp(m, "v_subrev_co_u32_e64") ||
                        !strcmp(m, "v_addc_co_u32_e64") || !strcmp(m, "v_subb_co_u32_e64") ||
                        !strcmp(m, "v_subbrev_co_u32_e64") ||
                        !strcmp(m, "v_mad_u64_u32") || !strcmp(m, "v_mad_i64_i32") ||
                        !strcmp(m, "v_div_scale_f32") || !strcmp(m, "v_div_scale_f64");
    if (op < 0x100u) {
        if (cmpx && n == 2) {
            vdst = 126u; /* EXEC_LO implicit destination for 2-operand v_cmpx_*_e64 */
            first_src = 0;
        } else if (n == 3 && g9_is_sgpr(&o[0])) {
            vdst = o[0].value;
        } else {
            return g9_rej("VOP3 compare needs sdst, src0, src1");
        }
    } else if (!strcmp(m, "v_readlane_b32")) {
        if (n != 3 || !g9_is_sgpr(&o[0])) return g9_rej("v_readlane_b32 needs sdst, vsrc0, lane");
        vdst = o[0].value;
    } else if (is_sdst_vop3b) {
        if (n < 4 || n > 5 || !g9_is_vgpr(&o[0]) || !g9_is_sgpr(&o[1]))
            return g9_rej("VOP3B needs vdst, sdst, srcs...");
        vdst = o[0].value; sdst = o[1].value; first_src = 2;
    } else {
        if (n < 2 || n > 4 || !g9_is_vgpr(&o[0])) return g9_rej("VOP3 needs vdst and 1..3 sources");
        vdst = o[0].value;
    }

    uint32_t srcs[3] = { 0, 0, 0 };
    uint32_t abs_bits = 0, neg_bits = 0;
    int nsrc = n - first_src;
    if (nsrc < 1 || nsrc > 3) return g9_rej("bad VOP3 source count");
    for (int i = 0; i < nsrc; ++i) {
        uint32_t lit = 0;
        int nl = g9_vop_src(&o[first_src + i], &srcs[i], &lit);
        if (nl < 0) return nl;
        if (nl > 0) return g9_rej("GFX9 VOP3 does not support 32-bit literal constants");
        if (o[first_src + i].abs) abs_bits |= 1u << i;
        if (o[first_src + i].neg) neg_bits |= 1u << i;
    }

    /* GFX9 VOP3 prefix is 0x34 << 26 (0xD0000000). */
    uint32_t w0 = (0x34u << 26) | ((op & 0x3FFu) << 16) | (vdst & 0xFFu);
    if (is_sdst_vop3b) {
        w0 |= (sdst & 0x7Fu) << 8;
        if (md->clamp) w0 |= 1u << 15;
    } else {
        w0 |= (abs_bits & 0x7u) << 8;
        if (md->op_sel_set) w0 |= (md->op_sel & 0xFu) << 11;
        if (md->clamp) w0 |= 1u << 15;
    }
    uint32_t w1 = (srcs[0] & 0x1FFu) | ((srcs[1] & 0x1FFu) << 9) | ((srcs[2] & 0x1FFu) << 18) |
                  ((md->omod & 0x3u) << 27) | ((neg_bits & 0x7u) << 29);
    w[0] = w0; w[1] = w1;
    return 2;
}

static int g9_enc_vop3p(const char *m, const struct g9_op *o, int n,
                        const struct g9_mods *md, uint32_t w[3]) {
    int found;
    uint32_t op = g9_table_op(gfx9_vop3p_defs, sizeof(gfx9_vop3p_defs) / sizeof(*gfx9_vop3p_defs), m, &found);
    if (!found) return 0;

    /* AccVGPR read/write */
    if (!strcmp(m, "v_accvgpr_read_b32")) {
        if (n != 2 || !g9_is_vgpr(&o[0]) || !g9_is_agpr(&o[1]))
            return g9_rej("v_accvgpr_read_b32 needs vdst, asrc");
        w[0] = 0xD3800000u | (op << 16) | 0x4000u | (o[0].value & 0xFFu);
        w[1] = 0x18000000u | (256u + o[1].value);
        return 2;
    }
    if (!strcmp(m, "v_accvgpr_write_b32")) {
        if (n != 2 || !g9_is_agpr(&o[0])) return g9_rej("v_accvgpr_write_b32 needs adst, src");
        uint32_t s0 = 0, lit = 0;
        int nl = g9_vop_src(&o[1], &s0, &lit);
        if (nl < 0) return nl;
        if (nl > 0) return g9_rej("v_accvgpr_write_b32 needs VGPR/SGPR/inline const");
        w[0] = 0xD3800000u | (op << 16) | 0x4000u | (o[0].value & 0xFFu);
        w[1] = 0x18000000u | (s0 & 0x1FFu);
        return 2;
    }

    /* VOP3P-MAI (MFMA & 2:4 sparse SMFMAC): v_{m,sm}fma* dst, src0, src1, src2 */
    if (!strncmp(m, "v_mfma_", 7) || !strncmp(m, "v_smfmac_", 9)) {
        if (n != 4) return g9_rej("MFMA/SMFMAC needs 4 operands: dst, a, b, c/idx");
        if (!g9_is_vgpr(&o[0]) && !g9_is_agpr(&o[0])) return g9_rej("MFMA/SMFMAC dst must be v or a");
        uint32_t acc_cd = g9_is_agpr(&o[0]) ? 1u : 0u;
        uint32_t acc_a = g9_is_agpr(&o[1]) ? 1u : 0u;
        uint32_t acc_b = g9_is_agpr(&o[2]) ? 1u : 0u;
        uint32_t s0 = 0, s1 = 0, s2 = 0, lit = 0;
        if (g9_vop_src(&o[1], &s0, &lit) != 0 ||
            g9_vop_src(&o[2], &s1, &lit) != 0 ||
            g9_vop_src(&o[3], &s2, &lit) != 0)
            return g9_rej("MFMA/SMFMAC sources cannot be 32-bit literals");
        w[0] = 0xD3800000u | ((op & 0x7Fu) << 16) | (acc_cd << 15) |
               ((md->abid & 0xFu) << 11) | ((md->cbsz & 0x7u) << 8) | (o[0].value & 0xFFu);
        w[1] = (s0 & 0x1FFu) | ((s1 & 0x1FFu) << 9) | ((s2 & 0x1FFu) << 18) |
               (acc_a << 27) | (acc_b << 28) | ((md->blgp & 0x7u) << 29);
        return 2;
    }

    /* Standard VOP3P (v_dot2_f32_f16, v_dot4_i32_i8, v_pk_*) */
    if (n < 3 || n > 4 || !g9_is_vgpr(&o[0])) return g9_rej("VOP3P needs vdst and 2..3 sources");
    uint32_t s[3] = { 0, 0, 0 };
    for (int i = 0; i < n - 1; ++i) {
        uint32_t lit = 0;
        int nl = g9_vop_src(&o[1 + i], &s[i], &lit);
        if (nl < 0) return nl;
        if (nl > 0) return g9_rej("GFX9 VOP3P does not support 32-bit literals");
    }
    uint32_t op_sel = md->op_sel_set ? md->op_sel : 0u;
    uint32_t op_sel_hi = md->op_sel_hi_set ? md->op_sel_hi : 7u;
    uint32_t neg_lo = md->neg_lo_set ? md->neg_lo : 0u;
    uint32_t neg_hi = md->neg_hi_set ? md->neg_hi : 0u;
    w[0] = 0xD3800000u | ((op & 0x7Fu) << 16) | ((md->clamp ? 1u : 0u) << 15) |
           (((op_sel_hi >> 2) & 1u) << 14) | ((op_sel & 0x7u) << 11) |
           ((neg_hi & 0x7u) << 8) | (o[0].value & 0xFFu);
    w[1] = (s[0] & 0x1FFu) | ((s[1] & 0x1FFu) << 9) | ((s[2] & 0x1FFu) << 18) |
           ((op_sel_hi & 0x3u) << 27) | ((neg_lo & 0x7u) << 29);
    return 2;
}

static int g9_enc_smem(const char *m, const struct g9_op *o, int n,
                       const struct g9_mods *md, uint32_t w[3]) {
    int found = 0; uint32_t op = 0; int has_args = 0;
    for (size_t i = 0; i < sizeof(gfx9_smem_defs) / sizeof(*gfx9_smem_defs); ++i) {
        if (!strcmp(m, gfx9_smem_defs[i].name)) {
            op = gfx9_smem_defs[i].op; has_args = gfx9_smem_defs[i].has_args; found = 1; break;
        }
    }
    if (!found) return 0;
    if (!has_args) {
        if (n != 0) return g9_rej("SMEM instruction takes no operands");
        w[0] = (0x30u << 26) | (op << 18); w[1] = 0; return 2;
    }
    if (n != 3 || !g9_is_sgpr(&o[0]) || !g9_is_sgpr(&o[1]))
        return g9_rej("SMEM needs sdst, sbase, offset");
    uint32_t imm = 0, off = 0;
    if (o[2].kind == G9_LITERAL) {
        if (o[2].value > 0xFFFFFu) return g9_range("SMEM immediate offset exceeds 20-bit range");
        imm = 1u; off = o[2].value;
    } else if (g9_is_sgpr(&o[2])) {
        imm = 0u; off = o[2].value & 0x7Fu;
    } else {
        return g9_rej("SMEM offset must be SGPR or immediate");
    }
    w[0] = (0x30u << 26) | ((op & 0xFFu) << 18) | (imm << 17) |
           ((md->glc ? 1u : 0u) << 16) | ((o[0].value & 0x7Fu) << 6) | ((o[1].value >> 1) & 0x3Fu);
    w[1] = off;
    return 2;
}

static int g9_enc_flat(const char *m, const struct g9_op *o, int n,
                       const struct g9_mods *md, uint32_t w[3]) {
    const struct flat_def *def = NULL;
    for (size_t i = 0; i < sizeof(gfx9_flat_defs) / sizeof(*gfx9_flat_defs); ++i)
        if (!strcmp(m, gfx9_flat_defs[i].name)) { def = &gfx9_flat_defs[i]; break; }
    if (!def) return 0;

    int skip_vdst = 0;
    int need = def->nroles + (def->seg != 0 ? 1 : 0);
    if (n == need - 1 && def->nroles == 3 && def->roles[0] == 1 && !md->sc0) {
        skip_vdst = 1;
        need = n;
    }
    if (n != need) return g9_rej("wrong operand count for FLAT/GLOBAL/SCRATCH");
    uint32_t vdst = 0, vaddr = 0, data = 0, saddr = (def->seg != 0) ? 0x7Fu : 0u;
    uint32_t sve = 0, acc = 0;
    int nroles = def->nroles - skip_vdst;
    for (int i = 0; i < nroles; ++i) {
        uint8_t role = def->roles[i + skip_vdst];
        const struct g9_op *opnd = &o[i];
        if (role == 2 && def->seg == 1 && opnd->kind == G9_LABEL && !strcmp(opnd->text, "off")) {
            sve = 0; vaddr = 0; continue;
        }
        if (role == 1 || role == 3) {
            if (!g9_is_vgpr(opnd) && !g9_is_agpr(opnd)) return g9_rej("expected VGPR/AccVGPR");
            if (g9_is_agpr(opnd)) acc = 1u;
            if (role == 1) vdst = opnd->value; else data = opnd->value;
        } else if (role == 2) {
            if (!g9_is_vgpr(opnd)) return g9_rej("vaddr must be VGPR");
            vaddr = opnd->value;
            if (def->seg == 1) sve = 1u;
        }
    }
    if (def->seg != 0) {
        if (nroles >= n) return g9_rej("missing saddr operand for GLOBAL/SCRATCH");
        const struct g9_op *sa = &o[nroles];
        if (sa->kind == G9_LABEL && !strcmp(sa->text, "off")) saddr = 0x7Fu;
        else if (g9_is_sgpr(sa)) saddr = sa->value & 0x7Fu;
        else return g9_rej("saddr must be SGPR or off");
    }
    if (def->seg == 0) {
        if (md->offset < 0 || md->offset > 4095) return g9_range("FLAT offset out of range");
    } else {
        if (md->offset < -4096 || md->offset > 4095) return g9_range("GLOBAL/SCRATCH offset out of range");
    }
    uint32_t off13 = (uint32_t)md->offset & (def->seg == 0 ? 0xFFFu : 0x1FFFu);
    /* GFX942 FLAT/GLOBAL/SCRATCH: w0 = 0x37<<26 | sc1[25] | op[24:18] | nt[17] | sc0[16] | seg[15:14] | sve[13] | off[12:0] */
    w[0] = (0x37u << 26) | ((md->sc1 ? 1u : 0u) << 25) | ((uint32_t)def->op << 18) |
           ((md->nt ? 1u : 0u) << 17) | ((md->sc0 ? 1u : 0u) << 16) |
           ((uint32_t)def->seg << 14) | (sve << 13) | off13;
    w[1] = (vaddr & 0xFFu) | ((data & 0xFFu) << 8) | ((saddr & 0x7Fu) << 16) |
           (acc << 23) | ((vdst & 0xFFu) << 24);
    return 2;
}

static int g9_enc_ds(const char *m, const struct g9_op *o, int n,
                     const struct g9_mods *md, uint32_t w[3]) {
    const struct ds_def *def = NULL;
    for (size_t i = 0; i < sizeof(gfx9_ds_defs) / sizeof(*gfx9_ds_defs); ++i)
        if (!strcmp(m, gfx9_ds_defs[i].name)) { def = &gfx9_ds_defs[i]; break; }
    if (!def) return 0;
    if (n != def->nroles) return g9_rej("wrong operand count for DS");
    uint32_t vdst = 0, addr = 0, d0 = 0, d1 = 0;
    for (int i = 0; i < def->nroles; ++i) {
        if (!g9_is_vgpr(&o[i])) return g9_rej("DS operands must be VGPR");
        switch (def->roles[i]) {
        case 1: vdst = o[i].value; break;
        case 2: addr = o[i].value; break;
        case 3: d0 = o[i].value; break;
        case 4: d1 = o[i].value; break;
        default: break;
        }
    }
    if (!def->two_offsets && (md->offset < 0 || md->offset > 0xFFFF))
        return g9_range("DS offset out of 16-bit unsigned range");
    uint32_t off16 = def->two_offsets
                         ? ((md->offset0 & 0xFFu) | ((md->offset1 & 0xFFu) << 8))
                         : ((uint32_t)md->offset & 0xFFFFu);
    /* GFX9 DS: prefix 0x36<<26, op in [24:17], gds in [16], offset1[15:8], offset0[7:0]. */
    w[0] = (0x36u << 26) | ((uint32_t)def->op << 17) | ((md->gds ? 1u : 0u) << 16) | off16;
    w[1] = (addr & 0xFFu) | ((d0 & 0xFFu) << 8) | ((d1 & 0xFFu) << 16) | ((vdst & 0xFFu) << 24);
    return 2;
}

static int g9_encode_line(const char *text, uint32_t words[3]) {
    char line[G9_MAX_LINE];
    g9_err = NULL;
    if (strlen(text) >= sizeof(line)) { g9_err = "line too long"; return -E2BIG; }
    snprintf(line, sizeof(line), "%s", text);
    char *p = line;
    while (*p == ' ' || *p == '\t') ++p;

    char mnem[64];
    size_t mn = 0;
    while (*p && *p != ' ' && *p != '\t' && mn + 1 < sizeof(mnem)) mnem[mn++] = *p++;
    mnem[mn] = 0;
    if (!mn) return g9_rej("missing mnemonic");

    /* Keep raw operand string for s_waitcnt before modifier extraction. */
    char raw_rest[G9_MAX_LINE];
    snprintf(raw_rest, sizeof(raw_rest), "%s", p);

    struct g9_mods md;
    int mr = g9_extract_mods(p, &md);
    if (mr) return mr;

    struct g9_op ops[G9_MAX_OPS];
    int nops = 0;
    const char *q = p;
    while (nops < G9_MAX_OPS) {
        char tok[192];
        const char *save = q;
        if (g9_next_tok(&q, tok, sizeof(tok))) { q = save; break; }
        int pr = g9_parse_op(tok, &ops[nops]);
        if (pr) return pr;
        ++nops;
    }

    words[0] = words[1] = words[2] = 0;
    int r;
    size_t mlen = strlen(mnem);
    if (md.dpp_set || (mlen > 4 && !strcmp(mnem + mlen - 4, "_dpp")))
        return g9_enc_dpp(mnem, ops, nops, &md, words);

    int valu_mods = md.clamp || md.omod_set || md.op_sel_set || md.op_sel_hi_set ||
                    md.neg_lo_set || md.neg_hi_set;
    for (int i = 0; i < nops; ++i) valu_mods |= ops[i].neg || ops[i].abs;
    if (valu_mods) {
        if ((r = g9_enc_vop3(mnem, ops, nops, &md, words))) return r;
        if ((r = g9_enc_vop3p(mnem, ops, nops, &md, words))) return r;
        return g9_rej("modifiers need a VOP3 (_e64) or VOP3P instruction");
    }

    if ((r = g9_enc_sopp(mnem, raw_rest, ops, nops, words))) return r;
    if ((r = g9_enc_sop1(mnem, ops, nops, words))) return r;
    if ((r = g9_enc_sop2(mnem, ops, nops, words))) return r;
    if ((r = g9_enc_sopc(mnem, ops, nops, words))) return r;
    if ((r = g9_enc_sopk(mnem, ops, nops, words))) return r;
    if ((r = g9_enc_vop1(mnem, ops, nops, words))) return r;
    if ((r = g9_enc_vop2(mnem, ops, nops, words))) return r;
    if ((r = g9_enc_vopc(mnem, ops, nops, words))) return r;
    if ((r = g9_enc_vop3(mnem, ops, nops, &md, words))) return r;
    if ((r = g9_enc_vop3p(mnem, ops, nops, &md, words))) return r;
    if ((r = g9_enc_smem(mnem, ops, nops, &md, words))) return r;
    if ((r = g9_enc_flat(mnem, ops, nops, &md, words))) return r;
    if ((r = g9_enc_ds(mnem, ops, nops, &md, words))) return r;
    g9_err = "unknown GFX942 mnemonic";
    return -ENOSYS;
}

static int g9_bare_valu(const char *m, size_t n) {
    static const char *const sfx[] = { "_e32", "_e64", "_dpp", "_sdwa" };
    if (n < 3 || strncmp(m, "v_", 2)) return 0;
    for (size_t i = 0; i < sizeof(sfx) / sizeof(*sfx); ++i) {
        size_t sl = strlen(sfx[i]);
        if (n > sl && !strncmp(m + n - sl, sfx[i], sl)) return 0;
    }
    return 1;
}

int amdoss_asm_encode_gfx9(const char *text, uint32_t words[3]) {
    int r = g9_encode_line(text, words);
    if (r > 0) return r;
    const char *m = text;
    while (*m == ' ' || *m == '\t') ++m;
    size_t mn = strcspn(m, " \t");
    if (!g9_bare_valu(m, mn) || strlen(text) + 4 >= G9_MAX_LINE) return r;
    const char *first = g9_err;
    const char *best = NULL;
    int err = r;
    static const char *const forms[] = { "_e32", "_e64" };
    for (size_t i = 0; i < 2; ++i) {
        char line[G9_MAX_LINE];
        snprintf(line, sizeof(line), "%.*s%s%s", (int)(m - text + mn), text, forms[i], m + mn);
        int s = g9_encode_line(line, words);
        if (s > 0) return s;
        if (s != -ENOSYS) { err = s; best = g9_err; }
    }
    g9_err = best ? best : first;
    return best ? err : r;
}
