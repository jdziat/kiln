/* SPDX-License-Identifier: MIT */
#include "npu_placed.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct parser {
    const char *text;
    size_t size, at, start, length;
    char *error;
    size_t error_size;
    int failed;
};

static int fail(struct parser *p, const char *fmt, ...) {
    if (!p->failed && p->error_size) {
        int n = snprintf(p->error, p->error_size, "byte %zu: ", p->start);
        if (n >= 0 && (size_t)n < p->error_size) {
            va_list ap;
            va_start(ap, fmt);
            vsnprintf(p->error + n, p->error_size - (size_t)n, fmt, ap);
            va_end(ap);
        }
    }
    p->failed = 1;
    return -EINVAL;
}

static int name_char(unsigned char c) {
    return isalnum(c) || c == '_' || c == '.' || c == '$' || c == '-';
}

static void next(struct parser *p) {
    while (p->at < p->size) {
        unsigned char c = (unsigned char)p->text[p->at];
        if (isspace(c)) { ++p->at; continue; }
        if (c == '/' && p->at + 1 < p->size && p->text[p->at + 1] == '/') {
            while (p->at < p->size && p->text[p->at] != '\n') ++p->at;
            continue;
        }
        break;
    }
    p->start = p->at;
    if (p->at == p->size) { p->length = 0; return; }
    unsigned char c = (unsigned char)p->text[p->at++];
    if (c == '"') {
        int closed = 0;
        while (p->at < p->size) {
            char ch = p->text[p->at++];
            if (ch == '"') { closed = 1; break; }
            if (ch == '\\' && p->at < p->size) ++p->at;
        }
        if (!closed) fail(p, "unterminated string");
    } else if (c == '%' || c == '@' || isalpha(c) || c == '_') {
        while (p->at < p->size && name_char((unsigned char)p->text[p->at])) ++p->at;
    } else if (isdigit(c)) {
        while (p->at < p->size && isdigit((unsigned char)p->text[p->at])) ++p->at;
    }
    p->length = p->at - p->start;
}

static int is(struct parser *p, const char *s) {
    return p->length == strlen(s) && !memcmp(p->text + p->start, s, p->length);
}

static int take(struct parser *p, const char *s) {
    if (p->failed) return -EINVAL;
    if (!is(p, s)) return fail(p, "expected '%s'", s);
    next(p);
    return p->failed ? -EINVAL : 0;
}

static int symbol(struct parser *p, char prefix, char *out, size_t cap) {
    if (p->length < 2 || p->text[p->start] != prefix || p->length > cap)
        return fail(p, "expected %c symbol of at most %zu bytes", prefix, cap - 1);
    memcpy(out, p->text + p->start + 1, p->length - 1);
    out[p->length - 1] = 0;
    next(p);
    return 0;
}

static int number(struct parser *p, unsigned *out) {
    unsigned n = 0;
    if (!p->length) return fail(p, "expected unsigned integer");
    for (size_t i = 0; i < p->length; ++i) {
        unsigned digit = (unsigned char)p->text[p->start + i] - '0';
        if (digit > 9 || n > (UINT32_MAX - digit) / 10)
            return fail(p, "invalid or overflowing unsigned integer");
        n = n * 10 + digit;
    }
    *out = n;
    next(p);
    return 0;
}

static int tile_ref(struct parser *p, struct npu_placed *d, unsigned *index) {
    char name[NPU_PLACED_NAME];
    if (symbol(p, '%', name, sizeof name)) return -EINVAL;
    for (size_t i = 0; i < d->tile_count; ++i)
        if (!strcmp(name, d->tiles[i].name)) { *index = (unsigned)i; return 0; }
    return fail(p, "unknown tile %%%s", name);
}

static int fifo_ref(struct parser *p, struct npu_placed *d, unsigned *index) {
    char name[NPU_PLACED_NAME];
    if (symbol(p, '@', name, sizeof name)) return -EINVAL;
    for (size_t i = 0; i < d->fifo_count; ++i)
        if (!strcmp(name, d->fifos[i].name)) { *index = (unsigned)i; return 0; }
    return fail(p, "unknown FIFO @%s", name);
}

static int fifo(struct parser *p, struct npu_placed *d) {
    if (d->fifo_count == NPU_PLACED_FIFOS) return fail(p, "too many FIFOs");
    struct npu_placed_fifo *f = &d->fifos[d->fifo_count];
    if (take(p, "aie.objectfifo") || symbol(p, '@', f->name, sizeof f->name) ||
        take(p, "(") || tile_ref(p, d, &f->producer) || take(p, ",") ||
        take(p, "{") || tile_ref(p, d, &f->consumer) || take(p, "}") ||
        take(p, ",") || number(p, &f->depth) || take(p, ":") || take(p, "i32") ||
        take(p, ")") || take(p, ":") || take(p, "!") || take(p, "aie.objectfifo") ||
        take(p, "<") || take(p, "memref") || take(p, "<") || number(p, &f->elements))
        return -EINVAL;
    /* The lexer deliberately keeps xi32 together, so ranks/dynamic shapes
     * cannot be silently interpreted as a flat vector. */
    if (is(p, "xi8")) { f->bits = 8; strcpy(f->type, "i8"); }
    else if (is(p, "xi16")) { f->bits = 16; strcpy(f->type, "i16"); }
    else if (is(p, "xi32")) { f->bits = 32; strcpy(f->type, "i32"); }
    else if (is(p, "xf32")) { f->bits = 32; strcpy(f->type, "f32"); }
    else if (is(p, "xbf16")) { f->bits = 16; strcpy(f->type, "bf16"); }
    else return fail(p, "unsupported FIFO element type or shape");
    next(p);
    if (take(p, ">") || take(p, ">")) return -EINVAL;
    if (!f->depth || f->depth > 48 || !f->elements ||
        f->elements > UINT32_MAX / (f->bits / 8))
        return fail(p, "FIFO depth or allocation size out of range");
    if (f->producer == f->consumer) return fail(p, "same-tile FIFO unsupported");
    for (size_t i = 0; i < d->fifo_count; ++i)
        if (!strcmp(d->fifos[i].name, f->name)) return fail(p, "duplicate FIFO name");
    ++d->fifo_count;
    return 0;
}

static int link_fifo(struct parser *p, struct npu_placed *d) {
    if (d->link_count == NPU_PLACED_LINKS) return fail(p, "too many links");
    struct npu_placed_link *l = &d->links[d->link_count];
    if (take(p, "aie.objectfifo.link") || take(p, "[") || fifo_ref(p, d, &l->input) ||
        take(p, "]") || take(p, "-") || take(p, ">") || take(p, "[") ||
        fifo_ref(p, d, &l->output) || take(p, "]") || take(p, "(") ||
        take(p, "[") || take(p, "]") || take(p, "[") || take(p, "0") ||
        take(p, "]") || take(p, ")")) return -EINVAL;
    struct npu_placed_fifo *in = &d->fifos[l->input], *out = &d->fifos[l->output];
    if (in->consumer != out->producer || d->tiles[in->consumer].row != 1 ||
        strcmp(in->type, out->type) || l->input == l->output)
        return fail(p, "link requires matching types and a shared memtile");
    for (size_t i = 0; i < d->link_count; ++i)
        if (l->input == d->links[i].input || l->input == d->links[i].output ||
            l->output == d->links[i].input || l->output == d->links[i].output)
            return fail(p, "FIFO participates in multiple links");
    ++d->link_count;
    return 0;
}

static int assigned_op(struct parser *p, struct npu_placed *d) {
    char name[NPU_PLACED_NAME];
    if (symbol(p, '%', name, sizeof name) || take(p, "=")) return -EINVAL;
    if (is(p, "aie.core")) {
        unsigned t = 0;
        if (take(p, "aie.core") || take(p, "(") || tile_ref(p, d, &t) ||
            take(p, ")") || take(p, "{") || take(p, "aie.end") || take(p, "}"))
            return -EINVAL;
        if (d->tiles[t].row < 2 || d->tiles[t].core) return fail(p, "invalid or duplicate core");
        int cores = 0;
        for (size_t i = 0; i < d->tile_count; ++i) cores += d->tiles[i].core != 0;
        d->tiles[t].core = cores + 1;
        return 0;
    }
    if (d->tile_count == NPU_PLACED_TILES) return fail(p, "too many tiles");
    struct npu_placed_tile *t = &d->tiles[d->tile_count];
    strcpy(t->name, name);
    if (take(p, "aie.tile") || take(p, "(") || number(p, &t->col) ||
        take(p, ",") || number(p, &t->row) || take(p, ")")) return -EINVAL;
    if (t->col >= d->columns || t->row >= 6) return fail(p, "tile outside device");
    for (size_t i = 0; i < d->tile_count; ++i)
        if (!strcmp(t->name, d->tiles[i].name) ||
            (t->col == d->tiles[i].col && t->row == d->tiles[i].row))
            return fail(p, "duplicate tile name or coordinates");
    ++d->tile_count;
    return 0;
}

static int runtime(struct parser *p, struct npu_placed *d) {
    if (d->runtime_size) return fail(p, "multiple runtime sequences unsupported");
    d->runtime_offset = p->start;
    next(p);
    if (take(p, "(")) return -EINVAL;
    /* Header tokens cannot contain a region. */
    while (p->length && !is(p, ")") && !is(p, "{") && !is(p, "}")) next(p);
    if (take(p, ")") || !is(p, "{")) return fail(p, "invalid runtime sequence header");
    unsigned depth = 0;
    do {
        if (is(p, "{")) ++depth;
        if (is(p, "}")) --depth;
        if (!depth) {
            d->runtime_size = p->at - d->runtime_offset;
            next(p);
            return 0;
        }
        next(p);
    } while (p->length && !p->failed);
    return fail(p, "unterminated runtime sequence");
}

int npu_placed_parse(const char *text, size_t size, struct npu_placed **out,
                      char *diagnostic, size_t diagnostic_size) {
    if (out) *out = NULL;
    if (diagnostic && diagnostic_size) diagnostic[0] = 0;
    if (!out || !text || (!diagnostic && diagnostic_size)) return -EINVAL;
    struct parser p = {.text = text, .size = size, .error = diagnostic,
                       .error_size = diagnostic_size};
    struct npu_placed *d = calloc(1, sizeof(*d));
    if (!d) return -ENOMEM;
    next(&p);
    if (memchr(text, 0, size)) { fail(&p, "embedded NUL"); goto bad; }
    if (take(&p, "module") || take(&p, "{") || take(&p, "aie.device") || take(&p, "("))
        goto bad;
    if (is(&p, "npu2")) d->columns = 8;
    else for (unsigned i = 1; i <= 8; ++i) {
        char name[16];
        snprintf(name, sizeof name, "npu2_%ucol", i);
        if (is(&p, name)) { d->columns = i; break; }
    }
    if (!d->columns) { fail(&p, "unsupported device"); goto bad; }
    memcpy(d->device, p.text + p.start, p.length);
    next(&p);
    if (take(&p, ")") || take(&p, "{")) goto bad;
    while (p.length && !is(&p, "}") && !p.failed) {
        int rc;
        if (is(&p, "aie.objectfifo")) rc = fifo(&p, d);
        else if (is(&p, "aie.objectfifo.link")) rc = link_fifo(&p, d);
        else if (is(&p, "aie.runtime_sequence")) rc = runtime(&p, d);
        else if (p.text[p.start] == '%') rc = assigned_op(&p, d);
        else rc = fail(&p, "unsupported placed operation");
        if (rc) goto bad;
    }
    if (take(&p, "}") || take(&p, "}") || p.length || p.failed) {
        fail(&p, "trailing input");
        goto bad;
    }
    *out = d;
    return 0;
bad:
    free(d);
    return -EINVAL;
}
