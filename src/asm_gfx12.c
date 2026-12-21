/* SPDX-License-Identifier: MIT */
/* Cleanroom GFX12 (RDNA4, gfx1200 / gfx1201) AMDGCN encoder.
 * Encodings were verified byte-for-byte against ROCm LLVM llvm-mc -mcpu=gfx1201
 * via tests/asm_gfx12_corpus.h. Zero external tools required at build or runtime. */
#include <kiln/asm.h>

#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { G12_MAX_OPS = 8, G12_MAX_LINE = 512 };

enum g12_op_kind {
    G12_NONE = 0, G12_VGPR, G12_VPAIR,
    G12_SGPR, G12_SPAIR, G12_LITERAL, G12_LABEL
};

struct g12_op {
    enum g12_op_kind kind;
    uint32_t value;
    uint32_t count;
    uint32_t neg, abs;
    char text[192];
};

struct g12_mods {
    uint32_t th, scope, gds;
    int th_set, scope_set, th_is_atomic_ret;
    long long offset;
    int offset_set;
    uint32_t offset0, offset1;
    int off01_set;
    uint32_t clamp, omod, op_sel, op_sel_hi, neg_lo, neg_hi;
    int omod_set, op_sel_set, op_sel_hi_set, neg_lo_set, neg_hi_set;
    uint32_t dpp_ctrl, dpp_row_mask, dpp_bank_mask, dpp_bound_ctrl, dpp_fi;
    int dpp_set, dpp_rm_set, dpp_bm_set;
};

struct name_op { const char *name; uint32_t op; };
struct ds_def { const char *name; uint8_t op, nroles, roles[4], two_offsets; };
struct flat_def { const char *name; uint8_t op, seg, nroles, roles[3]; };
struct mem_def { const char *name; uint8_t op, has_args; };

#include "asm_gfx12_tables.h"
#include "asm_gfx12_mem_tables.h"
#include "asm_gfx12_mod_tables.h"

static _Thread_local const char *g12_err;

const char *kiln_asm_gfx12_last_error(void);
int kiln_asm_encode_gfx12(const char *text, uint32_t words[3]);

const char *kiln_asm_gfx12_last_error(void) { return g12_err; }
static int g12_rej(const char *m) { g12_err = m; return -EINVAL; }
static int g12_range(const char *m) { g12_err = m; return -ERANGE; }

static void g12_skip(const char **p) { while (**p == ' ' || **p == '\t') ++(*p); }

static int g12_next_tok(const char **p, char *out, size_t cap) {
    g12_skip(p);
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

static int g12_looks_num(const char *t) {
    if (*t == '-' || *t == '+') ++t;
    return (*t >= '0' && *t <= '9') || (*t == '.' && t[1] >= '0' && t[1] <= '9');
}

/* GFX12 special SGPR codes (identical to GFX11: null=124, m0=125, exec=126). */
static int g12_named_sgpr(const char *name, uint32_t *out) {
    static const struct { const char *n; uint32_t c; } tbl[] = {
        { "vcc_lo", 106 }, { "vcc_hi", 107 }, { "vcc", 106 },
        { "ttmp0", 108 }, { "ttmp1", 109 }, { "ttmp2", 110 }, { "ttmp3", 111 },
        { "ttmp4", 112 }, { "ttmp5", 113 }, { "ttmp6", 114 }, { "ttmp7", 115 },
        { "ttmp8", 116 }, { "ttmp9", 117 }, { "ttmp10", 118 }, { "ttmp11", 119 },
        { "ttmp12", 120 }, { "ttmp13", 121 }, { "ttmp14", 122 }, { "ttmp15", 123 },
        { "exec_lo", 126 }, { "exec_hi", 127 }, { "exec", 126 },
        { "m0", 125 }, { "null", 124 },
        { "flat_scratch_lo", 104 }, { "flat_scratch_hi", 105 },
        { "xnack_mask_lo", 102 }, { "xnack_mask_hi", 103 },
        { "scc", 253 },
    };
    for (size_t i = 0; i < sizeof(tbl) / sizeof(*tbl); ++i)
        if (!strcmp(name, tbl[i].n)) { *out = tbl[i].c; return 0; }
    return -ENOENT;
}

static int g12_parse_range(const char *s, unsigned limit, struct g12_op *o) {
    char *end;
    unsigned long lo = strtoul(s, &end, 10);
    if (end == s || *end != ':') return g12_rej("malformed register range");
    const char *hs = end + 1;
    unsigned long hi = strtoul(hs, &end, 10);
    if (end == hs || end[0] != ']' || end[1]) return g12_rej("malformed register range");
    if (hi < lo || hi > limit) return g12_range("register range out of bounds");
    o->value = (uint32_t)lo;
    o->count = (uint32_t)(hi - lo + 1);
    return 0;
}

static int g12_parse_op(const char *tok, struct g12_op *o) {
    memset(o, 0, sizeof(*o));
    if (strlen(tok) >= sizeof(o->text)) return g12_rej("operand too long");
    char inner[192];
    uint32_t neg = 0, abs = 0;
    const char *t = tok;
    for (;;) {
        size_t len = strlen(t);
        if (t[0] == '-' && !g12_looks_num(t)) { neg = 1; ++t; continue; }
        if (!strncmp(t, "neg(", 4) && len > 5 && t[len - 1] == ')') {
            neg = 1; snprintf(inner, sizeof(inner), "%.*s", (int)(len - 5), t + 4); t = inner; continue;
        }
        if (!strncmp(t, "abs(", 4) && len > 5 && t[len - 1] == ')') {
            abs = 1; snprintf(inner, sizeof(inner), "%.*s", (int)(len - 5), t + 4); t = inner; continue;
        }
        if (len > 2 && t[0] == '|' && t[len - 1] == '|') {
            abs = 1; snprintf(inner, sizeof(inner), "%.*s", (int)(len - 2), t + 1); t = inner; continue;
        }
        break;
    }
    o->neg = neg;
    o->abs = abs;
    snprintf(o->text, sizeof(o->text), "%s", t);

    uint32_t code;
    if (!g12_named_sgpr(t, &code)) {
        o->kind = G12_SGPR; o->value = code; o->count = 1; return 0;
    }
    if (t[0] == 'v' && t[1] == '[') {
        o->kind = G12_VPAIR; return g12_parse_range(t + 2, 255, o);
    }
    if (t[0] == 's' && t[1] == '[') {
        o->kind = G12_SPAIR; return g12_parse_range(t + 2, 105, o);
    }
    if (t[0] == 'v' && isdigit((unsigned char)t[1])) {
        char *end;
        unsigned long n = strtoul(t + 1, &end, 10);
        if (*end == '.' && (end[1] == 'l' || end[1] == 'h') && !end[2])
            return g12_rej("GFX12 true16 half-register suffixes (.l/.h) are not yet supported");
        if (!*end) {
            if (n > 255) return g12_range("VGPR index out of range");
            o->kind = G12_VGPR; o->value = (uint32_t)n; o->count = 1; return 0;
        }
    }
    if (t[0] == 's' && isdigit((unsigned char)t[1])) {
        char *end;
        unsigned long n = strtoul(t + 1, &end, 10);
        if (!*end) {
            if (n > 105) return g12_range("SGPR index out of range (GFX12 max s105)");
            o->kind = G12_SGPR; o->value = (uint32_t)n; o->count = 1; return 0;
        }
    }
    if (g12_looks_num(t)) {
        char *end;
        if (strchr(t, '.') || ((t[0] != '0' || (t[1] != 'x' && t[1] != 'X')) &&
            (strchr(t, 'e') || strchr(t, 'E')))) {
            float fv = strtof(t, &end);
            if (!*end) {
                uint32_t bits;
                memcpy(&bits, &fv, sizeof(bits));
                o->kind = G12_LITERAL; o->value = bits; return 0;
            }
        }
        errno = 0;
        if (t[0] == '-') {
            long long sv = strtoll(t, &end, 0);
            if (!errno && !*end) {
                if (sv < -0x80000000LL || sv > 0x7FFFFFFFLL)
                    return g12_range("32-bit signed literal out of range");
                o->kind = G12_LITERAL; o->value = (uint32_t)sv; return 0;
            }
            return g12_range("literal out of range");
        } else {
            unsigned long long uv = strtoull(t, &end, 0);
            if (!errno && !*end) {
                if (uv > 0xFFFFFFFFULL)
                    return g12_range("32-bit unsigned literal out of range");
                o->kind = G12_LITERAL; o->value = (uint32_t)uv; return 0;
            }
            return g12_range("literal out of range");
        }
    }
    o->kind = G12_LABEL;
    return 0;
}

static int g12_inline_const(const struct g12_op *o, uint32_t *code) {
    if (o->kind != G12_LITERAL) return 0;
    static const struct { uint32_t bits, code; } fconsts[] = {
        { 0x3F000000u, 240 }, { 0xBF000000u, 241 },
        { 0x3F800000u, 242 }, { 0xBF800000u, 243 },
        { 0x40000000u, 244 }, { 0xC0000000u, 245 },
        { 0x40800000u, 246 }, { 0xC0800000u, 247 },
        { 0x3E22F983u, 248 },
    };
    int32_t sv = (int32_t)o->value;
    if (sv >= 0 && sv <= 64) { *code = 128u + (uint32_t)sv; return 1; }
    if (sv >= -16 && sv <= -1) { *code = 192u + (uint32_t)(-sv); return 1; }
    for (size_t i = 0; i < sizeof(fconsts) / sizeof(*fconsts); ++i)
        if (o->value == fconsts[i].bits) { *code = fconsts[i].code; return 1; }
    return 0;
}

static int g12_is_sgpr(const struct g12_op *o) { return o->kind == G12_SGPR || o->kind == G12_SPAIR; }
static int g12_is_vgpr(const struct g12_op *o) { return o->kind == G12_VGPR || o->kind == G12_VPAIR; }
static int g12_is_off(const struct g12_op *o) { return o->kind == G12_LABEL && !strcmp(o->text, "off"); }

static int g12_sop_src(const struct g12_op *o, uint32_t *code, uint32_t *lit) {
    if (g12_is_sgpr(o)) { *code = o->value; return 0; }
    if (o->kind == G12_LITERAL) {
        if (g12_inline_const(o, code)) return 0;
        *code = 255u; *lit = o->value; return 1;
    }
    return g12_rej("expected SGPR or constant");
}

static int g12_vop_src(const struct g12_op *o, uint32_t *code, uint32_t *lit) {
    if (g12_is_vgpr(o)) { *code = 256u + o->value; return 0; }
    return g12_sop_src(o, code, lit);
}

static int g12_imm16(const struct g12_op *o, uint32_t *out) {
    if (o->kind != G12_LITERAL) return g12_rej("expected 16-bit immediate");
    int32_t s = (int32_t)o->value;
    if (s < -32768 || s > 65535) return g12_range("16-bit immediate out of range");
    *out = (uint32_t)s & 0xFFFFu;
    return 0;
}

static uint32_t g12_table_op(const struct name_op *t, size_t n, const char *m, int *found) {
    for (size_t i = 0; i < n; ++i)
        if (!strcmp(m, t[i].name)) { *found = 1; return t[i].op; }
    *found = 0;
    return 0;
}

static int g12_parse_dpp(const char *buf, struct g12_mods *md) {
    if (!strncmp(buf, "row_mask:", 9)) {
        md->dpp_row_mask = (uint32_t)strtoul(buf + 9, NULL, 0) & 0xFu; md->dpp_rm_set = 1; return 0;
    }
    if (!strncmp(buf, "bank_mask:", 10)) {
        md->dpp_bank_mask = (uint32_t)strtoul(buf + 10, NULL, 0) & 0xFu; md->dpp_bm_set = 1; return 0;
    }
    if (!strcmp(buf, "bound_ctrl:1") || !strcmp(buf, "bound_ctrl:0")) {
        md->dpp_bound_ctrl = (uint32_t)(buf[11] - '0'); return 0;
    }
    if (!strcmp(buf, "fi:1") || !strcmp(buf, "fi:0")) {
        md->dpp_fi = (uint32_t)(buf[3] - '0'); return 0;
    }
    if (!strncmp(buf, "quad_perm:[", 11)) {
        unsigned p[4];
        const char *v = buf + 11;
        for (int i = 0; i < 4; ++i) {
            if (*v < '0' || *v > '3') return g12_rej("bad quad_perm");
            p[i] = (unsigned)(*v - '0'); ++v;
            if (i < 3) { if (*v != ',') return g12_rej("bad quad_perm"); ++v; }
        }
        if (v[0] != ']' || v[1]) return g12_rej("bad quad_perm");
        md->dpp_ctrl = p[0] | (p[1] << 2) | (p[2] << 4) | (p[3] << 6);
        md->dpp_set = 1;
        return 0;
    }
    if (!strcmp(buf, "row_mirror")) { md->dpp_ctrl = 0x140; md->dpp_set = 1; return 0; }
    if (!strcmp(buf, "row_half_mirror")) { md->dpp_ctrl = 0x141; md->dpp_set = 1; return 0; }
    if (!strncmp(buf, "row_shl:", 8)) {
        unsigned v = (unsigned)strtoul(buf + 8, NULL, 0);
        if (v < 1 || v > 15) return g12_range("row_shl out of range");
        md->dpp_ctrl = 0x100u + v; md->dpp_set = 1; return 0;
    }
    if (!strncmp(buf, "row_shr:", 8)) {
        unsigned v = (unsigned)strtoul(buf + 8, NULL, 0);
        if (v < 1 || v > 15) return g12_range("row_shr out of range");
        md->dpp_ctrl = 0x110u + v; md->dpp_set = 1; return 0;
    }
    if (!strncmp(buf, "row_ror:", 8)) {
        unsigned v = (unsigned)strtoul(buf + 8, NULL, 0);
        if (v < 1 || v > 15) return g12_range("row_ror out of range");
        md->dpp_ctrl = 0x120u + v; md->dpp_set = 1; return 0;
    }
    if (!strncmp(buf, "row_share:", 10)) {
        unsigned v = (unsigned)strtoul(buf + 10, NULL, 0);
        if (v > 15) return g12_range("row_share out of range");
        md->dpp_ctrl = 0x150u + v; md->dpp_set = 1; return 0;
    }
    if (!strncmp(buf, "row_xmask:", 10)) {
        unsigned v = (unsigned)strtoul(buf + 10, NULL, 0);
        if (v > 15) return g12_range("row_xmask out of range");
        md->dpp_ctrl = 0x160u + v; md->dpp_set = 1; return 0;
    }
    if (!strcmp(buf, "row_bcast:15")) { md->dpp_ctrl = 0x142; md->dpp_set = 1; return 0; }
    if (!strcmp(buf, "row_bcast:31")) { md->dpp_ctrl = 0x143; md->dpp_set = 1; return 0; }
    return g12_rej("unknown DPP modifier");
}

static int g12_parse_th(const char *v, struct g12_mods *md) {
    static const struct { const char *name; uint32_t code; int atomic_ret; } tbl[] = {
        { "TH_LOAD_RT", 0, 0 }, { "TH_LOAD_NT", 1, 0 }, { "TH_LOAD_HT", 2, 0 },
        { "TH_LOAD_LU", 3, 0 }, { "TH_LOAD_BYPASS", 3, 0 },
        { "TH_LOAD_NT_RT", 4, 0 }, { "TH_LOAD_RT_NT", 5, 0 }, { "TH_LOAD_NT_HT", 6, 0 },
        { "TH_STORE_RT", 0, 0 }, { "TH_STORE_NT", 1, 0 }, { "TH_STORE_HT", 2, 0 },
        { "TH_STORE_WB", 3, 0 }, { "TH_STORE_BYPASS", 3, 0 },
        { "TH_STORE_NT_RT", 4, 0 }, { "TH_STORE_RT_NT", 5, 0 },
        { "TH_STORE_NT_HT", 6, 0 }, { "TH_STORE_NT_WB", 7, 0 },
        { "TH_ATOMIC_RT", 0, 0 }, { "TH_ATOMIC_RETURN", 1, 1 },
        { "TH_ATOMIC_NT", 2, 0 }, { "TH_ATOMIC_NT_RETURN", 3, 1 },
        { "TH_ATOMIC_CASCADE_RT", 4, 0 }, { "TH_ATOMIC_CASCADE_NT", 6, 0 },
    };
    for (size_t i = 0; i < sizeof(tbl) / sizeof(*tbl); ++i) {
        if (!strcmp(v, tbl[i].name)) {
            md->th = tbl[i].code;
            md->th_set = 1;
            md->th_is_atomic_ret = tbl[i].atomic_ret;
            return 0;
        }
    }
    return g12_rej("unknown GFX12 th: temporal hint");
}

static int g12_parse_scope(const char *v, struct g12_mods *md) {
    if (!strcmp(v, "SCOPE_CU")) { md->scope = 0; md->scope_set = 1; return 0; }
    if (!strcmp(v, "SCOPE_SE")) { md->scope = 1; md->scope_set = 1; return 0; }
    if (!strcmp(v, "SCOPE_DEV")) { md->scope = 2; md->scope_set = 1; return 0; }
    if (!strcmp(v, "SCOPE_SYS")) { md->scope = 3; md->scope_set = 1; return 0; }
    return g12_rej("unknown GFX12 scope: modifier");
}

static int g12_extract_mods(char *s, struct g12_mods *md) {
    memset(md, 0, sizeof(*md));
    md->dpp_row_mask = 0xFu;
    md->dpp_bank_mask = 0xFu;
    char *out = s;
    int depth = 0;
    for (char *p = s; *p;) {
        if (*p == ' ' || *p == '\t') { *out++ = *p++; continue; }
        char *word = p;
        while (*p && ((*p != ' ' && *p != '\t') || depth)) {
            if (*p == '[' || *p == '(') ++depth;
            else if ((*p == ']' || *p == ')') && --depth < 0) return g12_rej("unbalanced brackets");
            ++p;
        }
        if (depth) return g12_rej("unbalanced brackets");
        size_t len = (size_t)(p - word);
        char buf[64];
        int taken = 1;
        if (len < sizeof(buf)) {
            memcpy(buf, word, len);
            buf[len] = 0;
            char *endp;
            if (!strncmp(buf, "th:", 3)) {
                if (g12_parse_th(buf + 3, md)) return -EINVAL;
            } else if (!strncmp(buf, "scope:", 6)) {
                if (g12_parse_scope(buf + 6, md)) return -EINVAL;
            } else if (!strcmp(buf, "gds")) md->gds = 1;
            else if (!strcmp(buf, "clamp")) md->clamp = 1;
            else if (!strcmp(buf, "mul:2")) { md->omod = 1; md->omod_set = 1; }
            else if (!strcmp(buf, "mul:4")) { md->omod = 2; md->omod_set = 1; }
            else if (!strcmp(buf, "div:2")) { md->omod = 3; md->omod_set = 1; }
            else if (!strncmp(buf, "quad_perm:[", 11) || !strncmp(buf, "row_", 4) ||
                     !strncmp(buf, "bank_mask:", 10) || !strncmp(buf, "row_mask:", 9) ||
                     !strcmp(buf, "bound_ctrl:0") || !strcmp(buf, "bound_ctrl:1") ||
                     !strcmp(buf, "fi:0") || !strcmp(buf, "fi:1")) {
                if (g12_parse_dpp(buf, md)) return -EINVAL;
            } else if (!strncmp(buf, "op_sel:[", 8) || !strncmp(buf, "op_sel_hi:[", 11) ||
                       !strncmp(buf, "neg_lo:[", 8) || !strncmp(buf, "neg_hi:[", 8)) {
                char *v = strchr(buf, '[') + 1;
                uint32_t bits = 0;
                unsigned count = 0;
                for (;;) {
                    if ((*v != '0' && *v != '1') || count == 4) return g12_rej("malformed modifier list");
                    bits |= (uint32_t)(*v - '0') << count++;
                    ++v;
                    if (*v == ',') { ++v; continue; }
                    if (*v == ']' && !v[1]) break;
                    return g12_rej("malformed modifier list");
                }
                if (buf[1] == 'p' && buf[6] == ':') { md->op_sel = bits; md->op_sel_set = (int)count; }
                else if (buf[1] == 'p') { md->op_sel_hi = bits; md->op_sel_hi_set = (int)count; }
                else if (buf[4] == 'l') { md->neg_lo = bits; md->neg_lo_set = (int)count; }
                else { md->neg_hi = bits; md->neg_hi_set = (int)count; }
            } else if (!strncmp(buf, "offset:", 7) || !strncmp(buf, "offset0:", 8) ||
                       !strncmp(buf, "offset1:", 8)) {
                const char *val = strchr(buf, ':') + 1;
                errno = 0;
                long long v = strtoll(val, &endp, 0);
                if (errno || endp == val || *endp) return g12_rej("malformed offset");
                if (buf[6] == ':') { md->offset = v; md->offset_set = 1; }
                else if (v < 0 || v > 0xFF) return g12_range("offset0/offset1 out of range");
                else if (buf[6] == '0') { md->offset0 = (uint32_t)v; md->off01_set = 1; }
                else { md->offset1 = (uint32_t)v; md->off01_set = 1; }
            } else taken = 0;
        } else taken = 0;
        if (!taken) { memmove(out, word, len); out += len; }
        else while (out > s && (out[-1] == ' ' || out[-1] == '\t')) --out;
    }
    *out = 0;
    while (out > s && (out[-1] == ' ' || out[-1] == '\t')) *--out = 0;
    return 0;
}

static uint32_t g12_sopp(uint32_t op, uint32_t imm) {
    return 0xBF800000u | ((op & 0x7Fu) << 16) | (imm & 0xFFFFu);
}

static int g12_waitcnt_field(const char *t, const char *name, uint32_t maxv, uint32_t *out) {
    size_t nl = strlen(name), tl = strlen(t);
    if (tl < nl + 3 || strncmp(t, name, nl) || t[nl] != '(' || t[tl - 1] != ')') return 0;
    char *end;
    unsigned long v = strtoul(t + nl + 1, &end, 0);
    if (*end != ')' || end[1] || v > maxv) return g12_range("waitcnt value out of range");
    *out = (uint32_t)v;
    return 1;
}

static int g12_enc_sopp(const char *m, const struct g12_op *o, int n, uint32_t w[3]) {
    static const struct name_op zero_ops[] = {
        { "s_wait_idle", 0x0A }, { "s_barrier_leave", 0x15 },
        { "s_code_end", 0x1F }, { "s_endpgm", 0x30 }, { "s_endpgm_saved", 0x31 },
        { "s_wakeup", 0x34 }, { "s_ttracedata", 0x3A }, { "s_icache_inv", 0x3C },
    };
    static const struct name_op imm_ops[] = {
        { "s_nop", 0x00 }, { "s_setkill", 0x01 }, { "s_sethalt", 0x02 },
        { "s_sleep", 0x03 }, { "s_clause", 0x05 }, { "s_wait_event", 0x0B },
        { "s_trap", 0x10 }, { "s_round_mode", 0x11 }, { "s_denorm_mode", 0x12 },
        { "s_barrier_wait", 0x14 }, { "s_setprio", 0x35 },
        { "s_incperflevel", 0x38 }, { "s_decperflevel", 0x39 },
        { "s_ttracedata_imm", 0x3B },
        { "s_wait_loadcnt", 0x40 }, { "s_wait_storecnt", 0x41 },
        { "s_wait_samplecnt", 0x42 }, { "s_wait_bvhcnt", 0x43 },
        { "s_wait_expcnt", 0x44 }, { "s_wait_dscnt", 0x46 },
        { "s_wait_kmcnt", 0x47 }, { "s_wait_loadcnt_dscnt", 0x48 },
        { "s_wait_storecnt_dscnt", 0x49 },
    };
    static const struct name_op br_ops[] = {
        { "s_branch", 0x20 }, { "s_cbranch_scc0", 0x21 }, { "s_cbranch_scc1", 0x22 },
        { "s_cbranch_vccz", 0x23 }, { "s_cbranch_vccnz", 0x24 },
        { "s_cbranch_execz", 0x25 }, { "s_cbranch_execnz", 0x26 },
    };
    int found;
    uint32_t op = g12_table_op(zero_ops, sizeof(zero_ops) / sizeof(*zero_ops), m, &found);
    if (found) {
        if (n != 0) return g12_rej("takes no operands");
        w[0] = g12_sopp(op, 0);
        return 1;
    }
    op = g12_table_op(imm_ops, sizeof(imm_ops) / sizeof(*imm_ops), m, &found);
    if (found) {
        if (n != 1) return g12_rej("expected 16-bit immediate");
        uint32_t imm = 0;
        int r = g12_imm16(&o[0], &imm);
        if (r) return r;
        if (op == 0x40u || op == 0x41u || op == 0x42u || op == 0x43u || op == 0x46u) {
            if (imm > 63u) return g12_range("GFX12 wait counter must be 0..63");
        } else if (op == 0x47u) {
            if (imm > 31u) return g12_range("s_wait_kmcnt counter must be 0..31");
        } else if (op == 0x44u) {
            if (imm > 7u) return g12_range("s_wait_expcnt counter must be 0..7");
        }
        w[0] = g12_sopp(op, imm);
        return 1;
    }
    op = g12_table_op(br_ops, sizeof(br_ops) / sizeof(*br_ops), m, &found);
    if (found) {
        if (n != 1) return g12_rej("expected branch target");
        uint32_t imm = 0;
        if (o[0].kind != G12_LABEL) {
            int r = g12_imm16(&o[0], &imm);
            if (r) return r;
        }
        w[0] = g12_sopp(op, imm);
        return 1;
    }
    if (!strcmp(m, "s_sendmsg") || !strcmp(m, "s_sendmsghalt")) {
        uint32_t sop = m[9] ? 0x37u : 0x36u;
        if (n != 1) return g12_rej("s_sendmsg needs one operand");
        if (o[0].kind == G12_LITERAL) {
            uint32_t imm = 0;
            int r = g12_imm16(&o[0], &imm);
            if (r) return r;
            w[0] = g12_sopp(sop, imm);
            return 1;
        }
        if (!strcmp(o[0].text, "sendmsg(MSG_DEALLOC_VGPRS)")) {
            w[0] = g12_sopp(sop, 3u);
            return 1;
        }
        return g12_rej("unsupported s_sendmsg operand");
    }
    if (!strcmp(m, "s_delay_alu")) {
        static const struct name_op ids[] = {
            { "NO_DEP", 0 }, { "VALU_DEP_1", 1 }, { "VALU_DEP_2", 2 },
            { "VALU_DEP_3", 3 }, { "VALU_DEP_4", 4 },
            { "TRANS32_DEP_1", 5 }, { "TRANS32_DEP_2", 6 }, { "TRANS32_DEP_3", 7 },
            { "FMA_ACCUM_CYCLE_1", 8 }, { "SALU_CYCLE_1", 9 },
            { "SALU_CYCLE_2", 10 }, { "SALU_CYCLE_3", 11 },
        };
        static const struct name_op skips[] = {
            { "SAME", 0 }, { "NEXT", 1 }, { "SKIP_1", 2 }, { "SKIP_2", 3 },
            { "SKIP_3", 4 }, { "SKIP_4", 5 },
        };
        if (n == 1 && o[0].kind == G12_LITERAL) {
            uint32_t raw = 0;
            int r = g12_imm16(&o[0], &raw);
            if (r) return r;
            w[0] = g12_sopp(0x07, raw);
            return 1;
        }
        uint32_t imm = 0;
        for (int i = 0; i < n; ++i) {
            const char *t = o[i].text;
            size_t len = strlen(t);
            const char *lp = strchr(t, '(');
            if (!lp || t[len - 1] != ')') return g12_rej("malformed s_delay_alu field");
            char val[64];
            size_t vl = (size_t)(t + len - 1 - (lp + 1));
            if (vl >= sizeof(val)) return g12_rej("s_delay_alu value too long");
            memcpy(val, lp + 1, vl); val[vl] = 0;
            int ok;
            if (!strncmp(t, "instid0(", 8)) {
                uint32_t v = g12_table_op(ids, sizeof(ids) / sizeof(*ids), val, &ok);
                if (!ok) return g12_rej("unknown instid0 value");
                imm |= v & 0xFu;
            } else if (!strncmp(t, "instskip(", 9)) {
                uint32_t v = g12_table_op(skips, sizeof(skips) / sizeof(*skips), val, &ok);
                if (!ok) return g12_rej("unknown instskip value");
                imm |= (v & 0x7u) << 4;
            } else if (!strncmp(t, "instid1(", 8)) {
                uint32_t v = g12_table_op(ids, sizeof(ids) / sizeof(*ids), val, &ok);
                if (!ok) return g12_rej("unknown instid1 value");
                imm |= (v & 0xFu) << 7;
            } else {
                return g12_rej("unknown s_delay_alu field");
            }
        }
        w[0] = g12_sopp(0x07, imm);
        return 1;
    }
    if (!strcmp(m, "s_wait_alu") || !strcmp(m, "s_waitcnt_depctr")) {
        static const struct { const char *name; uint32_t shift, width; } fields[] = {
            { "depctr_sa_sdst", 0, 1 }, { "depctr_va_vcc", 1, 1 },
            { "depctr_vm_vsrc", 2, 3 }, { "depctr_hold_cnt", 7, 1 },
            { "depctr_va_ssrc", 8, 1 }, { "depctr_va_sdst", 9, 3 },
            { "depctr_va_vdst", 12, 4 },
        };
        if (n == 1 && o[0].kind == G12_LITERAL) {
            uint32_t raw = 0;
            int r = g12_imm16(&o[0], &raw);
            if (r) return r;
            w[0] = g12_sopp(0x08, raw);
            return 1;
        }
        uint32_t imm = 0xFF9Fu;
        for (int i = 0; i < n; ++i) {
            char list[192];
            snprintf(list, sizeof(list), "%s", o[i].text);
            for (char *save = NULL, *t = strtok_r(list, " &", &save); t; t = strtok_r(NULL, " &", &save)) {
                size_t len = strlen(t), f;
                for (f = 0; f < sizeof(fields) / sizeof(*fields); ++f) {
                    size_t fl = strlen(fields[f].name);
                    if (!strncmp(t, fields[f].name, fl) && t[fl] == '(' && t[len - 1] == ')') break;
                }
                if (f == sizeof(fields) / sizeof(*fields)) return g12_rej("unknown s_wait_alu field");
                char *end;
                unsigned long v = strtoul(t + strlen(fields[f].name) + 1, &end, 0);
                if (*end != ')' || end[1] || v >= (1ul << fields[f].width))
                    return g12_range("s_wait_alu field value out of range");
                uint32_t mask = ((1u << fields[f].width) - 1u) << fields[f].shift;
                imm = (imm & ~mask) | ((uint32_t)v << fields[f].shift);
            }
        }
        w[0] = g12_sopp(0x08, imm);
        return 1;
    }
    if (!strcmp(m, "s_waitcnt")) {
        if (n == 1 && o[0].kind == G12_LITERAL) {
            uint32_t imm = 0;
            int r = g12_imm16(&o[0], &imm);
            if (r) return r;
            w[0] = g12_sopp(0x09, imm);
            return 1;
        }
        uint32_t vm = 0x3Fu, lgkm = 0x3Fu, exp = 7u;
        if (n < 1) return g12_rej("expected waitcnt counters");
        for (int i = 0; i < n; ++i) {
            char buf[192];
            snprintf(buf, sizeof(buf), "%s", o[i].text);
            for (char *save = NULL, *t = strtok_r(buf, " &", &save); t; t = strtok_r(NULL, " &", &save)) {
                int r = g12_waitcnt_field(t, "vmcnt", 63, &vm);
                if (!r) r = g12_waitcnt_field(t, "lgkmcnt", 63, &lgkm);
                if (!r) r = g12_waitcnt_field(t, "expcnt", 7, &exp);
                if (r < 0) return r;
                if (!r) return g12_rej("unknown waitcnt counter");
            }
        }
        w[0] = g12_sopp(0x09, exp | (lgkm << 4) | (vm << 10));
        return 1;
    }
    return 0;
}

static int g12_enc_sop1(const char *m, const struct g12_op *o, int n, uint32_t w[3]) {
    int found;
    uint32_t op = g12_table_op(gfx12_sop1_defs, sizeof(gfx12_sop1_defs) / sizeof(*gfx12_sop1_defs), m, &found);
    if (!found) return 0;
    if (!strcmp(m, "s_getpc_b64")) {
        if (n != 1 || !g12_is_sgpr(&o[0])) return g12_rej("s_getpc_b64 needs sdst");
        w[0] = 0xBE800000u | ((o[0].value & 0x7Fu) << 16) | (op << 8);
        return 1;
    }
    if (!strcmp(m, "s_setpc_b64") || !strcmp(m, "s_barrier_signal") ||
        !strcmp(m, "s_barrier_signal_isfirst")) {
        if (n != 1) return g12_rej("SOP1 source-only instruction needs 1 operand");
        uint32_t src = 0, lit = 0;
        int nl = g12_sop_src(&o[0], &src, &lit);
        if (nl < 0) return nl;
        w[0] = 0xBE800000u | (op << 8) | (src & 0xFFu);
        if (nl) { w[1] = lit; return 2; }
        return 1;
    }
    if (n != 2 || !g12_is_sgpr(&o[0])) return g12_rej("SOP1 needs sdst, ssrc0");
    uint32_t src = 0, lit = 0;
    int nl = g12_sop_src(&o[1], &src, &lit);
    if (nl < 0) return nl;
    w[0] = 0xBE800000u | ((o[0].value & 0x7Fu) << 16) | (op << 8) | (src & 0xFFu);
    if (nl) { w[1] = lit; return 2; }
    return 1;
}

static int g12_enc_sop2(const char *m, const struct g12_op *o, int n, uint32_t w[3]) {
    int found;
    uint32_t op = g12_table_op(gfx12_sop2_defs, sizeof(gfx12_sop2_defs) / sizeof(*gfx12_sop2_defs), m, &found);
    if (!found) return 0;
    if (n != 3 || !g12_is_sgpr(&o[0])) return g12_rej("SOP2 needs sdst, ssrc0, ssrc1");
    uint32_t s0 = 0, s1 = 0, l0 = 0, l1 = 0;
    int nl0 = g12_sop_src(&o[1], &s0, &l0);
    if (nl0 < 0) return nl0;
    int nl1 = g12_sop_src(&o[2], &s1, &l1);
    if (nl1 < 0) return nl1;
    if (nl0 && nl1 && l0 != l1) return g12_rej("at most one literal in SOP2");
    w[0] = 0x80000000u | ((op & 0x7Fu) << 23) | ((o[0].value & 0x7Fu) << 16) |
           ((s1 & 0xFFu) << 8) | (s0 & 0xFFu);
    if (nl0 || nl1) { w[1] = nl0 ? l0 : l1; return 2; }
    return 1;
}

static int g12_enc_sopc(const char *m, const struct g12_op *o, int n, uint32_t w[3]) {
    int found;
    uint32_t op = g12_table_op(gfx12_sopc_defs, sizeof(gfx12_sopc_defs) / sizeof(*gfx12_sopc_defs), m, &found);
    if (!found) return 0;
    if (n != 2) return g12_rej("SOPC needs ssrc0, ssrc1");
    uint32_t s0 = 0, s1 = 0, l0 = 0, l1 = 0;
    int nl0 = g12_sop_src(&o[0], &s0, &l0);
    if (nl0 < 0) return nl0;
    int nl1 = g12_sop_src(&o[1], &s1, &l1);
    if (nl1 < 0) return nl1;
    if (nl0 && nl1 && l0 != l1) return g12_rej("at most one literal in SOPC");
    w[0] = 0xBF000000u | ((op & 0x7Fu) << 16) | ((s1 & 0xFFu) << 8) | (s0 & 0xFFu);
    if (nl0 || nl1) { w[1] = nl0 ? l0 : l1; return 2; }
    return 1;
}

static int g12_enc_sopk(const char *m, const struct g12_op *o, int n, uint32_t w[3]) {
    static const struct name_op defs[] = {
        { "s_movk_i32", 0x00 }, { "s_cmovk_i32", 0x02 },
        { "s_addk_co_i32", 0x0F }, { "s_addk_i32", 0x0F },
        { "s_mulk_i32", 0x10 },
    };
    if (!strcmp(m, "s_call_b64")) {
        if (n != 2 || o[0].kind != G12_SPAIR || o[0].count != 2)
            return g12_rej("s_call_b64 needs s[a:b], target");
        uint32_t imm = 0;
        if (o[1].kind != G12_LABEL) {
            int r = g12_imm16(&o[1], &imm);
            if (r) return r;
        }
        w[0] = 0xB0000000u | (0x14u << 23) | ((o[0].value & 0x7Fu) << 16) | imm;
        return 1;
    }
    int found;
    uint32_t op = g12_table_op(defs, sizeof(defs) / sizeof(*defs), m, &found);
    if (!found) return 0;
    if (n != 2 || !g12_is_sgpr(&o[0])) return g12_rej("SOPK needs sdst, simm16");
    uint32_t imm = 0;
    int r = g12_imm16(&o[1], &imm);
    if (r) return r;
    w[0] = 0xB0000000u | ((op & 0x1Fu) << 23) | ((o[0].value & 0x7Fu) << 16) | imm;
    return 1;
}

static int g12_enc_vop1(const char *m, const struct g12_op *o, int n, uint32_t w[3]) {
    int found;
    uint32_t op = g12_table_op(gfx12_vop1_defs, sizeof(gfx12_vop1_defs) / sizeof(*gfx12_vop1_defs), m, &found);
    if (!found) return 0;
    if (!strcmp(m, "v_nop")) {
        if (n != 0) return g12_rej("v_nop takes no operands");
        w[0] = 0x7E000000u | (op << 9);
        return 1;
    }
    if (!strcmp(m, "v_readfirstlane_b32")) {
        if (n != 2 || !g12_is_sgpr(&o[0]) || !g12_is_vgpr(&o[1]))
            return g12_rej("v_readfirstlane_b32 needs sdst, vsrc0");
        w[0] = 0x7E000000u | ((o[0].value & 0x7Fu) << 17) | (op << 9) | (256u + o[1].value);
        return 1;
    }
    if (n != 2 || !g12_is_vgpr(&o[0])) return g12_rej("VOP1 needs vdst, src0");
    uint32_t src0 = 0, lit = 0;
    int nl = g12_vop_src(&o[1], &src0, &lit);
    if (nl < 0) return nl;
    w[0] = 0x7E000000u | ((o[0].value & 0xFFu) << 17) | ((op & 0xFFu) << 9) | (src0 & 0x1FFu);
    if (nl) { w[1] = lit; return 2; }
    return 1;
}

static int g12_enc_vop2(const char *m, const struct g12_op *o, int n, uint32_t w[3]) {
    int found;
    uint32_t op = g12_table_op(gfx12_vop2_defs, sizeof(gfx12_vop2_defs) / sizeof(*gfx12_vop2_defs), m, &found);
    if (!found) return 0;
    /* FMA/MAD with mandatory 32-bit literal */
    if (!strcmp(m, "v_fmaak_f32") || !strcmp(m, "v_fmaak_f16")) {
        if (n != 4 || !g12_is_vgpr(&o[0]) || !g12_is_vgpr(&o[2]) || o[3].kind != G12_LITERAL)
            return g12_rej("v_fmaak needs vdst, src0, vsrc1, literal");
        uint32_t src0 = 0, dummy = 0;
        int nl = g12_vop_src(&o[1], &src0, &dummy);
        if (nl != 0) return nl < 0 ? nl : g12_rej("src0 cannot be a literal in v_fmaak");
        w[0] = (op << 25) | (o[0].value << 17) | ((o[2].value & 0xFFu) << 9) | (src0 & 0x1FFu);
        w[1] = o[3].value;
        return 2;
    }
    if (!strcmp(m, "v_fmamk_f32") || !strcmp(m, "v_fmamk_f16")) {
        if (n != 4 || !g12_is_vgpr(&o[0]) || o[2].kind != G12_LITERAL || !g12_is_vgpr(&o[3]))
            return g12_rej("v_fmamk needs vdst, src0, literal, vsrc1");
        uint32_t src0 = 0, dummy = 0;
        int nl = g12_vop_src(&o[1], &src0, &dummy);
        if (nl != 0) return nl < 0 ? nl : g12_rej("src0 cannot be a literal in v_fmamk");
        w[0] = (op << 25) | (o[0].value << 17) | ((o[3].value & 0xFFu) << 9) | (src0 & 0x1FFu);
        w[1] = o[2].value;
        return 2;
    }
    const struct g12_op *s0 = NULL, *s1 = NULL;
    if (!strcmp(m, "v_add_co_ci_u32_e32") || !strcmp(m, "v_sub_co_ci_u32_e32") ||
        !strcmp(m, "v_subrev_co_ci_u32_e32")) {
        if (n != 5 || !g12_is_sgpr(&o[1]) || o[1].value != 106u ||
            !g12_is_sgpr(&o[4]) || o[4].value != 106u)
            return g12_rej("VOP2 carry-in needs vdst, vcc_lo, src0, vsrc1, vcc_lo");
        s0 = &o[2]; s1 = &o[3];
    } else if (!strcmp(m, "v_cndmask_b32_e32")) {
        if (n != 4 || !g12_is_sgpr(&o[3]) || o[3].value != 106u)
            return g12_rej("v_cndmask_b32_e32 needs vdst, src0, vsrc1, vcc_lo");
        s0 = &o[1]; s1 = &o[2];
    } else {
        if (n != 3) return g12_rej("VOP2 needs 3 operands");
        s0 = &o[1]; s1 = &o[2];
    }
    if (!g12_is_vgpr(&o[0]) || !g12_is_vgpr(s1)) return g12_rej("VOP2 vdst/vsrc1 must be VGPR");
    uint32_t src0 = 0, lit = 0;
    int nl = g12_vop_src(s0, &src0, &lit);
    if (nl < 0) return nl;
    w[0] = (op << 25) | ((o[0].value & 0xFFu) << 17) | ((s1->value & 0xFFu) << 9) | (src0 & 0x1FFu);
    if (nl) { w[1] = lit; return 2; }
    return 1;
}

static int g12_enc_vopc(const char *m, const struct g12_op *o, int n, uint32_t w[3]) {
    int cmpx = !strncmp(m, "v_cmpx_", 7);
    char base[72];
    if (cmpx) snprintf(base, sizeof(base), "v_cmp_%s", m + 7);
    else snprintf(base, sizeof(base), "%s", m);
    int found;
    uint32_t op = g12_table_op(gfx12_vopc_defs, sizeof(gfx12_vopc_defs) / sizeof(*gfx12_vopc_defs), base, &found);
    if (!found) return 0;
    if (cmpx) {
        op |= 0x80u;
        if (n != 2 || !g12_is_vgpr(&o[1])) return g12_rej("v_cmpx_*_e32 needs src0, vsrc1");
        uint32_t src0 = 0, lit = 0;
        int nl = g12_vop_src(&o[0], &src0, &lit);
        if (nl < 0) return nl;
        w[0] = (0x3Eu << 25) | ((op & 0xFFu) << 17) | ((o[1].value & 0xFFu) << 9) | (src0 & 0x1FFu);
        if (nl) { w[1] = lit; return 2; }
        return 1;
    }
    if (n != 3 || !g12_is_sgpr(&o[0]) || o[0].value != 106u || !g12_is_vgpr(&o[2]))
        return g12_rej("VOPC_e32 needs vcc_lo, src0, vsrc1");
    uint32_t src0 = 0, lit = 0;
    int nl = g12_vop_src(&o[1], &src0, &lit);
    if (nl < 0) return nl;
    w[0] = (0x3Eu << 25) | ((op & 0xFFu) << 17) | ((o[2].value & 0xFFu) << 9) | (src0 & 0x1FFu);
    if (nl) { w[1] = lit; return 2; }
    return 1;
}

static int g12_enc_dpp(const char *m, const struct g12_op *o, int n,
                       const struct g12_mods *md, uint32_t w[3]) {
    char base[72];
    size_t ml = strlen(m);
    if (ml > 4 && !strcmp(m + ml - 4, "_dpp"))
        snprintf(base, sizeof(base), "%.*s_e32", (int)(ml - 4), m);
    else
        snprintf(base, sizeof(base), "%s_e32", m);
    int f1 = 0, f2 = 0;
    uint32_t op1 = g12_table_op(gfx12_vop1_defs, sizeof(gfx12_vop1_defs) / sizeof(*gfx12_vop1_defs), base, &f1);
    uint32_t op2 = g12_table_op(gfx12_vop2_defs, sizeof(gfx12_vop2_defs) / sizeof(*gfx12_vop2_defs), base, &f2);
    uint32_t dpp_w1 = ((md->dpp_ctrl & 0x1FFu) << 8) | ((md->dpp_fi ? 1u : 0u) << 18) |
                      ((md->dpp_bound_ctrl ? 1u : 0u) << 19) |
                      ((md->dpp_bank_mask & 0xFu) << 24) | ((md->dpp_row_mask & 0xFu) << 28);
    if (f1 && n == 2) {
        if (!g12_is_vgpr(&o[0]) || !g12_is_vgpr(&o[1])) return g12_rej("DPP VOP1 needs VGPRs");
        w[0] = (0x3Fu << 25) | ((o[0].value & 0xFFu) << 17) | (op1 << 9) | 0xFAu;
        w[1] = dpp_w1 | (o[1].value & 0xFFu) |
               ((o[1].neg ? 1u : 0u) << 20) | ((o[1].abs ? 1u : 0u) << 21);
        return 2;
    }
    if (f2 && n == 3) {
        if (!g12_is_vgpr(&o[0]) || !g12_is_vgpr(&o[1]) || !g12_is_vgpr(&o[2]))
            return g12_rej("DPP VOP2 needs VGPRs");
        w[0] = (op2 << 25) | ((o[0].value & 0xFFu) << 17) | ((o[2].value & 0xFFu) << 9) | 0xFAu;
        w[1] = dpp_w1 | (o[1].value & 0xFFu) |
               ((o[1].neg ? 1u : 0u) << 20) | ((o[1].abs ? 1u : 0u) << 21) |
               ((o[2].neg ? 1u : 0u) << 22) | ((o[2].abs ? 1u : 0u) << 23);
        return 2;
    }
    return g12_rej("unsupported GFX12 DPP mnemonic");
}

static int g12_enc_vop3(const char *m, const struct g12_op *o, int n,
                        const struct g12_mods *md, uint32_t w[3]) {
    int cmpx = !strncmp(m, "v_cmpx_", 7);
    char base[72];
    if (cmpx) snprintf(base, sizeof(base), "v_cmp_%s", m + 7);
    else snprintf(base, sizeof(base), "%s", m);
    int found;
    uint32_t op = g12_table_op(gfx12_vop3_defs, sizeof(gfx12_vop3_defs) / sizeof(*gfx12_vop3_defs), base, &found);
    if (!found) return 0;
    if (cmpx) op |= 0x80u;

    uint32_t vdst = 0, sdst = 0;
    int first_src = 1;
    int is_sdst_vop3b = !strcmp(m, "v_add_co_u32") || !strcmp(m, "v_sub_co_u32") ||
                        !strcmp(m, "v_subrev_co_u32") ||
                        !strcmp(m, "v_add_co_ci_u32_e64") || !strcmp(m, "v_sub_co_ci_u32_e64") ||
                        !strcmp(m, "v_subrev_co_ci_u32_e64") ||
                        !strcmp(m, "v_mad_u64_u32") || !strcmp(m, "v_mad_i64_i32") ||
                        !strcmp(m, "v_div_scale_f32") || !strcmp(m, "v_div_scale_f64");
    if (op < 0x100u) {
        if (cmpx && n == 2) {
            vdst = 126u;
            first_src = 0;
        } else if (n == 3 && g12_is_sgpr(&o[0])) {
            vdst = o[0].value;
        } else {
            return g12_rej("VOP3 compare needs sdst, src0, src1");
        }
    } else if (!strcmp(m, "v_readlane_b32")) {
        if (n != 3 || !g12_is_sgpr(&o[0])) return g12_rej("v_readlane_b32 needs sdst, vsrc0, lane");
        vdst = o[0].value;
    } else if (is_sdst_vop3b) {
        if (n < 4 || n > 5 || !g12_is_vgpr(&o[0]) || !g12_is_sgpr(&o[1]))
            return g12_rej("VOP3B needs vdst, sdst, srcs...");
        vdst = o[0].value; sdst = o[1].value; first_src = 2;
    } else {
        if (n < 2 || n > 4 || !g12_is_vgpr(&o[0])) return g12_rej("VOP3 needs vdst and 1..3 sources");
        vdst = o[0].value;
    }

    uint32_t srcs[3] = { 0, 0, 0 };
    uint32_t abs_bits = 0, neg_bits = 0;
    int has_lit = 0;
    uint32_t lit_val = 0;
    int nsrc = n - first_src;
    if (nsrc < 1 || nsrc > 3) return g12_rej("bad VOP3 source count");
    for (int i = 0; i < nsrc; ++i) {
        uint32_t lit = 0;
        int nl = g12_vop_src(&o[first_src + i], &srcs[i], &lit);
        if (nl < 0) return nl;
        if (nl > 0) {
            if (has_lit && lit_val != lit) return g12_rej("at most one 32-bit literal in VOP3");
            has_lit = 1; lit_val = lit;
        }
        if (o[first_src + i].abs) abs_bits |= 1u << i;
        if (o[first_src + i].neg) neg_bits |= 1u << i;
    }
    for (int i = 0; i < first_src; ++i)
        if (o[i].neg || o[i].abs) return g12_rej("a destination takes no source modifier");
    if (md->op_sel_hi_set || md->neg_lo_set || md->neg_hi_set)
        return g12_rej("op_sel_hi, neg_lo and neg_hi apply only to VOP3P");
    {
        int mod_known = 0;
        uint32_t allowed = g12_table_op(gfx12_vop3_mod_defs,
                                        sizeof(gfx12_vop3_mod_defs) / sizeof(*gfx12_vop3_mod_defs),
                                        base, &mod_known);
        if (!mod_known) allowed = 0;
        if (md->clamp && !(allowed & G12_MOD_CLAMP)) return g12_rej("this GFX12 VOP3 instruction takes no clamp");
        if (md->omod_set && !(allowed & G12_MOD_OMOD)) return g12_rej("this GFX12 VOP3 instruction takes no output modifier");
        if (md->op_sel_set && !(allowed & G12_MOD_OPSEL)) return g12_rej("this GFX12 VOP3 instruction takes no op_sel");
        if (neg_bits && !(allowed & G12_MOD_NEG)) return g12_rej("this GFX12 VOP3 instruction takes no negated source");
        if (abs_bits && !(allowed & G12_MOD_ABS)) return g12_rej("this GFX12 VOP3 instruction takes no absolute-value source");
    }

    /* GFX12 VOP3 prefix is 0x35 << 26 (0xD4000000), identical to GFX11. */
    uint32_t w0 = (0x35u << 26) | ((op & 0x3FFu) << 16) | (vdst & 0xFFu);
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
    if (has_lit) { w[2] = lit_val; return 3; }
    return 2;
}

static int g12_enc_vop3p(const char *m, const struct g12_op *o, int n,
                         const struct g12_mods *md, uint32_t w[3]) {
    int found;
    uint32_t op = g12_table_op(gfx12_vop3p_defs, sizeof(gfx12_vop3p_defs) / sizeof(*gfx12_vop3p_defs), m, &found);
    if (!found) return 0;
    if (n < 3 || n > 4 || !g12_is_vgpr(&o[0])) return g12_rej("VOP3P needs vdst and 2..3 sources");
    if (md->omod_set) return g12_rej("VOP3P takes no output modifier");
    uint32_t s[3] = { 0, 0, 0 };
    int has_lit = 0;
    uint32_t lit_val = 0;
    for (int i = 0; i < n - 1; ++i) {
        uint32_t lit = 0;
        int nl = g12_vop_src(&o[1 + i], &s[i], &lit);
        if (nl < 0) return nl;
        if (nl > 0) {
            if (has_lit && lit_val != lit) return g12_rej("at most one 32-bit literal in VOP3P");
            has_lit = 1; lit_val = lit;
        }
    }
    uint32_t op_sel = md->op_sel_set ? md->op_sel : 0u;
    uint32_t op_sel_hi = md->op_sel_hi_set ? md->op_sel_hi : 7u;
    uint32_t neg_lo = md->neg_lo_set ? md->neg_lo : 0u;
    uint32_t neg_hi = md->neg_hi_set ? md->neg_hi : 0u;
    w[0] = 0xCC000000u | ((op & 0x7Fu) << 16) | ((md->clamp ? 1u : 0u) << 15) |
           (((op_sel_hi >> 2) & 1u) << 14) | ((op_sel & 0x7u) << 11) |
           ((neg_hi & 0x7u) << 8) | (o[0].value & 0xFFu);
    w[1] = (s[0] & 0x1FFu) | ((s[1] & 0x1FFu) << 9) | ((s[2] & 0x1FFu) << 18) |
           ((op_sel_hi & 0x3u) << 27) | ((neg_lo & 0x7u) << 29);
    if (has_lit) { w[2] = lit_val; return 3; }
    return 2;
}

static int g12_enc_smem(const char *m, const struct g12_op *o, int n,
                        const struct g12_mods *md, uint32_t w[3]) {
    int found = 0; uint32_t op = 0; int has_args = 0;
    for (size_t i = 0; i < sizeof(gfx12_smem_defs) / sizeof(*gfx12_smem_defs); ++i) {
        if (!strcmp(m, gfx12_smem_defs[i].name)) {
            op = gfx12_smem_defs[i].op; has_args = gfx12_smem_defs[i].has_args; found = 1; break;
        }
    }
    if (!found) return 0;
    if (md->th_set && md->th > 3u) return g12_rej("invalid th: value for GFX12 SMEM");
    /* w0: [31:26]=0x3D, [24:23]=th, [22:21]=scope, [19:13]=op, [12:6]=sdata, [5:0]=sbase>>1
     * w1: [31:25]=soffset (0x7C=null), [23:0]=signed 24-bit ioffset */
    if (!has_args) {
        if (n != 0) return g12_rej("SMEM instruction takes no operands");
        w[0] = (0x3Du << 26) | ((md->th & 3u) << 23) | ((md->scope & 3u) << 21) | (op << 13);
        w[1] = 0;
        return 2;
    }
    if (n != 3 || !g12_is_sgpr(&o[0]) || o[1].kind != G12_SPAIR)
        return g12_rej("SMEM needs sdata, sbase, offset");
    uint32_t need_base = !strncmp(m, "s_buffer_", 9) ? 4u : 2u;
    if (o[1].count != need_base) return g12_rej("SMEM sbase must be SGPR pair (quad for buffer)");
    uint32_t soffset = 0x7Cu; /* null */
    long long ioff = md->offset_set ? md->offset : 0;
    if (o[2].kind == G12_SGPR) {
        soffset = o[2].value & 0x7Fu;
    } else if (o[2].kind == G12_LITERAL) {
        if (md->offset_set) return g12_rej("SMEM cannot combine immediate operand and offset:");
        ioff = (int32_t)o[2].value;
    } else {
        return g12_rej("SMEM offset must be SGPR or immediate");
    }
    if (ioff < -0x800000LL || ioff > 0x7FFFFFLL) return g12_range("SMEM 24-bit offset out of range");
    w[0] = (0x3Du << 26) | ((md->th & 3u) << 23) | ((md->scope & 3u) << 21) |
           ((op & 0x7Fu) << 13) | ((o[0].value & 0x7Fu) << 6) | ((o[1].value >> 1) & 0x3Fu);
    w[1] = (soffset << 25) | ((uint32_t)ioff & 0xFFFFFFu);
    return 2;
}

static int g12_enc_flat(const char *m, const struct g12_op *o, int n,
                        const struct g12_mods *md, uint32_t w[3]) {
    const struct flat_def *def = NULL;
    for (size_t i = 0; i < sizeof(gfx12_flat_defs) / sizeof(*gfx12_flat_defs); ++i)
        if (!strcmp(m, gfx12_flat_defs[i].name)) { def = &gfx12_flat_defs[i]; break; }
    if (!def) return 0;

    /* Zero-operand cache control ops: global_inv, global_wb, global_wbinv */
    if (def->nroles == 0) {
        if (n != 0) return g12_rej("cache control op takes no register operands");
        w[0] = ((0xECu + def->seg) << 24) | ((uint32_t)def->op << 14) | 0x7Cu;
        w[1] = ((md->th & 7u) << 20) | ((md->scope & 3u) << 18);
        w[2] = 0;
        return 3;
    }

    int has_saddr = def->seg != 0;
    int nreg = n - (has_saddr ? 1 : 0);
    unsigned skip = 0;
    int atomic = def->roles[0] == 1 && strstr(m, "_atomic_") != NULL;
    if (atomic && nreg == (int)def->nroles - 1) skip = 1;
    else if (nreg != (int)def->nroles) return g12_rej("wrong operand count for GFX12 VFLAT/VSCRATCH/VGLOBAL");
    if (atomic && skip && md->th_is_atomic_ret)
        return g12_rej("non-returning atomic must not use TH_ATOMIC_*RETURN");
    if (atomic && !skip && !md->th_is_atomic_ret)
        return g12_rej("returning atomic requires th:TH_ATOMIC_RETURN or TH_ATOMIC_NT_RETURN");

    uint32_t vdst = 0, vaddr = 0, vdata = 0, sve = 0, saddr = 0x7Cu;
    for (unsigned i = skip; i < def->nroles; ++i) {
        const struct g12_op *opnd = &o[i - skip];
        uint8_t role = def->roles[i];
        if (role == 2 && def->seg == 1 && g12_is_off(opnd)) { sve = 0; vaddr = 0; continue; }
        if (!g12_is_vgpr(opnd)) return g12_rej("expected VGPR operand");
        if (role == 1) vdst = opnd->value;
        else if (role == 2) { vaddr = opnd->value; if (def->seg == 1) sve = 1u; }
        else if (role == 3) vdata = opnd->value;
    }
    if (has_saddr) {
        const struct g12_op *sa = &o[nreg];
        if (g12_is_off(sa)) saddr = 0x7Cu;
        else if (g12_is_sgpr(sa)) saddr = sa->value & 0x7Fu;
        else return g12_rej("saddr must be SGPR/pair or off");
    }
    if (md->offset < -0x800000LL || md->offset > 0x7FFFFFLL)
        return g12_range("GFX12 24-bit offset out of range");

    /* GFX12 96-bit VFLAT/VSCRATCH/VGLOBAL:
     * w0: [31:24]=0xEC+seg, [21:14]=op, [7:0]=saddr
     * w1: [30:23]=vdata, [22:20]=th, [19:18]=scope, [17]=sve, [7:0]=vdst
     * w2: [31:8]=signed 24-bit ioffset, [7:0]=vaddr */
    w[0] = ((0xECu + def->seg) << 24) | ((uint32_t)def->op << 14) | (saddr & 0x7Fu);
    w[1] = ((vdata & 0xFFu) << 23) | ((md->th & 7u) << 20) | ((md->scope & 3u) << 18) |
           (sve << 17) | (vdst & 0xFFu);
    w[2] = (((uint32_t)md->offset & 0xFFFFFFu) << 8) | (vaddr & 0xFFu);
    return 3;
}

static int g12_enc_ds(const char *m, const struct g12_op *o, int n,
                      const struct g12_mods *md, uint32_t w[3]) {
    const struct ds_def *def = NULL;
    for (size_t i = 0; i < sizeof(gfx12_ds_defs) / sizeof(*gfx12_ds_defs); ++i)
        if (!strcmp(m, gfx12_ds_defs[i].name)) { def = &gfx12_ds_defs[i]; break; }
    if (!def) return 0;
    if (n != def->nroles) return g12_rej("wrong operand count for DS");
    uint32_t vdst = 0, addr = 0, d0 = 0, d1 = 0;
    for (int i = 0; i < def->nroles; ++i) {
        if (!g12_is_vgpr(&o[i])) return g12_rej("DS operands must be VGPR");
        switch (def->roles[i]) {
        case 1: vdst = o[i].value; break;
        case 2: addr = o[i].value; break;
        case 3: d0 = o[i].value; break;
        case 4: d1 = o[i].value; break;
        default: break;
        }
    }
    if (def->two_offsets) {
        if (md->offset_set) return g12_rej("two-address DS forms take offset0/offset1");
    } else {
        if (md->off01_set) return g12_rej("offset0/offset1 need two-address DS form");
        if (md->offset < 0 || md->offset > 0xFFFF) return g12_range("DS offset out of range");
    }
    uint32_t off16 = def->two_offsets
                         ? ((md->offset0 & 0xFFu) | ((md->offset1 & 0xFFu) << 8))
                         : ((uint32_t)md->offset & 0xFFFFu);
    /* GFX12 DS layout is identical to GFX11: 0x36<<26 | op<<18 | gds<<17 | off16. */
    w[0] = (0x36u << 26) | ((uint32_t)def->op << 18) | ((md->gds ? 1u : 0u) << 17) | off16;
    w[1] = (addr & 0xFFu) | ((d0 & 0xFFu) << 8) | ((d1 & 0xFFu) << 16) | ((vdst & 0xFFu) << 24);
    return 2;
}

static int g12_encode_line(const char *text, uint32_t words[3]) {
    char line[G12_MAX_LINE];
    g12_err = NULL;
    if (strlen(text) >= sizeof(line)) { g12_err = "line too long"; return -E2BIG; }
    snprintf(line, sizeof(line), "%s", text);
    char *p = line;
    while (*p == ' ' || *p == '\t') ++p;

    char mnem[64];
    size_t mn = 0;
    while (*p && *p != ' ' && *p != '\t' && mn + 1 < sizeof(mnem)) mnem[mn++] = *p++;
    mnem[mn] = 0;
    if (!mn) return g12_rej("missing mnemonic");

    struct g12_mods md;
    int mr = g12_extract_mods(p, &md);
    if (mr) return mr;

    struct g12_op ops[G12_MAX_OPS];
    int nops = 0;
    const char *q = p;
    while (nops < G12_MAX_OPS) {
        char tok[192];
        const char *save = q;
        if (g12_next_tok(&q, tok, sizeof(tok))) { q = save; break; }
        int pr = g12_parse_op(tok, &ops[nops]);
        if (pr) return pr;
        ++nops;
    }

    words[0] = words[1] = words[2] = 0;
    int r;
    size_t mlen = strlen(mnem);
    if (md.dpp_set || (mlen > 4 && !strcmp(mnem + mlen - 4, "_dpp")))
        return g12_enc_dpp(mnem, ops, nops, &md, words);

    int valu_mods = md.clamp || md.omod_set || md.op_sel_set || md.op_sel_hi_set ||
                    md.neg_lo_set || md.neg_hi_set;
    for (int i = 0; i < nops; ++i) valu_mods |= ops[i].neg || ops[i].abs;
    if (valu_mods) {
        if ((r = g12_enc_vop3(mnem, ops, nops, &md, words))) return r;
        if ((r = g12_enc_vop3p(mnem, ops, nops, &md, words))) return r;
        return g12_rej("modifiers need a VOP3 (_e64) or VOP3P instruction");
    }

    if ((r = g12_enc_sopp(mnem, ops, nops, words))) return r;
    if ((r = g12_enc_sop1(mnem, ops, nops, words))) return r;
    if ((r = g12_enc_sop2(mnem, ops, nops, words))) return r;
    if ((r = g12_enc_sopc(mnem, ops, nops, words))) return r;
    if ((r = g12_enc_sopk(mnem, ops, nops, words))) return r;
    if ((r = g12_enc_vop1(mnem, ops, nops, words))) return r;
    if ((r = g12_enc_vop2(mnem, ops, nops, words))) return r;
    if ((r = g12_enc_vopc(mnem, ops, nops, words))) return r;
    if ((r = g12_enc_vop3(mnem, ops, nops, &md, words))) return r;
    if ((r = g12_enc_vop3p(mnem, ops, nops, &md, words))) return r;
    if ((r = g12_enc_smem(mnem, ops, nops, &md, words))) return r;
    if ((r = g12_enc_flat(mnem, ops, nops, &md, words))) return r;
    if ((r = g12_enc_ds(mnem, ops, nops, &md, words))) return r;
    g12_err = "unknown GFX12 mnemonic";
    return -ENOSYS;
}

static int g12_bare_valu(const char *m, size_t n) {
    static const char *const sfx[] = { "_e32", "_e64", "_dpp", "_sdwa" };
    if (n < 3 || strncmp(m, "v_", 2)) return 0;
    for (size_t i = 0; i < sizeof(sfx) / sizeof(*sfx); ++i) {
        size_t sl = strlen(sfx[i]);
        if (n > sl && !strncmp(m + n - sl, sfx[i], sl)) return 0;
    }
    return 1;
}

int kiln_asm_encode_gfx12(const char *text, uint32_t words[3]) {
    int r = g12_encode_line(text, words);
    if (r > 0) return r;
    const char *m = text;
    while (*m == ' ' || *m == '\t') ++m;
    size_t mn = strcspn(m, " \t");
    if (!g12_bare_valu(m, mn) || strlen(text) + 4 >= G12_MAX_LINE) return r;
    const char *first = g12_err;
    const char *best = NULL;
    int err = r;
    static const char *const forms[] = { "_e32", "_e64" };
    for (size_t i = 0; i < 2; ++i) {
        char line[G12_MAX_LINE];
        snprintf(line, sizeof(line), "%.*s%s%s", (int)(m - text + mn), text, forms[i], m + mn);
        int s = g12_encode_line(line, words);
        if (s > 0) return s;
        if (s != -ENOSYS) { err = s; best = g12_err; }
    }
    g12_err = best ? best : first;
    return best ? err : r;
}
