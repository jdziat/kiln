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
/* used: BDs held by live DMA tasks. pinned: BDs written by dma_memcpy_nd or
 * writebd, which automatic task BD assignment must not reuse. queued: BDs
 * pushed by dma_memcpy_nd and not yet retired, per queue (direction * 2 +
 * channel; direction 0 is S2MM). written: BDs written by writebd, whose queue
 * the raw register writes choose. A dma_wait on a queue retires that queue.
 *
 * An S2MM wait also retires the tile's MM2S queues and written BDs. This is
 * MLIR-AIE's runtime contract, not an inference: designs never wait on an
 * MM2S queue and reuse input BD IDs after the output wait alone (the vendor
 * cascade_4c GEMM refills BDs 1..10 on both MM2S channels after waiting only
 * on S2MM 0). Retiring per queue would reject those designs. A sequence whose
 * output does not depend on an input stream on the same tile breaks that
 * contract and must not rely on this check. Other S2MM queues stay pending. */
struct tile { char name[NAME]; unsigned col, row, packet, has_packet, used, pinned, queued[4], written; };

static unsigned pending(const struct tile *t) {
    return t->queued[0] | t->queued[1] | t->queued[2] | t->queued[3] | t->written;
}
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
    unsigned ntile, nalloc, nargs, ntask, nbd;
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
                unsigned type = 0;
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

/* One shim BD: register fields after MLIR-AIE's getHardwareStridesWraps. */
struct shim_bd {
    uint64_t offset;   /* bytes from the runtime argument base */
    uint32_t words;    /* transfer length in 32-bit words */
    uint32_t d0_size, d0_stride, d1_size, d1_stride, d2_stride;
    uint32_t iter_size, iter_stride, repeat, burst;
};

/* sizes/strides are innermost first, in elements of 'bytes' each. Shim DMA
 * addresses 32-bit words; wraps are 10 bits, steps 20 bits and the
 * iteration count 6 bits. Linear transfers keep zero wrap fields. */
static int shim_dims(struct parser *p, unsigned bytes, const uint64_t sizes[4],
                     const uint64_t strides[4], int linear, struct shim_bd *b) {
    for (int i = 0; i < 4; ++i) {
        if (!sizes[i]) return fail(p, "DMA size %d must be positive", i);
        if (i < 3 && sizes[i] > 1 && !strides[i]) return fail(p, "DMA stride %d must be positive", i);
        /* A size-1 dimension's stride is never applied. */
        if (sizes[i] > 1 && (i || strides[i] != 1) && strides[i] * bytes % 4)
            return fail(p, "DMA stride %d is not a multiple of 4 bytes", i);
    }
    if (sizes[0] * bytes % 4) return fail(p, "DMA size 0 is not a multiple of 4 bytes");
    /* d0 counts 32-bit words; a sub-word element with an inner stride would
     * need a word-granular step the hardware cannot express. */
    if (bytes < 4 && strides[0] > 1 && sizes[0] > 1)
        return fail(p, "DMA stride 0 must be 1 for elements narrower than 4 bytes");
    uint64_t hw[4] = {sizes[0] * bytes / 4, sizes[1], sizes[2], sizes[3] > 1 ? sizes[3] - 1 : 0};
    uint64_t step[4] = {0, 0, 0, 0};
    if (strides[0] * bytes >= 4 && bytes <= 4) step[0] = strides[0] * bytes / 4 - 1;
    for (int i = 1; i < 4; ++i)
        if (sizes[i] > 1 && strides[i]) step[i] = strides[i] * bytes / 4 - 1;
    /* A strided outer dimension is the 6-bit BD iteration count; a zero-stride
     * one only repeats the queued BD, an 8-bit field. */
    if ((!linear && hw[0] > 1023) || hw[1] > 1023 || hw[3] > (strides[3] ? 63u : 255u))
        return fail(p, "DMA wrap exceeds shim hardware range");
    for (int i = 0; i < 4; ++i)
        if (step[i] >= (1u << 20) && (i < 3 || hw[3])) return fail(p, "DMA stride exceeds shim hardware range");
    uint64_t words = hw[0] * hw[1] * hw[2];
    if (!words || words > 0xffffffffu) return fail(p, "DMA transfer length out of range");
    b->words = (uint32_t)words;
    if (!linear) {
        b->d0_size = (uint32_t)hw[0]; b->d0_stride = (uint32_t)step[0];
        b->d1_size = (uint32_t)hw[1]; b->d1_stride = (uint32_t)step[1];
        b->d2_stride = (uint32_t)step[2];
    }
    /* As in MLIR-AIE, the queue repeat also carries a strided outer count:
     * each repeat re-runs the BD and advances iteration_current by one, so
     * the iteration fields offset the run rather than add more of them. */
    b->repeat = (uint32_t)hw[3];
    if (sizes[3] > 1 && strides[3]) { b->iter_size = (uint32_t)hw[3]; b->iter_stride = (uint32_t)step[3]; }
    return 0;
}

/* Last element index touched by an access, or UINT64_MAX on overflow. Each
 * size and stride fits 32 bits, so every product fits 64 bits. */
static uint64_t access_end(uint64_t base, const uint64_t sizes[4], const uint64_t strides[4], unsigned n) {
    for (unsigned i = 0; i < n; ++i) {
        uint64_t span = sizes[i] > 1 ? (sizes[i] - 1) * strides[i] : 0;
        if (span > UINT64_MAX - base) return UINT64_MAX;
        base += span;
    }
    return base;
}

static int burst_encoding(struct parser *p, unsigned burst, unsigned *encoding) {
    switch (burst) {
    case 64: *encoding = 0; return 0;
    case 128: *encoding = 1; return 0;
    case 256: *encoding = 2; return 0;
    case 0: case 512: *encoding = 3; return 0;
    default: return fail(p, "unsupported NPU2 burst length");
    }
}

/* Write a shim BD (8 words, AXCache = 2, valid) and patch in the host address. */
static int emit_bd(struct runtime *r, const struct tile *tile, unsigned bd, unsigned arg,
                   uint64_t buffer_offset, uint64_t patch_offset, const struct shim_bd *b) {
    struct parser *p = &r->p;
    unsigned encoding = 0, id = r->nbd++;
    if (burst_encoding(p, b->burst, &encoding)) return -EINVAL;
    if (buffer_offset > UINT32_MAX || patch_offset > INT32_MAX) return fail(p, "DMA offset out of range");
    uint32_t w[8] = {
        b->words, (uint32_t)buffer_offset, 0,
        b->d0_size << 20 | b->d0_stride,
        encoding << 30 | b->d1_size << 20 | b->d1_stride,
        2u << 24 | b->d2_stride,
        b->iter_size << 20 | b->iter_stride,
        1u << 25,
    };
    unsigned address = (tile->col << 25) + 0x1d000 + 32 * bd;
    if (emit(p, &r->globals,
             "    memref.global \"private\" constant @bd%u : memref<8xi32> = dense<[%u, %u, %u, %u, %u, %u, %u, %u]>\n",
             id, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7])) return -EINVAL;
    return emit(p, &r->body,
                "      %%bd%u = memref.get_global @bd%u : memref<8xi32>\n"
                "      aiex.npu.blockwrite(%%bd%u) {address = %u : ui32} : memref<8xi32>\n"
                "      aiex.npu.address_patch {addr = %u : ui32, arg_idx = %u : i32, arg_plus = %u : i32}\n",
                id, id, id, address, address + 4, arg, (unsigned)patch_offset);
}

/* Queue a BD on a shim channel; a token first routes completion to the
 * shim controller's packet ID. */
static int emit_push(struct runtime *r, const struct tile *tile, const struct allocation *a,
                     unsigned bd, unsigned repeat, unsigned token) {
    struct parser *p = &r->p;
    unsigned ctrl = (tile->col << 25) + 0x1d200 + a->channel * 8 + a->direction * 16;
    if (token && tile->has_packet &&
        emit(p, &r->body, "      aiex.npu.maskwrite32 {address = %u : ui32, mask = 7936 : ui32, value = %u : ui32}\n",
             ctrl, tile->packet << 8)) return -EINVAL;
    return emit(p, &r->body, "      aiex.npu.write32 {address = %u : ui32, value = %u : ui32}\n",
                ctrl + 4, bd | (repeat << 16) | (token << 31));
}

static int emit_sync(struct runtime *r, const struct tile *tile, const struct allocation *a) {
    return emit(&r->p, &r->body,
                "      aiex.npu.sync {channel = %u : i32, column = %u : i32, column_num = 1 : i32, direction = %u : i32, row = 0 : i32, row_num = 1 : i32}\n",
                a->channel, tile->col, a->direction);
}

static int find_allocation(struct runtime *r, const char *name, unsigned *alloc, unsigned *tile) {
    struct parser *p = &r->p;
    for (*alloc = 0; *alloc < r->nalloc; ++*alloc)
        if (!strcmp(name, r->allocations[*alloc].name)) break;
    if (*alloc == r->nalloc) return fail(p, "unknown shim allocation @%s", name);
    for (*tile = 0; *tile < r->ntile; ++*tile)
        if (!strcmp(r->allocations[*alloc].tile, r->tiles[*tile].name)) break;
    if (*tile == r->ntile || r->tiles[*tile].row) return fail(p, "allocation must reference shim tile");
    return 0;
}

static int find_argument(struct runtime *r, unsigned *arg) {
    struct parser *p = &r->p;
    char name[NAME];
    if (symbol(p, '%', name, NAME)) return -EINVAL;
    for (*arg = 0; *arg < r->nargs; ++*arg) if (!strcmp(name, r->args[*arg].name)) return 0;
    return fail(p, "unknown runtime buffer %%%s", name);
}

/* Parse [a, b, ...] of at most four integers, outermost first. */
static int int_list(struct parser *p, uint64_t *v, unsigned *count) {
    *count = 0;
    if (take(p, "[")) return -EINVAL;
    while (!is(p, "]")) {
        unsigned n = 0;
        if (*count == 4) return fail(p, "too many DMA dimensions");
        if (number(p, &n)) return -EINVAL;
        v[(*count)++] = n;
        if (!is(p, ",")) break;
        next(p);
    }
    return take(p, "]");
}

static int bool_attr(struct parser *p, unsigned *value) {
    if (!is(p, "true") && !is(p, "false")) return fail(p, "expected boolean attribute");
    *value = is(p, "true");
    next(p);
    return 0;
}

/* aiex.npu.dma_memcpy_nd(%arg[offsets][sizes][strides]) {id, metadata, ...} : memref */
static int memcpy_nd(struct runtime *r) {
    struct parser *p = &r->p;
    unsigned arg, alloc = 0, tile = 0, bd = 16, token = 0, seen = 0;
    uint64_t offsets[4], sizes[4], strides[4];
    unsigned no, ns, nt;
    struct shim_bd b = {0};
    if (take(p, "aiex.npu.dma_memcpy_nd") || take(p, "(") || find_argument(r, &arg) ||
        int_list(p, offsets, &no) || int_list(p, sizes, &ns) || int_list(p, strides, &nt) ||
        take(p, ")") || take(p, "{")) return -EINVAL;
    if (no != 4 || ns != 4 || nt != 4) return fail(p, "dma_memcpy_nd needs four offsets, sizes and strides");
    while (!is(p, "}")) {
        unsigned bit = is(p, "id") ? 1 : is(p, "metadata") ? 2 : is(p, "issue_token") ? 4 :
                       is(p, "burst_length") ? 8 : 0;
        if (!bit || (seen & bit)) return fail(p, "unsupported or duplicate dma_memcpy_nd attribute");
        seen |= bit;
        next(p);
        if (take(p, "=")) return -EINVAL;
        if (bit == 2) {
            char name[NAME];
            if (symbol(p, '@', name, NAME) || find_allocation(r, name, &alloc, &tile)) return -EINVAL;
        } else if (bit == 4) {
            if (bool_attr(p, &token)) return -EINVAL;
        } else {
            unsigned *dest = bit == 1 ? &bd : &b.burst;
            if (number(p, dest) || take(p, ":")) return -EINVAL;
            if (!is(p, "i64") && !is(p, "i32")) return fail(p, "expected integer type");
            next(p);
        }
        if (!is(p, ",")) break;
        next(p);
    }
    if (take(p, "}") || take(p, ":")) return -EINVAL;
    if ((seen & 3) != 3) return fail(p, "dma_memcpy_nd needs id and metadata");
    if (bd >= 16) return fail(p, "invalid shim BD ID");
    struct argument type = {0};
    if (memref(p, &type)) return -EINVAL;
    const struct argument *a = &r->args[arg];
    if (type.elements != a->elements || strcmp(type.type, a->type)) return fail(p, "runtime buffer type mismatch");
    uint64_t in_sizes[4], in_strides[4], offset = 0;
    for (int i = 0; i < 4; ++i) {
        in_sizes[i] = sizes[3 - i];
        in_strides[i] = strides[3 - i];
        uint64_t step = offsets[i] * strides[i];
        if (step > UINT64_MAX - offset) return fail(p, "DMA offset overflows");
        offset += step;
    }
    if (access_end(offset, sizes, strides, 4) >= a->elements) return fail(p, "DMA access exceeds runtime buffer");
    offset *= a->bytes;
    if (offset % 4) return fail(p, "DMA offset is not 4-byte aligned");
    int linear = in_sizes[1] == 1 && in_sizes[2] == 1 && in_strides[0] == 1 &&
                 in_strides[1] == 0 && in_strides[2] == 0;
    if (shim_dims(p, a->bytes, in_sizes, in_strides, linear, &b)) return -EINVAL;
    const struct allocation *al = &r->allocations[alloc];
    struct tile *shim = &r->tiles[tile];
    if (shim->used & (1u << bd)) return fail(p, "dma_memcpy_nd BD %u is held by a live DMA task", bd);
    if (pending(shim) & (1u << bd))
        return fail(p, "dma_memcpy_nd reuses BD %u before a dma_wait retires it", bd);
    shim->queued[al->direction * 2 + al->channel] |= 1u << bd;
    shim->pinned |= 1u << bd;
    /* MLIR-AIE always issues a completion token for S2MM transfers. */
    if (!al->direction) token = 1;
    return emit_bd(r, shim, bd, arg, 0, offset, &b) ||
           emit_push(r, shim, al, bd, b.repeat, token) ? -EINVAL : 0;
}

static int dma_wait(struct runtime *r) {
    struct parser *p = &r->p;
    char name[NAME];
    unsigned alloc, tile;
    if (take(p, "aiex.npu.dma_wait") || take(p, "{") || take(p, "symbol") || take(p, "=") ||
        symbol(p, '@', name, NAME) || take(p, "}") || find_allocation(r, name, &alloc, &tile)) return -EINVAL;
    struct tile *t = &r->tiles[tile];
    const struct allocation *a = &r->allocations[alloc];
    t->queued[a->direction * 2 + a->channel] = 0;
    if (!a->direction) t->queued[2] = t->queued[3] = t->written = 0;
    return emit_sync(r, &r->tiles[tile], &r->allocations[alloc]);
}

/* Copy a fully lowered aiex.npu.{write32,maskwrite32,address_patch} op after
 * checking its attributes; amdoss_npu_insts encodes it. address_patch arg_idx
 * is a raw host patch slot, which need not be a sequence argument. */
static int passthrough(struct runtime *r) {
    struct parser *p = &r->p;
    static const char *const ops[][6] = {
        {"aiex.npu.write32", "address", "value", "column", "row", NULL},
        {"aiex.npu.maskwrite32", "address", "mask", "value", "column", "row"},
        {"aiex.npu.address_patch", "addr", "arg_idx", "arg_plus", NULL, NULL},
    };
    unsigned op;
    for (op = 0; op < 3 && !is(p, ops[op][0]); ++op) {}
    if (op == 3) return -ENOENT;
    size_t start = p->start;
    unsigned seen = 0, required = op == 0 ? 3 : 7;
    next(p);
    if (take(p, "{")) return -EINVAL;
    while (!is(p, "}")) {
        unsigned k, v;
        for (k = 1; k < 6 && ops[op][k] && !is(p, ops[op][k]); ++k) {}
        if (k == 6 || !ops[op][k] || (seen & (1u << (k - 1))))
            return fail(p, "unsupported or duplicate %s attribute", ops[op][0]);
        seen |= 1u << (k - 1);
        next(p);
        if (take(p, "=") || number(p, &v) || take(p, ":")) return -EINVAL;
        if (!is(p, "ui32") && !is(p, "i32")) return fail(p, "expected 32-bit integer attribute");
        next(p);
        if (!is(p, ",")) break;
        next(p);
    }
    if (!is(p, "}")) return fail(p, "expected '}'");
    size_t end = p->start + p->length; /* copy through the closing brace */
    next(p);
    if ((seen & required) != required) return fail(p, "%s is missing a required attribute", ops[op][0]);
    unsigned tile_bits = op == 1 ? 24 : 12;
    if (op != 2 && (seen & tile_bits) && (seen & tile_bits) != tile_bits)
        return fail(p, "column and row must be given together");
    return emit(p, &r->body, "      %.*s\n", (int)(end - start), p->text + start);
}

/* aiex.npu.writebd for a shim tile: the 8-word layout of emit_bd with every
 * field explicit. Memtile and core BDs belong to the configuration stage. */
enum {
    WB_ID, WB_LENGTH, WB_OFFSET, WB_BURST, WB_COLUMN, WB_D0_SIZE, WB_D0_STRIDE,
    WB_D0_ZA, WB_D0_ZB, WB_D1_SIZE, WB_D1_STRIDE, WB_D1_ZA, WB_D1_ZB, WB_D2_SIZE,
    WB_D2_STRIDE, WB_D2_ZA, WB_D2_ZB, WB_PACKET, WB_ITER_CUR, WB_ITER_SIZE,
    WB_ITER_STRIDE, WB_ACQ_EN, WB_ACQ_ID, WB_ACQ_VAL, WB_REL_ID, WB_REL_VAL,
    WB_NEXT, WB_OOO, WB_PKT_ID, WB_PKT_TYPE, WB_ROW, WB_USE_NEXT, WB_VALID, WB_COUNT
};

static int writebd(struct runtime *r) {
    struct parser *p = &r->p;
    static const char *const names[WB_COUNT] = {
        "bd_id", "buffer_length", "buffer_offset", "burst_length", "column",
        "d0_size", "d0_stride", "d0_zero_after", "d0_zero_before",
        "d1_size", "d1_stride", "d1_zero_after", "d1_zero_before",
        "d2_size", "d2_stride", "d2_zero_after", "d2_zero_before",
        "enable_packet", "iteration_current", "iteration_size", "iteration_stride",
        "lock_acq_enable", "lock_acq_id", "lock_acq_val", "lock_rel_id", "lock_rel_val",
        "next_bd", "out_of_order_id", "packet_id", "packet_type", "row", "use_next_bd", "valid_bd",
    };
    /* Field widths from MLIR-AIE's shim WriteBdToBlockWritePattern. */
    static const unsigned limits[WB_COUNT] = {
        [WB_ID] = 15, [WB_LENGTH] = UINT32_MAX, [WB_OFFSET] = UINT32_MAX, [WB_BURST] = 512,
        [WB_COLUMN] = 7, [WB_D0_SIZE] = 0x3ff, [WB_D0_STRIDE] = 0xfffff,
        [WB_D1_SIZE] = 0x3ff, [WB_D1_STRIDE] = 0xfffff, [WB_D2_SIZE] = UINT32_MAX,
        [WB_D2_STRIDE] = 0xfffff, [WB_PACKET] = 1, [WB_ITER_CUR] = 0x3f, [WB_ITER_SIZE] = 0x3f,
        [WB_ITER_STRIDE] = 0xfffff, [WB_ACQ_EN] = 1, [WB_ACQ_ID] = 0xf, [WB_ACQ_VAL] = 0x7f,
        [WB_REL_ID] = 0xf, [WB_REL_VAL] = 0x7f, [WB_NEXT] = 0xf, [WB_OOO] = 0x3f,
        [WB_PKT_ID] = 0x1f, [WB_PKT_TYPE] = 7, [WB_USE_NEXT] = 1, [WB_VALID] = 1,
    };
    unsigned v[WB_COUNT] = {0}, seen[WB_COUNT] = {0};
    if (take(p, "aiex.npu.writebd") || take(p, "{")) return -EINVAL;
    while (!is(p, "}")) {
        unsigned k;
        for (k = 0; k < WB_COUNT && !is(p, names[k]); ++k) {}
        if (k == WB_COUNT || seen[k]) return fail(p, "unsupported or duplicate writebd attribute");
        seen[k] = 1;
        next(p);
        if (take(p, "=") || number(p, &v[k]) || take(p, ":") || take(p, "i32")) return -EINVAL;
        if (v[k] > limits[k]) return fail(p, "writebd %s out of range", names[k]);
        if (!is(p, ",")) break;
        next(p);
    }
    if (take(p, "}")) return -EINVAL;
    for (unsigned k = 0; k < WB_COUNT; ++k)
        if (!seen[k]) return fail(p, "writebd is missing %s", names[k]);
    if (v[WB_ROW]) return fail(p, "runtime writebd supports only shim tiles");
    /* Shim BDs have no d2 wrap; a nonzero d2_size would be dropped silently. */
    if (v[WB_D2_SIZE]) return fail(p, "shim BDs have no d2_size field");
    if (v[WB_D0_ZA] || v[WB_D0_ZB] || v[WB_D1_ZA] || v[WB_D1_ZB] || v[WB_D2_ZA] || v[WB_D2_ZB])
        return fail(p, "zero padding is only available on memtiles");
    unsigned encoding = 0;
    if (burst_encoding(p, v[WB_BURST], &encoding)) return -EINVAL;
    for (unsigned i = 0; i < r->ntile; ++i) {
        struct tile *t = &r->tiles[i];
        if (t->col != v[WB_COLUMN] || t->row) continue;
        if ((t->used | pending(t)) & (1u << v[WB_ID]))
            return fail(p, "writebd BD %u is held by a pending transfer", v[WB_ID]);
        t->pinned |= 1u << v[WB_ID];
        t->written |= 1u << v[WB_ID];
    }
    unsigned id = r->nbd++;
    uint32_t w[8] = {
        v[WB_LENGTH], v[WB_OFFSET],
        v[WB_PACKET] << 30 | v[WB_OOO] << 24 | v[WB_PKT_ID] << 19 | v[WB_PKT_TYPE] << 16,
        v[WB_D0_SIZE] << 20 | v[WB_D0_STRIDE],
        encoding << 30 | v[WB_D1_SIZE] << 20 | v[WB_D1_STRIDE],
        2u << 24 | v[WB_D2_STRIDE],
        v[WB_ITER_CUR] << 26 | v[WB_ITER_SIZE] << 20 | v[WB_ITER_STRIDE],
        v[WB_NEXT] << 27 | v[WB_USE_NEXT] << 26 | v[WB_VALID] << 25 | v[WB_REL_VAL] << 18 |
            v[WB_REL_ID] << 13 | v[WB_ACQ_EN] << 12 | v[WB_ACQ_VAL] << 5 | v[WB_ACQ_ID],
    };
    if (emit(p, &r->globals,
             "    memref.global \"private\" constant @bd%u : memref<8xi32> = dense<[%u, %u, %u, %u, %u, %u, %u, %u]>\n",
             id, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7])) return -EINVAL;
    return emit(p, &r->body,
                "      %%bd%u = memref.get_global @bd%u : memref<8xi32>\n"
                "      aiex.npu.blockwrite(%%bd%u) {address = %u : ui32} : memref<8xi32>\n",
                id, id, id, (v[WB_COLUMN] << 25) + 0x1d000 + 32 * v[WB_ID]);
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
    if (find_allocation(r, name, &t->allocation, &t->tile)) return -EINVAL;
    struct tile *tile = &r->tiles[t->tile];
    unsigned arg;
    if (take(p, "{") || take(p, "aie.dma_bd") || take(p, "(") || find_argument(r, &arg) ||
        take(p, ":")) return -EINVAL;
    struct argument type = {0};
    unsigned offset = 0, length = 0;
    if (memref(p, &type) || take(p, ",") || number(p, &offset) ||
        take(p, ",") || number(p, &length)) return -EINVAL;
    if (type.elements != r->args[arg].elements || strcmp(type.type, r->args[arg].type))
        return fail(p, "runtime buffer type mismatch");
    if (!length || offset > type.elements || length > type.elements - offset ||
        ((uint64_t)offset * type.bytes) % 4 || ((uint64_t)length * type.bytes) % 4)
        return fail(p, "unaligned or out-of-bounds DMA transfer");
    struct shim_bd b = {.words = length * type.bytes / 4};
    if (is(p, ",")) {
        uint64_t sizes[4], strides[4], in_sizes[4] = {1, 1, 1, 1}, in_strides[4] = {0, 0, 0, 0};
        unsigned nd = 0;
        if (take(p, ",") || take(p, "[")) return -EINVAL;
        while (!is(p, "]")) {
            unsigned size = 0, stride = 0;
            if (nd == 4) return fail(p, "too many DMA dimensions");
            if (take(p, "<") || take(p, "size") || take(p, "=") || number(p, &size) ||
                take(p, ",") || take(p, "stride") || take(p, "=") || number(p, &stride) || take(p, ">")) return -EINVAL;
            sizes[nd] = size;
            strides[nd++] = stride;
            if (!is(p, ",")) break;
            next(p);
        }
        if (take(p, "]")) return -EINVAL;
        if (nd) {
            for (unsigned i = 0; i < nd; ++i) {
                in_sizes[i] = sizes[nd - 1 - i];
                in_strides[i] = strides[nd - 1 - i];
            }
            if (access_end(offset, sizes, strides, nd) >= type.elements)
                return fail(p, "DMA access exceeds runtime buffer");
            /* As in MLIR-AIE, the outer dimension repeats the BD and the
             * lowest three must describe exactly the BD length. */
            int linear = in_sizes[1] == 1 && in_sizes[2] == 1 && in_strides[0] == 1;
            uint32_t words = b.words;
            if (shim_dims(p, type.bytes, in_sizes, in_strides, linear, &b)) return -EINVAL;
            if (b.words != words) return fail(p, "BD length does not match its lowest three DMA dimensions");
        }
    }
    if (take(p, ")")) return -EINVAL;
    unsigned seen = 0;
    t->bd = 16;
    if (is(p, "{")) {
        next(p);
        while (!is(p, "}")) {
            unsigned bit, *dest;
            if (is(p, "burst_length")) { bit = 1; dest = &b.burst; }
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
                if (bool_attr(p, &t->token)) return -EINVAL;
            } else if (number(p, &t->repeat) || take(p, ":") || take(p, "i32")) return -EINVAL;
            if (!is(p, ",")) break;
            next(p);
        }
        if (take(p, "}")) return -EINVAL;
    }
    if (t->repeat > 255) return fail(p, "repeat count exceeds hardware limit");
    /* The outer dimension runs through queue repeats, which a task expresses
     * only through its repeat_count (one less than the dimension's size). */
    if (b.repeat && t->repeat != b.repeat)
        return fail(p, "outer DMA dimension of size %u needs repeat_count = %u",
                    b.repeat + 1, b.repeat);
    if (seen & 2) {
        if (t->bd >= 16 || ((tile->used | tile->pinned) & (1u << t->bd)))
            return fail(p, "invalid or occupied DMA BD ID");
    } else {
        for (t->bd = 0; t->bd < 16 && ((tile->used | tile->pinned) & (1u << t->bd)); ++t->bd) {}
        if (t->bd == 16) return fail(p, "DMA BD IDs exhausted; await or free tasks before reuse");
    }
    tile->used |= 1u << t->bd;
    uint64_t bytes = (uint64_t)offset * type.bytes;
    return emit_bd(r, tile, t->bd, arg, bytes, bytes, &b);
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
        t->started = 1;
        return emit_push(r, tile, a, t->bd, t->repeat, t->token);
    }
    if (kind == 2) {
        if (!t->started || !t->token) return fail(p, "await requires a started task issuing a token");
        if (emit_sync(r, tile, a)) return -EINVAL;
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
        if (p->text[p->start] == '%') rc = configure(r);
        else if (is(p, "aiex.npu.dma_memcpy_nd")) rc = memcpy_nd(r);
        else if (is(p, "aiex.npu.dma_wait")) rc = dma_wait(r);
        else if (is(p, "aiex.npu.writebd")) rc = writebd(r);
        else if ((rc = passthrough(r)) == -ENOENT) rc = action(r);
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
