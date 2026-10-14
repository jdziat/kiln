/* SPDX-License-Identifier: MIT */
#include "amdoss/npu_runtime.h"
#include <ctype.h>
#include <errno.h>
#include <stdint.h>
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

#define LIMIT 256
#define NAME 128
struct tile { char name[NAME]; unsigned col, row, packet, has_packet, used; };
struct allocation { char name[NAME], tile[NAME]; unsigned direction, channel; };
struct argument { char name[NAME], type[16]; unsigned elements, bytes; };
struct task { char name[NAME]; unsigned tile, allocation, bd, token, repeat, started, freed; };
struct output { char *data; size_t size; };
struct runtime {
    struct parser p;
    struct tile tiles[LIMIT];
    struct allocation allocations[LIMIT];
    struct argument args[LIMIT];
    struct task tasks[LIMIT];
    unsigned ntile, nalloc, nargs, ntask;
    struct output globals, body;
    size_t signature_start, signature_end;
    char device[16];
};

static int emit(struct parser *p, struct output *o, const char *fmt, ...) {
    va_list ap, copy;
    va_start(ap, fmt);
    va_copy(copy, ap);
    int n = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (n < 0 || (size_t)n >= SIZE_MAX - o->size) {
        va_end(ap);
        return fail(p, "output size overflow");
    }
    char *s = realloc(o->data, o->size + (size_t)n + 1);
    if (!s) { va_end(ap); return fail(p, "out of memory"); }
    o->data = s;
    vsnprintf(s + o->size, (size_t)n + 1, fmt, ap);
    va_end(ap);
    o->size += (size_t)n;
    return 0;
}

static int memref(struct parser *p, struct argument *a) {
    if (take(p, "memref") || take(p, "<") || number(p, &a->elements)) return -EINVAL;
    if (is(p, "xi8")) a->bytes = 1;
    else if (is(p, "xi16") || is(p, "xbf16")) a->bytes = 2;
    else if (is(p, "xi32") || is(p, "xf32")) a->bytes = 4;
    else return fail(p, "unsupported runtime buffer shape or type");
    memcpy(a->type, p->text + p->start, p->length);
    a->type[p->length] = 0;
    next(p);
    if (!a->elements || a->elements > UINT32_MAX / a->bytes)
        return fail(p, "runtime buffer size out of range");
    return take(p, ">");
}

/* Scan physical declarations independently of their order relative to runtime.
 * Non-runtime core/DMA regions are opaque; they are compiled by other stages. */
static int declarations(struct runtime *r, struct parser *sequence) {
    struct parser *p = &r->p;
    char name[NAME] = "";
    unsigned devices = 0, sequences = 0;
    int depth = 0;
    next(p);
    while (p->length && !p->failed) {
        if (is(p, "aie.device")) {
            if (++devices != 1 || take(p, "aie.device") || take(p, "(")) return fail(p, "expected one NPU2 device");
            if (!(is(p, "npu2") || is(p, "npu2_1col") || is(p, "npu2_2col") ||
                  is(p, "npu2_3col") || is(p, "npu2_4col"))) return fail(p, "unsupported runtime target");
            memcpy(r->device, p->text + p->start, p->length);
            r->device[p->length] = 0;
            next(p);
            if (take(p, ")")) return -EINVAL;
        } else if (is(p, "aie.runtime_sequence")) {
            if (++sequences != 1) return fail(p, "expected one runtime sequence");
            *sequence = *p;
            next(p);
        } else if (p->text[p->start] == '%') {
            if (symbol(p, '%', name, sizeof name)) return -EINVAL;
            if (is(p, "=")) next(p);
            if (!is(p, "aie.tile")) continue;
            if (r->ntile == LIMIT) return fail(p, "too many tiles");
            struct tile *t = &r->tiles[r->ntile++];
            strcpy(t->name, name);
            if (take(p, "aie.tile") || take(p, "(") || number(p, &t->col) ||
                take(p, ",") || number(p, &t->row) || take(p, ")")) return -EINVAL;
            if (t->col >= 8 || t->row >= 6) return fail(p, "tile out of range");
            for (unsigned i = 0; i + 1 < r->ntile; ++i)
                if (!strcmp(t->name, r->tiles[i].name) ||
                    (t->col == r->tiles[i].col && t->row == r->tiles[i].row))
                    return fail(p, "duplicate tile");
            if (is(p, "{")) {
                unsigned type;
                if (take(p, "{") || take(p, "controller_id") || take(p, "=") ||
                    take(p, "#") || take(p, "aie.packet_info") || take(p, "<") ||
                    take(p, "pkt_type") || take(p, "=") || number(p, &type) ||
                    take(p, ",") || take(p, "pkt_id") || take(p, "=") ||
                    number(p, &t->packet) || take(p, ">") || take(p, "}")) return -EINVAL;
                if (type > 7 || t->packet > 31) return fail(p, "invalid controller packet");
                t->has_packet = 1;
            }
        } else if (is(p, "aie.shim_dma_allocation")) {
            if (r->nalloc == LIMIT) return fail(p, "too many shim allocations");
            struct allocation *a = &r->allocations[r->nalloc++];
            if (take(p, "aie.shim_dma_allocation") || symbol(p, '@', a->name, NAME) ||
                take(p, "(") || symbol(p, '%', a->tile, NAME) || take(p, ",")) return -EINVAL;
            if (is(p, "MM2S")) a->direction = 1;
            else if (!is(p, "S2MM")) return fail(p, "invalid DMA direction");
            next(p);
            if (take(p, ",") || number(p, &a->channel) || take(p, ")")) return -EINVAL;
            if (a->channel > 1) return fail(p, "invalid shim DMA channel");
            for (unsigned i = 0; i + 1 < r->nalloc; ++i)
                if (!strcmp(a->name, r->allocations[i].name)) return fail(p, "duplicate shim allocation");
        } else {
            if (is(p, "{")) ++depth;
            if (is(p, "}") && --depth < 0) return fail(p, "unbalanced region");
            next(p);
        }
    }
    if (p->failed) return -EINVAL;
    if (depth || devices != 1 || sequences != 1) return fail(p, "expected balanced device and runtime sequence");
    return 0;
}

static int configure(struct runtime *r) {
    struct parser *p = &r->p;
    if (r->ntask == LIMIT) return fail(p, "too many DMA tasks");
    unsigned index = r->ntask++;
    struct task *t = &r->tasks[index];
    char name[NAME];
    if (symbol(p, '%', t->name, NAME) || take(p, "=") ||
        take(p, "aiex.dma_configure_task_for") || symbol(p, '@', name, NAME)) return -EINVAL;
    for (unsigned i = 0; i < index; ++i)
        if (!strcmp(t->name, r->tasks[i].name)) return fail(p, "duplicate DMA task");
    for (unsigned i = 0; i < r->nargs; ++i)
        if (!strcmp(t->name, r->args[i].name)) return fail(p, "task shadows runtime argument");
    for (t->allocation = 0; t->allocation < r->nalloc; ++t->allocation)
        if (!strcmp(name, r->allocations[t->allocation].name)) break;
    if (t->allocation == r->nalloc) return fail(p, "unknown shim allocation @%s", name);
    struct allocation *a = &r->allocations[t->allocation];
    for (t->tile = 0; t->tile < r->ntile; ++t->tile)
        if (!strcmp(a->tile, r->tiles[t->tile].name)) break;
    if (t->tile == r->ntile || r->tiles[t->tile].row) return fail(p, "allocation must reference shim tile");
    struct tile *tile = &r->tiles[t->tile];
    if (take(p, "{") || take(p, "aie.dma_bd") || take(p, "(") ||
        symbol(p, '%', name, NAME) || take(p, ":")) return -EINVAL;
    unsigned arg;
    for (arg = 0; arg < r->nargs; ++arg) if (!strcmp(name, r->args[arg].name)) break;
    if (arg == r->nargs) return fail(p, "unknown runtime buffer %%%s", name);
    struct argument type = {0};
    unsigned offset, length;
    if (memref(p, &type) || take(p, ",") || number(p, &offset) ||
        take(p, ",") || number(p, &length)) return -EINVAL;
    if (type.elements != r->args[arg].elements || strcmp(type.type, r->args[arg].type))
        return fail(p, "runtime buffer type mismatch");
    if (!length || offset > type.elements || length > type.elements - offset ||
        ((uint64_t)offset * type.bytes) % 4 || ((uint64_t)length * type.bytes) % 4)
        return fail(p, "unaligned or out-of-bounds DMA transfer");
    if (is(p, ",")) {
        unsigned sizes[4], strides[4], nd = 0;
        if (take(p, ",") || take(p, "[")) return -EINVAL;
        while (!is(p, "]")) {
            if (nd == 4) return fail(p, "too many DMA dimensions");
            if (take(p, "<") || take(p, "size") || take(p, "=") || number(p, &sizes[nd]) ||
                take(p, ",") || take(p, "stride") || take(p, "=") || number(p, &strides[nd]) || take(p, ">")) return -EINVAL;
            ++nd;
            if (!is(p, ",")) break;
            next(p);
        }
        if (take(p, "]")) return -EINVAL;
        if (nd) {
            if (sizes[nd-1] != length || strides[nd-1] != 1) return fail(p, "only contiguous linear DMA layouts supported");
            for (unsigned i = 0; i + 1 < nd; ++i)
                if (sizes[i] != 1 || strides[i] != 0) return fail(p, "only contiguous linear DMA layouts supported");
        }
    }
    if (take(p, ")")) return -EINVAL;
    unsigned burst = 0, seen = 0;
    t->bd = 16;
    if (is(p, "{")) {
        next(p);
        while (!is(p, "}")) {
            unsigned bit, *dest;
            if (is(p, "burst_length")) { bit = 1; dest = &burst; }
            else if (is(p, "bd_id")) { bit = 2; dest = &t->bd; }
            else return fail(p, "unsupported DMA BD attribute");
            if (seen & bit) return fail(p, "duplicate DMA BD attribute");
            seen |= bit;
            next(p);
            if (take(p, "=") || number(p, dest) || take(p, ":") || take(p, "i32")) return -EINVAL;
            if (!is(p, ",")) break;
            next(p);
        }
        if (take(p, "}")) return -EINVAL;
    }
    if (take(p, "aie.end") || take(p, "}")) return -EINVAL;
    if (is(p, "{")) {
        next(p);
        unsigned attrs = 0;
        while (!is(p, "}")) {
            unsigned bit = is(p, "issue_token") ? 1 : is(p, "repeat_count") ? 2 : 0;
            if (!bit || (attrs & bit)) return fail(p, "unsupported or duplicate DMA task attribute");
            attrs |= bit;
            next(p);
            if (take(p, "=")) return -EINVAL;
            if (bit == 1) {
                if (!is(p, "true") && !is(p, "false")) return fail(p, "expected boolean issue_token");
                t->token = is(p, "true");
                next(p);
            } else if (number(p, &t->repeat) || take(p, ":") || take(p, "i32")) return -EINVAL;
            if (!is(p, ",")) break;
            next(p);
        }
        if (take(p, "}")) return -EINVAL;
    }
    if (t->repeat > 255) return fail(p, "repeat count exceeds hardware limit");
    if (seen & 2) {
        if (t->bd >= 16 || (tile->used & (1u << t->bd))) return fail(p, "invalid or occupied DMA BD ID");
    } else {
        for (t->bd = 0; t->bd < 16 && (tile->used & (1u << t->bd)); ++t->bd) {}
        if (t->bd == 16) return fail(p, "DMA BD IDs exhausted; await or free tasks before reuse");
    }
    tile->used |= 1u << t->bd;
    unsigned encoding;
    switch (burst) {
    case 64: encoding = 0; break;
    case 128: encoding = 1; break;
    case 256: encoding = 2; break;
    case 0: case 512: encoding = 3; break;
    default: return fail(p, "unsupported NPU2 burst length");
    }
    unsigned address = (tile->col << 25) + 0x1d000 + 32 * t->bd;
    if (emit(p, &r->globals,
             "    memref.global \"private\" constant @bd%u : memref<8xi32> = dense<[%u, %u, 0, 0, %u, 33554432, 0, 33554432]>\n",
             index, length * type.bytes / 4, offset * type.bytes, encoding << 30)) return -EINVAL;
    return emit(p, &r->body,
                "      %%bd%u = memref.get_global @bd%u : memref<8xi32>\n"
                "      aiex.npu.blockwrite(%%bd%u) {address = %u : ui32} : memref<8xi32>\n"
                "      aiex.npu.address_patch {addr = %u : ui32, arg_idx = %u : i32, arg_plus = %u : i32}\n",
                index, index, index, address, address + 4, arg, offset * type.bytes);
}

static int action(struct runtime *r) {
    struct parser *p = &r->p;
    unsigned kind = is(p, "aiex.dma_start_task") ? 1 : is(p, "aiex.dma_await_task") ? 2 :
                    is(p, "aiex.dma_free_task") ? 3 : 0;
    if (!kind) return fail(p, "unsupported runtime operation");
    next(p);
    char name[NAME];
    if (take(p, "(") || symbol(p, '%', name, NAME) || take(p, ")")) return -EINVAL;
    unsigned i;
    for (i = 0; i < r->ntask; ++i) if (!strcmp(name, r->tasks[i].name)) break;
    if (i == r->ntask) return fail(p, "unknown DMA task %%%s", name);
    struct task *t = &r->tasks[i];
    struct tile *tile = &r->tiles[t->tile];
    struct allocation *a = &r->allocations[t->allocation];
    /* MLIR-AIE inserts dma_free_task after every await, releasing the BD ID
     * for later tasks; reusing the awaited task would reuse a released ID. */
    if (t->freed)
        return kind == 3 ? 0 : fail(p, "DMA task was awaited or freed; configure a new task");
    if (kind == 1) {
        if (t->started) return fail(p, "DMA task already started");
        unsigned ctrl = (tile->col << 25) + 0x1d200 + a->channel * 8 + a->direction * 16;
        if (t->token && tile->has_packet &&
            emit(p, &r->body, "      aiex.npu.maskwrite32 {address = %u : ui32, mask = 7936 : ui32, value = %u : ui32}\n",
                 ctrl, tile->packet << 8)) return -EINVAL;
        t->started = 1;
        return emit(p, &r->body, "      aiex.npu.write32 {address = %u : ui32, value = %u : ui32}\n",
                    ctrl + 4, t->bd | (t->repeat << 16) | (t->token << 31));
    }
    if (kind == 2) {
        if (!t->started || !t->token) return fail(p, "await requires a started task issuing a token");
        if (emit(p, &r->body,
                 "      aiex.npu.sync {channel = %u : i32, column = %u : i32, column_num = 1 : i32, direction = %u : i32, row = 0 : i32, row_num = 1 : i32}\n",
                 a->channel, tile->col, a->direction)) return -EINVAL;
    }
    tile->used &= ~(1u << t->bd);
    t->freed = 1;
    return 0;
}

int amdoss_npu_runtime(const char *text, size_t size, char **out, size_t *out_size,
                       char *diagnostic, size_t diagnostic_size) {
    if (out) *out = NULL;
    if (out_size) *out_size = 0;
    if (diagnostic && diagnostic_size) *diagnostic = 0;
    if (!text || !out || !out_size || (diagnostic_size && !diagnostic)) return -EINVAL;
    struct runtime *r = calloc(1, sizeof *r);
    if (!r) return -ENOMEM;
    r->p = (struct parser){.text=text, .size=size, .error=diagnostic, .error_size=diagnostic_size};
    struct parser sequence = {0};
    int rc = declarations(r, &sequence);
    struct output result = {0};
    if (rc) goto done;
    r->p = sequence;
    struct parser *p = &r->p;
    next(p);
    r->signature_start = p->start;
    if (take(p, "(")) { rc = -EINVAL; goto done; }
    while (!is(p, ")")) {
        if (r->nargs == LIMIT) { rc = fail(p, "too many runtime arguments"); goto done; }
        struct argument *a = &r->args[r->nargs++];
        if (symbol(p, '%', a->name, NAME) || take(p, ":") || memref(p, a)) { rc = -EINVAL; goto done; }
        for (unsigned i = 0; i + 1 < r->nargs; ++i)
            if (!strcmp(a->name, r->args[i].name)) { rc = fail(p, "duplicate runtime argument"); goto done; }
        if (!is(p, ",")) break;
        next(p);
    }
    if (take(p, ")")) { rc = -EINVAL; goto done; }
    r->signature_end = p->start;
    if (take(p, "{")) { rc = -EINVAL; goto done; }
    while (!is(p, "}")) {
        if (!p->length) { rc = fail(p, "unterminated runtime sequence"); goto done; }
        rc = p->text[p->start] == '%' ? configure(r) : action(r);
        if (rc) goto done;
    }
    size_t sig_size = r->signature_end - r->signature_start;
    if (sig_size > INT32_MAX) { rc = fail(p, "runtime signature too long"); goto done; }
    rc = emit(p, &result, "module {\n  aie.device(%s) {\n%s    aie.runtime_sequence%.*s{\n%s    }\n  }\n}\n",
              r->device, r->globals.data ? r->globals.data : "",
              (int)sig_size, text + r->signature_start,
              r->body.data ? r->body.data : "");
    if (!rc) { *out = result.data; *out_size = result.size; result.data = NULL; }
 done:
    free(result.data);
    free(r->globals.data);
    free(r->body.data);
    free(r);
    return rc;
}
