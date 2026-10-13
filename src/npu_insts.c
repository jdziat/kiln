/* SPDX-License-Identifier: MIT */
/* Runtime-sequence IR -> NPU instruction stream. The word layout is a direct
 * port of MLIR-AIE's lib/Targets/AIETargetNPU.cpp. */
#include "amdoss/npu_insts.h"

#include <errno.h>
#include <stdarg.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* XAie_TxnOpcode values from aie-rt's xaie_txn.h. */
enum {
    OP_WRITE = 0,
    OP_BLOCKWRITE = 1,
    OP_MASKWRITE = 3,
    OP_PREEMPT = 6,
    OP_LOADPDI = 8,
    OP_TCT = 128,
    OP_DDR_PATCH = 129,
};

#define COLUMN_SHIFT 25
#define ROW_SHIFT 20
#define ADDR_MASK 0xfffffu

static _Thread_local char last_error[256];
const char *amdoss_npu_insts_last_error(void) { return last_error; }

static int fail(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last_error, sizeof last_error, fmt, ap);
    va_end(ap);
    return -EINVAL;
}

/* ------------------------------------------------------------------ */
/* Output words. */

struct words { uint32_t *v; size_t n, cap; };

static uint32_t *words_tail(struct words *w, size_t extra) {
    if (extra > SIZE_MAX / sizeof(uint32_t) - w->n) return NULL;
    if (w->n + extra > w->cap) {
        size_t cap = w->cap ? w->cap : 64;
        while (cap < w->n + extra) cap *= 2;
        uint32_t *grown = realloc(w->v, cap * sizeof *grown);
        if (!grown) return NULL;
        w->v = grown;
        w->cap = cap;
    }
    uint32_t *tail = w->v + w->n;
    memset(tail, 0, extra * sizeof *tail);
    w->n += extra;
    return tail;
}

/* ------------------------------------------------------------------ */
/* Target models: the header carries the array geometry. */

struct target { const char *name; uint8_t dev_gen, rows, columns, memtile_rows; };

static const struct target targets[] = {
    {"npu1", 3, 6, 4, 1},      {"npu1_1col", 3, 6, 1, 1}, {"npu1_2col", 3, 6, 2, 1},
    {"npu1_3col", 3, 6, 3, 1}, {"npu2", 4, 6, 8, 1},      {"npu2_1col", 4, 6, 1, 1},
    {"npu2_2col", 4, 6, 2, 1}, {"npu2_3col", 4, 6, 3, 1}, {"npu2_4col", 4, 6, 4, 1},
    {"npu2_5col", 4, 6, 5, 1}, {"npu2_6col", 4, 6, 6, 1}, {"npu2_7col", 4, 6, 7, 1},
};

/* ------------------------------------------------------------------ */
/* Text scanning. */

static const char *skip_ws(const char *p, const char *end) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r')) ++p;
    return p;
}

static int is_ident(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '_' || c == '.' || c == '$';
}

static int has_prefix(const char *p, const char *end, const char *prefix) {
    size_t n = strlen(prefix);
    return (size_t)(end - p) >= n && !memcmp(p, prefix, n) &&
           (size_t)(end - p) > n && !is_ident(p[n]);
}

/* Parse a possibly negative decimal integer at p. */
static int parse_int(const char **pp, const char *end, long long *out) {
    const char *p = skip_ws(*pp, end);
    int neg = 0;
    if (p < end && *p == '-') { neg = 1; ++p; }
    if (p >= end || *p < '0' || *p > '9') return -1;
    unsigned long long v = 0;
    while (p < end && *p >= '0' && *p <= '9') {
        if (v > (ULLONG_MAX - 9) / 10) return -1;
        v = v * 10 + (unsigned)(*p - '0');
        ++p;
    }
    *out = neg ? -(long long)v : (long long)v;
    *pp = p;
    return 0;
}

/* Find "name = <int>" in the attribute block of the line [line,end). The name
 * must stand alone, so "addr" does not match inside "address". */
static int attr_int(const char *line, const char *end, const char *name, long long *out) {
    size_t n = strlen(name);
    for (const char *p = line; p + n < end; ++p) {
        if (memcmp(p, name, n) || (p > line && is_ident(p[-1]))) continue;
        const char *q = skip_ws(p + n, end);
        if (q >= end || *q != '=') continue;
        ++q;
        return parse_int(&q, end, out);
    }
    return -1;
}

/* True when the attribute block names "name =" at all, whatever its value. */
static int has_attr(const char *line, const char *end, const char *name) {
    size_t n = strlen(name);
    for (const char *p = line; p + n < end; ++p) {
        if (memcmp(p, name, n) || (p > line && is_ident(p[-1]))) continue;
        const char *q = skip_ws(p + n, end);
        if (q < end && *q == '=') return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* memref.global constants: the payload of each blockwrite. */

struct global {
    char name[64];
    uint32_t *data;
    size_t n;
};

struct ssa { char name[32]; const struct global *global; };

#define MAX_SSA 4096

struct ctx {
    struct global *globals;
    size_t n_globals, cap_globals;
    struct ssa *ssa;
    size_t n_ssa;
};

static void free_ctx(struct ctx *c) {
    for (size_t i = 0; i < c->n_globals; ++i) free(c->globals[i].data);
    free(c->globals);
    free(c->ssa);
}

static const struct global *find_global(const struct ctx *c, const char *name, size_t len) {
    for (size_t i = 0; i < c->n_globals; ++i)
        if (strlen(c->globals[i].name) == len && !memcmp(c->globals[i].name, name, len))
            return &c->globals[i];
    return NULL;
}

/* Parse "@name : memref<NxT> = dense<...>" after "memref.global". */
static int parse_global(struct ctx *c, const char *p, const char *end) {
    const char *at = memchr(p, '@', (size_t)(end - p));
    if (!at) return fail("memref.global without a symbol");
    const char *s = at + 1, *q = s;
    while (q < end && is_ident(*q)) ++q;
    if ((size_t)(q - s) >= sizeof c->globals->name) return fail("memref.global name too long");
    const char *ty = strstr(q, "memref<");
    if (!ty || ty >= end) return fail("memref.global has no memref type");
    ty += 7;
    long long count;
    if (parse_int(&ty, end, &count) || count < 0 || count > (1 << 24) || *ty != 'x')
        return fail("memref.global has an unsupported shape");
    ++ty;
    if (strncmp(ty, "i32", 3) && strncmp(ty, "ui32", 4) && strncmp(ty, "si32", 4))
        return fail("memref.global element type is not 32 bits wide");
    const char *dense = strstr(ty, "dense<");
    if (!dense || dense >= end) return fail("memref.global has no dense initializer");
    dense += 6;
    uint32_t *data = calloc((size_t)count ? (size_t)count : 1, sizeof *data);
    if (!data) return -ENOMEM;
    size_t n = 0;
    if (*dense == '[') {
        ++dense;
        for (;;) {
            long long v;
            if (parse_int(&dense, end, &v) || n >= (size_t)count) { free(data); return fail("memref.global list does not match its shape"); }
            data[n++] = (uint32_t)v;
            dense = skip_ws(dense, end);
            if (*dense == ',') { ++dense; continue; }
            if (*dense == ']') break;
            free(data);
            return fail("memref.global list is malformed");
        }
        if (n != (size_t)count) { free(data); return fail("memref.global list does not match its shape"); }
    } else {
        long long v;
        if (parse_int(&dense, end, &v)) { free(data); return fail("memref.global initializer is not an integer list"); }
        for (n = 0; n < (size_t)count; ++n) data[n] = (uint32_t)v;
    }
    if (c->n_globals == c->cap_globals) {
        size_t cap = c->cap_globals ? c->cap_globals * 2 : 8;
        struct global *grown = realloc(c->globals, cap * sizeof *grown);
        if (!grown) { free(data); return -ENOMEM; }
        c->globals = grown;
        c->cap_globals = cap;
    }
    struct global *g = &c->globals[c->n_globals++];
    memcpy(g->name, s, (size_t)(q - s));
    g->name[q - s] = 0;
    g->data = data;
    g->n = (size_t)count;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Operations. */

/* The address operand, with the column and row folded in when both are given. */
static int absolute_address(const char *line, const char *end, uint32_t *addr, int *has_tile,
                            uint32_t *col, uint32_t *row) {
    long long a, c, r;
    if (attr_int(line, end, "address", &a) || a < 0 || a > 0xffffffffll)
        return fail("operation has no valid address");
    if (has_attr(line, end, "buffer"))
        return fail("a symbolic buffer address cannot be translated");
    *has_tile = !attr_int(line, end, "column", &c) && !attr_int(line, end, "row", &r);
    *addr = (uint32_t)a;
    if (*has_tile) {
        *col = (uint32_t)c & 0xff;
        *row = (uint32_t)r & 0xff;
        *addr = (*col << COLUMN_SHIFT) | (*row << ROW_SHIFT) | (*addr & ADDR_MASK);
    }
    return 0;
}

static int need(const char *line, const char *end, const char *name, uint32_t *out) {
    long long v;
    if (attr_int(line, end, name, &v)) return fail("operation has no %s attribute", name);
    *out = (uint32_t)v;
    return 0;
}

static int op_write32(struct words *w, const char *line, const char *end, int masked) {
    uint32_t addr, mask = 0, value = 0, col, row;
    int tile;
    int rc = absolute_address(line, end, &addr, &tile, &col, &row);
    if (rc) return rc;
    if (need(line, end, "value", &value) || (masked && need(line, end, "mask", &mask)))
        return -EINVAL;
    uint32_t *t = words_tail(w, masked ? 7 : 6);
    if (!t) return -ENOMEM;
    t[0] = masked ? OP_MASKWRITE : OP_WRITE;
    t[2] = addr;
    t[4] = value;
    if (masked) t[5] = mask;
    t[masked ? 6 : 5] = (uint32_t)((masked ? 7 : 6) * sizeof *t);
    return 0;
}

static int op_blockwrite(struct words *w, struct ctx *c, const char *line, const char *end) {
    uint32_t addr, col, row;
    int tile;
    int rc = absolute_address(line, end, &addr, &tile, &col, &row);
    if (rc) return rc;
    const char *p = skip_ws(line + strlen("aiex.npu.blockwrite"), end);
    if (*p != '(' || p[1] != '%') return fail("blockwrite has no data operand");
    const char *s = ++p;
    while (p < end && (is_ident(*p) || *p == '%')) ++p;
    const struct global *g = NULL;
    for (size_t i = 0; i < c->n_ssa; ++i)
        if (strlen(c->ssa[i].name) == (size_t)(p - s) && !memcmp(c->ssa[i].name, s, (size_t)(p - s)))
            g = c->ssa[i].global;
    if (!g) return fail("blockwrite data is not a memref.get_global");
    uint32_t *t = words_tail(w, g->n + 4);
    if (!t) return -ENOMEM;
    t[0] = OP_BLOCKWRITE;
    if (tile) t[1] = (col & 0xff) | ((row & 0xff) << 8);
    t[2] = addr;
    t[3] = (uint32_t)((g->n + 4) * sizeof *t);
    memcpy(t + 4, g->data, g->n * sizeof *t);
    return 0;
}

static int op_address_patch(struct words *w, const char *line, const char *end) {
    uint32_t addr = 0, arg_idx = 0, arg_plus = 0;
    if (need(line, end, "addr", &addr) || need(line, end, "arg_idx", &arg_idx) ||
        need(line, end, "arg_plus", &arg_plus))
        return -EINVAL;
    uint32_t *t = words_tail(w, 12);
    if (!t) return -ENOMEM;
    t[0] = OP_DDR_PATCH;
    t[1] = 12 * sizeof *t;
    t[6] = addr;
    t[8] = arg_idx;
    t[10] = arg_plus;
    return 0;
}

static int op_sync(struct words *w, const char *line, const char *end) {
    uint32_t dir = 0, row = 0, col = 0, row_num = 0, col_num = 0, channel = 0;
    if (need(line, end, "direction", &dir) || need(line, end, "row", &row) ||
        need(line, end, "column", &col) || need(line, end, "row_num", &row_num) ||
        need(line, end, "column_num", &col_num) || need(line, end, "channel", &channel))
        return -EINVAL;
    uint32_t *t = words_tail(w, 4);
    if (!t) return -ENOMEM;
    t[0] = OP_TCT;
    t[1] = 4 * sizeof *t;
    t[2] = (dir & 0xff) | ((row & 0xff) << 8) | ((col & 0xff) << 16);
    t[3] = ((row_num & 0xff) << 8) | ((col_num & 0xff) << 16) | ((channel & 0xff) << 24);
    return 0;
}

static int op_load_pdi(struct words *w, const char *line, const char *end) {
    uint32_t id = 0;
    long long size, addr;
    if (need(line, end, "id", &id)) return -EINVAL;
    uint32_t *t = words_tail(w, 4);
    if (!t) return -ENOMEM;
    t[0] = OP_LOADPDI | (id << 16);
    if (!attr_int(line, end, "size", &size)) t[1] = (uint32_t)size;
    if (!attr_int(line, end, "address", &addr)) {
        t[2] = (uint32_t)addr;
        t[3] = (uint32_t)((unsigned long long)addr >> 32);
    }
    return 0;
}

static int op_preempt(struct words *w, const char *line, const char *end) {
    uint32_t level = 0;
    if (need(line, end, "level", &level)) return -EINVAL;
    uint32_t *t = words_tail(w, 1);
    if (!t) return -ENOMEM;
    t[0] = OP_PREEMPT | (level << 8);
    return 0;
}

/* "%name = memref.get_global @sym : ..." binds an SSA name to a constant. */
static int bind_get_global(struct ctx *c, const char *line, const char *end) {
    const char *eq = memchr(line, '=', (size_t)(end - line));
    const char *at = memchr(line, '@', (size_t)(end - line));
    if (!eq || !at) return fail("malformed memref.get_global");
    const char *s = at + 1, *q = s;
    while (q < end && is_ident(*q)) ++q;
    const struct global *g = find_global(c, s, (size_t)(q - s));
    if (!g) return fail("memref.get_global names an unknown global");
    size_t len = (size_t)(eq - line);
    while (len && (line[len - 1] == ' ' || line[len - 1] == '\t')) --len;
    if (len == 0 || len >= sizeof c->ssa->name || c->n_ssa == MAX_SSA)
        return fail("memref.get_global result name is unusable");
    if (!c->ssa && !(c->ssa = calloc(MAX_SSA, sizeof *c->ssa))) return -ENOMEM;
    memcpy(c->ssa[c->n_ssa].name, line, len);
    c->ssa[c->n_ssa].name[len] = 0;
    c->ssa[c->n_ssa++].global = g;
    return 0;
}

/* ------------------------------------------------------------------ */
/* The module walk. */

static const struct target *find_target(const char *text, size_t size) {
    const char *dev = strstr(text, "aie.device(");
    if (!dev || dev >= text + size) return NULL;
    dev += strlen("aie.device(");
    const char *q = dev;
    while (q < text + size && is_ident(*q)) ++q;
    for (size_t i = 0; i < sizeof targets / sizeof *targets; ++i)
        if (strlen(targets[i].name) == (size_t)(q - dev) && !memcmp(targets[i].name, dev, (size_t)(q - dev)))
            return &targets[i];
    return NULL;
}

/* Handle one line of a runtime sequence body. */
static int lower_line(struct words *w, struct ctx *c, const char *line, const char *end,
                      uint32_t *count) {
    if (line == end || *line == '}' || has_prefix(line, end, "aie.end") ||
        has_prefix(line, end, "return"))
        return 0;
    int rc;
    if (*line == '%') {
        const char *eq = memchr(line, '=', (size_t)(end - line));
        const char *op = eq ? skip_ws(eq + 1, end) : NULL;
        if (op && has_prefix(op, end, "memref.get_global")) return bind_get_global(c, line, end);
        return fail("unsupported value in runtime sequence: %.*s", (int)(end - line > 40 ? 40 : end - line), line);
    }
    if (has_prefix(line, end, "aiex.npu.write32")) rc = op_write32(w, line, end, 0);
    else if (has_prefix(line, end, "aiex.npu.maskwrite32")) rc = op_write32(w, line, end, 1);
    else if (has_prefix(line, end, "aiex.npu.blockwrite")) rc = op_blockwrite(w, c, line, end);
    else if (has_prefix(line, end, "aiex.npu.address_patch")) rc = op_address_patch(w, line, end);
    else if (has_prefix(line, end, "aiex.npu.sync")) rc = op_sync(w, line, end);
    else if (has_prefix(line, end, "aiex.npu.load_pdi")) rc = op_load_pdi(w, line, end);
    else if (has_prefix(line, end, "aiex.npu.preempt")) rc = op_preempt(w, line, end);
    else return fail("unsupported runtime sequence op: %.*s", (int)(end - line > 40 ? 40 : end - line), line);
    if (!rc) ++*count;
    return rc;
}

static int sequence_matches(const char *line, const char *end, const char *want) {
    const char *p = line + strlen("aie.runtime_sequence");
    p = skip_ws(p, end);
    char name[64] = "";
    if (*p == '@') {
        const char *s = ++p;
        while (p < end && is_ident(*p)) ++p;
        if ((size_t)(p - s) < sizeof name) { memcpy(name, s, (size_t)(p - s)); name[p - s] = 0; }
    }
    return want ? !strcmp(name, want) : 1;
}

static int generate_terminated(const char *mlir, size_t size, const char *sequence,
                               void **out, size_t *out_size);

/* The scanners use strstr, so the text must end in a NUL whatever the caller
 * passes. */
int amdoss_npu_insts_generate(const char *input, size_t size, const char *sequence,
                              void **out, size_t *out_size) {
    if (out) *out = NULL;
    if (out_size) *out_size = 0;
    last_error[0] = 0;
    if (!out || !out_size || !input) return -EINVAL;
    char *text = malloc(size + 1);
    if (!text) return -ENOMEM;
    memcpy(text, input, size);
    text[size] = 0;
    int rc = generate_terminated(text, size, sequence, out, out_size);
    free(text);
    return rc;
}

static int generate_terminated(const char *mlir, size_t size, const char *sequence,
                              void **out, size_t *out_size) {
    const struct target *tm = find_target(mlir, size);
    if (!tm) return fail("no supported aie.device in the input");
    struct ctx c = {0};
    struct words w = {0};
    uint32_t *head = words_tail(&w, 4);
    if (!head) return -ENOMEM;
    int rc = 0;
    const char *end = mlir + size;

    for (const char *p = mlir; !rc && p < end;) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        const char *le = nl ? nl : end;
        const char *s = skip_ws(p, le);
        if (has_prefix(s, le, "memref.global")) rc = parse_global(&c, s, le);
        p = nl ? nl + 1 : end;
    }

    uint32_t count = 0;
    int found = 0;
    int depth = 0;
    for (const char *p = mlir; !rc && p < end;) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        const char *le = nl ? nl : end;
        const char *cm = memchr(p, '/', (size_t)(le - p));
        const char *code_end = le;
        if (cm && cm + 1 < le && cm[1] == '/') code_end = cm;
        const char *s = skip_ws(p, code_end);
        while (code_end > s && (code_end[-1] == ' ' || code_end[-1] == '\t' || code_end[-1] == '\r')) --code_end;
        if (!found && has_prefix(s, code_end, "aie.runtime_sequence") && sequence_matches(s, code_end, sequence)) {
            found = 1;
            depth = 0;
            for (const char *q = s; q < code_end; ++q) depth += (*q == '{') - (*q == '}');
        } else if (found == 1) {
            rc = lower_line(&w, &c, s, code_end, &count);
            for (const char *q = s; !rc && q < code_end; ++q) depth += (*q == '{') - (*q == '}');
            if (!rc && depth <= 0) found = 2;
        }
        p = nl ? nl + 1 : end;
    }
    if (!rc && !found) rc = fail("no runtime sequence%s%s in the input", sequence ? " named " : "", sequence ? sequence : "");
    if (!rc && found == 1) rc = fail("the runtime sequence is not closed");
    if (!rc) {
        head = w.v;
        head[0] = ((uint32_t)tm->rows << 24) | ((uint32_t)tm->dev_gen << 16) | (1u << 8);
        head[1] = ((uint32_t)tm->memtile_rows << 8) | tm->columns;
        head[2] = count;
        if (w.n > UINT32_MAX / sizeof *w.v) rc = fail("instruction stream exceeds 4 GiB");
        else head[3] = (uint32_t)(w.n * sizeof *w.v);
    }
    if (!rc) {
        *out = w.v;
        *out_size = w.n * sizeof *w.v;
    } else {
        free(w.v);
    }
    free_ctx(&c);
    return rc;
}
