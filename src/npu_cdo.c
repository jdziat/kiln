/* SPDX-License-Identifier: MIT */
/* AIE2P CDO generator: physical IR -> init.bin / enable.bin.
 *
 * The byte layout is a direct port of MLIR-AIE's AIERT backend
 * (lib/Targets/AIERT.cpp) driving libxaie's CDO IO backend, plus the AIE2P
 * register/BD field tables in XAie's xaie2pgbl_reginit.c. Keeping the two in
 * step is what lets the output compare byte for byte with the vendor
 * main_aie_cdo_init.bin / main_aie_cdo_enable.bin. */
#include "amdoss/npu_cdo.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <stdarg.h>
#include <stdio.h>

#include "aie2p_ss_tables.h"

/* ------------------------------------------------------------------ */
/* Diagnostics. */

static _Thread_local char last_error[256];
const char *amdoss_npu_cdo_last_error(void) { return last_error; }

static int fail(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last_error, sizeof last_error, fmt, ap);
    va_end(ap);
    return -EINVAL;
}


/* ------------------------------------------------------------------ */
/* A tiny growable word buffer with the CDO v2 command encoders. */

struct buf { uint32_t *v; size_t n, cap; };

static int reserve(struct buf *b, size_t extra) {
    if (extra > SIZE_MAX / 4 - b->n) return -EOVERFLOW;
    size_t need = b->n + extra;
    if (need <= b->cap) return 0;
    size_t cap = b->cap ? b->cap : 256;
    while (cap < need) {
        if (cap > SIZE_MAX / 2) { cap = need; break; }
        cap *= 2;
    }
    void *p = realloc(b->v, cap * 4);
    if (!p) return -ENOMEM;
    b->v = p; b->cap = cap; return 0;
}

/* A CDO command header. Lengths of 255 or more spill into an extra word. */
static void put_hdr(struct buf *b, uint32_t op, size_t n) {
    b->v[b->n++] = op | ((n < 255 ? (uint32_t)n : 255u) << 16);
    if (n >= 255) b->v[b->n++] = (uint32_t)n;
}

static int emit(struct buf *b, uint32_t op, const uint32_t *a, size_t n) {
    int rc = reserve(b, n + 2);
    if (rc) return rc;
    put_hdr(b, op, n);
    for (size_t i = 0; i < n; ++i) b->v[b->n++] = a[i];
    return 0;
}

/* libxaie's CDO backend writes every 64-bit register access as a MASK_WRITE64
 * even when the mask is all ones (XAie_MaskWrite64), and every 32-bit access
 * as a plain WRITE (XAie_Write32). MLIR-AIE emits both. */
static int write64(struct buf *b, uint64_t addr, uint32_t val) {
    uint32_t a[3] = {(uint32_t)(addr >> 32), (uint32_t)addr, val};
    return emit(b, 0x108, a, 3);
}
static int mask_write64(struct buf *b, uint64_t addr, uint32_t mask, uint32_t val) {
    uint32_t a[4] = {(uint32_t)(addr >> 32), (uint32_t)addr, mask, val};
    return emit(b, 0x107, a, 4);
}
/* A DMA_WRITE command. bootgen aligns the command's payload (from the CDO
 * header, five words) to 16 bytes by inserting a NOP of up to three words
 * before it. The five-word offset is the CDO start, i.e. position 0 of the
 * command word stream that append_cdo() in npu_pdi.c reproduces. */
static int dma_write(struct buf *b, uint64_t addr, const uint32_t *data, size_t words) {
    int rc = reserve(b, words + 8);
    if (rc) return rc;
    size_t payload = 5 + b->n + (words + 2 >= 255 ? 2 : 1) + 2;
    unsigned pad = (unsigned)((4 - payload % 4) % 4);
    if (pad) {
        put_hdr(b, 0x111, pad - 1);
        for (unsigned i = 1; i < pad; ++i) b->v[b->n++] = 0;
    }
    put_hdr(b, 0x105, words + 2);
    b->v[b->n++] = (uint32_t)(addr >> 32);
    b->v[b->n++] = (uint32_t)addr;
    for (size_t i = 0; i < words; ++i) b->v[b->n++] = data[i];
    return 0;
}

/* Finish a CDO file: 20-byte header {4, magic, 0x200, n, ~sum} then the
 * commands. */
static int finish(struct buf *b, void **out, size_t *out_size) {
    unsigned char *file = malloc(20 + b->n * 4);
    if (!file) return -ENOMEM;
    uint32_t h[5] = {4, 0x004f4443, 0x200, (uint32_t)b->n, 0};
    uint32_t sum = 0;
    for (int i = 0; i < 4; ++i) sum += h[i];
    h[4] = ~sum;
    for (int i = 0; i < 5; ++i) {
        uint32_t w = h[i];
        for (int j = 0; j < 4; ++j) file[4 * i + j] = (unsigned char)(w >> (8 * j));
    }
    for (size_t i = 0; i < b->n; ++i) {
        uint32_t w = b->v[i];
        for (int j = 0; j < 4; ++j) file[20 + 4 * i + j] = (unsigned char)(w >> (8 * j));
    }
    *out = file;
    *out_size = 20 + b->n * 4;
    return 0;
}

/* ------------------------------------------------------------------ */
/* AIE2P tile addresses and register offsets. */

enum {
    COLUMNS = 8, ROWS = 6, FIRST_CORE_ROW = 2, ROW_SHIM = 0, ROW_MEM = 1,
    CORE_CONTROL = 0x32000, ACCUMULATOR_CONTROL = 0x36060,
    CORE_DMA_BD0 = 0x1d000, CORE_DMA_S2MM0 = 0x1de00,
    MEM_DMA_BD0 = 0xa0000, MEM_DMA_S2MM_CTRL0 = 0xa0600, MEM_DMA_CH_STRIDE = 8,
    SHIM_DMA_BD0 = 0x1d000, SHIM_DMA_S2MM_CTRL0 = 0x1d200,
    SHIM_SS_SLV0 = 0x3f100, MEM_SS_SLV0 = 0xb0100, CORE_SS_SLV0 = 0x3f100,
    NOC_MUX_CONFIG = 0x1f000, NOC_DEMUX_CONFIG = 0x1f004,
};

static uint64_t tile_address(unsigned col, unsigned row) {
    return (uint64_t)col << 25 | (uint64_t)row << 20;
}

static int tile_kind(unsigned row) {
    if (row == ROW_SHIM) return 0;   /* shim/noc */
    if (row == ROW_MEM) return 1;    /* memtile */
    if (row >= FIRST_CORE_ROW && row < ROWS) return 2; /* core */
    return -1;
}

/* Stream-switch port types, matching XAie's StrmSwPortType enum. */
enum { SS_CORE = 0, SS_DMA = 1, SS_CTRL = 2, SS_FIFO = 3,
       SS_SOUTH = 4, SS_WEST = 5, SS_NORTH = 6, SS_EAST = 7, SS_TRACE = 8 };

/* Memory-tile neighbours, as AIETargetModel::getLockLocalBaseIndex and
 * getMemLocalBaseAddress number them: the west neighbour comes first, the
 * tile itself second and the east neighbour third. */
enum { MEMTILE_LOCKS = 64, MEMTILE_BYTES = 0x80000 };

static int memtile_neighbour(unsigned col, unsigned row, unsigned ocol, unsigned orow) {
    if (row != orow) return -1;
    if (ocol + 1 == col) return 0;
    if (ocol == col) return 1;
    if (ocol == col + 1) return 2;
    return -1;
}

/* ------------------------------------------------------------------ */
/* Parsed model. */

#define MAX_SYM 160
#define MAX_DIM 4
#define MAX_LOCKS 2048
#define MAX_BUFS 2048
#define MAX_REGIONS 512
#define MAX_TILES 128
#define MAX_CORES 64
#define MAX_CASCADES 64
#define MAX_CONN 256
#define MAX_SB 64

struct dim { uint32_t size, stride; };
struct pad { uint32_t before, after; };

struct lock { char sym[MAX_SYM]; unsigned col, row; int id; int init; int has_init; };
struct buffer { char sym[MAX_SYM]; unsigned col, row; uint64_t addr; int external; };

struct bd {
    int used;
    uint32_t bd_id, next_bd_id;
    int has_next;
    uint64_t base;
    uint32_t len;
    uint32_t elem_bytes;
    unsigned buf_col, buf_row;
    int has_buf_tile;
    int ndim;
    struct dim dim[MAX_DIM];
    int npad;
    struct pad pad[MAX_DIM];
    int burst_length;
    int has_packet, pkt_type, pkt_id;
    int has_acq, acq_en, acq_id, acq_val;
    int has_rel, rel_id, rel_val;
};

/* A basic block in a DMA region. dma_start and next_bd are the terminators
 * that give each block its successors; the reference generator walks them
 * with a LIFO depth-first search and emits the BD of every block it reaches in
 * that order. */
#define MAX_BLOCKS 512
struct block {
    int used;
    int has_bd;
    struct bd bd;
    int succ[8];
    int nsucc;
};

struct region {
    int used;
    unsigned col, row;
    int kind;
    struct block blk[MAX_BLOCKS];
    int n_blk;
    int label[MAX_BLOCKS];   /* ^bbN -> block index, or -1 */
    int n_start;
    struct start { int dir, ch; int entry; int repeat; int block; } start[MAX_BLOCKS];
};


struct conn { int src_type, src_num, dst_type, dst_num; };
struct amsel { char sym[MAX_SYM]; int arbiter, msel; };
struct master { int type, num; int mask, arbiter; int keep, has_keep; };
struct rule { int src_type, src_num, slot; int pkt_id, mask, msel, arbiter; };

enum { SB_SWITCHBOX, SB_SHIM_MUX, SB_SHIM_SWITCHBOX };

struct sb {
    int used;
    unsigned col, row;
    int type;
    int n_conn;
    struct conn conn[MAX_CONN];
    struct amsel amsel[64];
    int n_amsel;
    struct master master[64];
    int n_master;
    struct rule rule[256];
    int n_rule;
};

struct core_tile { unsigned col, row; };
struct tile { char sym[MAX_SYM]; unsigned col, row; };
struct cascade { unsigned col, row; int input, output; };

struct model {
    struct lock locks[MAX_LOCKS]; int n_lock;
    struct buffer bufs[MAX_BUFS]; int n_buf;
    struct region regions[MAX_REGIONS]; int n_region;
    struct sb sb[MAX_SB]; int n_sb;
    struct core_tile core[MAX_CORES]; int n_core;
    struct tile tiles[MAX_TILES]; int n_tiles;
    struct cascade cascade[MAX_CASCADES]; int n_cascade;
};

static struct lock *find_lock(struct model *m, const char *sym) {
    for (int i = 0; i < m->n_lock; ++i)
        if (!strcmp(m->locks[i].sym, sym)) return &m->locks[i];
    return NULL;
}

static int tile_lookup(const struct model *m, const char *sym, unsigned *col, unsigned *row) {
    for (int i = 0; i < m->n_tiles; ++i)
        if (!strcmp(m->tiles[i].sym, sym)) { *col = m->tiles[i].col; *row = m->tiles[i].row; return 0; }
    return -1;
}

/* ------------------------------------------------------------------ */
/* Text scanning helpers. */

static const char *skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t') ++p;
    return p;
}

/* Parse a non-negative integer, advancing *pp past it. */
static int parse_uint(const char **pp, unsigned long *out) {
    const char *p = skip_ws(*pp);
    if (*p < '0' || *p > '9') return -1;
    unsigned long v = 0;
    while (*p >= '0' && *p <= '9') { v = v * 10 + (unsigned)(*p - '0'); ++p; }
    *out = v;
    *pp = p;
    return 0;
}

/* Copy the SSA name / symbol at *pp (which must start with '%' or '@') into
 * buf. */
static int parse_sym(const char **pp, char *buf, size_t cap) {
    const char *p = skip_ws(*pp);
    if (*p != '%' && *p != '@') return -1;
    const char *s = p++;
    while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
           (*p >= '0' && *p <= '9') || *p == '_' || *p == '.' || *p == '$')
        ++p;
    size_t n = (size_t)(p - s);
    if (n >= cap) n = cap - 1;
    memcpy(buf, s, n); buf[n] = 0;
    *pp = p;
    return 0;
}

static int expect(const char **pp, char c) {
    const char *p = skip_ws(*pp);
    if (*p != c) return -1;
    *pp = p + 1;
    return 0;
}

/* Wire bundle name -> stream-switch port type. */
static int bundle_type(const char *name, size_t n) {
    struct { const char *n; int t; } map[] = {
        {"Core", SS_CORE}, {"DMA", SS_DMA}, {"Ctrl", SS_CTRL},
        {"Fifo", SS_FIFO}, {"South", SS_SOUTH}, {"West", SS_WEST},
        {"North", SS_NORTH}, {"East", SS_EAST}, {"Trace", SS_TRACE},
        {"TileControl", SS_CTRL},
    };
    for (size_t i = 0; i < sizeof map / sizeof map[0]; ++i)
        if (strlen(map[i].n) == n && !strncmp(map[i].n, name, n)) return map[i].t;
    return -1;
}

/* Parse a wire reference "Bundle : num" or "Bundle" (num defaults to 0). */
static int parse_wire(const char **pp, int *type, int *num) {
    const char *p = skip_ws(*pp);
    const char *s = p;
    while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')) ++p;
    if (p == s) return -1;
    int t = bundle_type(s, (size_t)(p - s));
    if (t < 0) return -1;
    *type = t;
    p = skip_ws(p);
    if (*p == ':') {
        ++p;
        unsigned long v;
        if (parse_uint(&p, &v)) return -1;
        *num = (int)v;
    } else {
        *num = 0;
    }
    *pp = p;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Attribute block parsing: find "key = <value>" inside a {..} body. */

/* Locate the '{'..'}' attribute block starting at *pp (skipping whitespace).
 * On success *body points just past '{' and *end points at the matching '}'.
 * Returns 0 if a block was found, 1 if none. */
static int attr_block(const char *p, const char **body, const char **end) {
    /* Skip any operand list ("(...)") before the attribute block. */
    p = skip_ws(p);
    if (*p == '(') {
        int depth = 0;
        while (*p) {
            if (*p == '(') ++depth;
            else if (*p == ')') { if (--depth == 0) { ++p; break; } }
            ++p;
        }
        p = skip_ws(p);
    }
    /* A caller that already consumed an operand list leaves a stray ')'. */
    while (*p == ')') { ++p; p = skip_ws(p); }
    if (*p != '{') return 1;
    const char *s = p + 1;
    int depth = 1;
    const char *q = s;
    for (; *q; ++q) {
        if (*q == '{') ++depth;
        else if (*q == '}') { if (--depth == 0) break; }
    }
    if (*q != '}') return -1;
    *body = s;
    *end = q;
    return 0;
}

/* Find "name =" inside [body,end) and parse a decimal integer after it. */
static int attr_uint(const char *body, const char *end, const char *name, long *out) {
    size_t n = strlen(name);
    for (const char *p = body; p + n < end; ++p) {
        if (strncmp(p, name, n)) continue;
        const char *q = skip_ws(p + n);
        if (*q != '=') continue;
        ++q;
        q = skip_ws(q);
        int neg = 0;
        if (*q == '-') { neg = 1; ++q; }
        if (*q < '0' || *q > '9') continue;
        long v = 0;
        while (*q >= '0' && *q <= '9') { v = v * 10 + (*q - '0'); ++q; }
        *out = neg ? -v : v;
        return 0;
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* The parser. The physical IR is line-oriented enough to read one logical
 * operation per line; a block of statements is delimited by brace depth. */

static int add_tile(struct model *m, const char *sym, unsigned col, unsigned row) {
    if (col >= COLUMNS || row >= ROWS) return fail("tile %s at (%u, %u) is outside the AIE2P array", sym, col, row);
    if (m->n_tiles >= MAX_TILES) return fail("too many tiles");
    struct tile *t = &m->tiles[m->n_tiles++];
    snprintf(t->sym, sizeof t->sym, "%s", sym);
    t->col = col; t->row = row;
    return 0;
}

/* Parse the memory access dimension list [<size=..,stride=..>,...]. */
static int parse_dims(const char **pp, struct dim *dims, int *ndim) {
    const char *p = skip_ws(*pp);
    if (*p != '[') return -1;
    ++p;
    int n = 0;
    for (;;) {
        p = skip_ws(p);
        if (*p == ']') { ++p; break; }
        if (*p == ',') { ++p; continue; }
        if (*p != '<') return -1;
        ++p;
        struct dim d = {0, 0};
        while (*p != '>') {
            p = skip_ws(p);
            unsigned long v;
            if (!strncmp(p, "size", 4)) {
                p = skip_ws(p + 4);
                if (*p++ != '=' || parse_uint(&p, &v)) return -1;
                d.size = (uint32_t)v;
            } else if (!strncmp(p, "stride", 6)) {
                p = skip_ws(p + 6);
                if (*p++ != '=' || parse_uint(&p, &v)) return -1;
                d.stride = (uint32_t)v;
            } else {
                return -1;
            }
            p = skip_ws(p);
            if (*p == ',') ++p;
        }
        ++p;
        if (n >= MAX_DIM) return -1;
        dims[n++] = d;
    }
    *ndim = n;
    *pp = p;
    return 0;
}

/* Parse the zero-padding list [<const_pad_before=..,const_pad_after=..>,...]. */
static int parse_pads(const char **pp, struct pad *pads, int *npad) {
    const char *p = skip_ws(*pp);
    if (*p != '[') return -1;
    ++p;
    int n = 0;
    for (;;) {
        p = skip_ws(p);
        if (*p == ']') { ++p; break; }
        if (*p == ',') { ++p; continue; }
        if (*p != '<') return -1;
        ++p;
        struct pad d = {0, 0};
        while (*p != '>') {
            p = skip_ws(p);
            unsigned long v;
            if (!strncmp(p, "const_pad_before", 16)) {
                p = skip_ws(p + 16);
                if (*p++ != '=' || parse_uint(&p, &v)) return -1;
                d.before = (uint32_t)v;
            } else if (!strncmp(p, "const_pad_after", 15)) {
                p = skip_ws(p + 15);
                if (*p++ != '=' || parse_uint(&p, &v)) return -1;
                d.after = (uint32_t)v;
            } else {
                return -1;
            }
            p = skip_ws(p);
            if (*p == ',') ++p;
        }
        ++p;
        if (n >= MAX_DIM) return -1;
        pads[n++] = d;
    }
    *npad = n;
    *pp = p;
    return 0;
}

/* Byte width of the element type in "memref<...xT>". */
static int memref_elem_bytes(const char *p, const char *end, uint32_t *out) {
    const char *open = strstr(p, "memref<");
    if (!open || open >= end) return -1;
    const char *close = memchr(open, '>', (size_t)(end - open));
    if (!close) return -1;
    const char *t = close;
    while (t > open && t[-1] != 'x' && t[-1] != '<') --t;
    unsigned bits = 0;
    if (*t == 'i' || *t == 'f') bits = (unsigned)strtoul(t + 1, NULL, 10);
    else if (!strncmp(t, "bf16", 4)) bits = 16;
    if (bits == 0 || bits % 8) return -1;
    *out = bits / 8;
    return 0;
}

/* aie.buffer(%tile) {address=.., mem_bank=..} : memref<..> */
static int parse_buffer(struct model *m, const char *sym, const char *p) {
    if (m->n_buf >= MAX_BUFS) return fail("too many buffers");
    struct buffer *b = &m->bufs[m->n_buf];
    snprintf(b->sym, sizeof b->sym, "%s", sym);
    char tsym[MAX_SYM];
    if (parse_sym(&p, tsym, sizeof tsym)) return fail("buffer %s: missing tile", sym);
    if (tile_lookup(m, tsym, &b->col, &b->row)) return fail("buffer %s: unknown tile %s", sym, tsym);
    const char *body, *bend;
    int rc = attr_block(p, &body, &bend);
    if (rc < 0) return fail("buffer %s: unbalanced attribute block", sym);
    long addr = 0;
    if (rc != 0 || attr_uint(body, bend, "address", &addr)) return fail("buffer %s: missing address", sym);
    const char *init = strstr(body, "initial_value");
    if (init && init < bend) return fail("buffer %s: initial_value is not supported", sym);
    if (addr < 0) return fail("buffer %s: negative address", sym);
    b->addr = (uint64_t)addr;
    ++m->n_buf;
    return 0;
}

/* aie.lock(%tile, id) {init=..} */
static int parse_lock(struct model *m, const char *sym, const char *p) {
    if (m->n_lock >= MAX_LOCKS) return fail("too many locks");
    struct lock *l = &m->locks[m->n_lock];
    snprintf(l->sym, sizeof l->sym, "%s", sym);
    char tsym[MAX_SYM];
    if (parse_sym(&p, tsym, sizeof tsym)) return fail("lock %s: missing tile", sym);
    if (tile_lookup(m, tsym, &l->col, &l->row)) return fail("lock %s: unknown tile %s", sym, tsym);
    if (expect(&p, ',')) return fail("lock %s: missing id", sym);
    unsigned long id;
    if (parse_uint(&p, &id)) return fail("lock %s: bad id", sym);
    l->id = (int)id;
    const char *body, *bend;
    long init = 0;
    if (attr_block(p, &body, &bend) == 0 && attr_uint(body, bend, "init", &init) == 0) l->has_init = 1;
    if (l->has_init && (init < 0 || init > 63)) return fail("lock %s: init %ld is out of range", sym, init);
    l->init = (int)init;
    ++m->n_lock;
    return 0;
}

/* aie.dma_bd(%buf : memref<..>, off, len) {bd_id=.., next_bd_id=..} or with a
 * dimension list. */
static int parse_dma_bd(struct bd *bd, struct model *m, const char *p,
                        const char *end) {
    char bsym[MAX_SYM];
    if (parse_sym(&p, bsym, sizeof bsym)) return fail("dma_bd: missing buffer");
    struct buffer *buf = NULL;
    for (int i = 0; i < m->n_buf; ++i)
        if (!strcmp(m->bufs[i].sym, bsym)) { buf = &m->bufs[i]; break; }
    if (!buf) return fail("dma_bd: unknown buffer %s", bsym);
    if (expect(&p, ':')) return fail("dma_bd: missing ':' before memref");
    if (memref_elem_bytes(p, end, &bd->elem_bytes))
        return fail("dma_bd: unsupported memref element type");
    const char *close = memchr(p, '>', (size_t)(end - p));
    if (!close) return fail("dma_bd: unterminated memref");
    p = close + 1;
    unsigned long off, len;
    if (expect(&p, ',') || parse_uint(&p, &off)) return fail("dma_bd: missing offset");
    if (expect(&p, ',') || parse_uint(&p, &len)) return fail("dma_bd: bad length");
    bd->base = buf->addr + (uint64_t)off * bd->elem_bytes;
    bd->len = (uint32_t)(len * bd->elem_bytes);
    if (!buf->external) { bd->buf_col = buf->col; bd->buf_row = buf->row; bd->has_buf_tile = 1; }
    p = skip_ws(p);
    if (*p == ',') {
        ++p;
        if (parse_dims(&p, bd->dim, &bd->ndim)) return fail("dma_bd: bad dimension list");
        p = skip_ws(p);
        if (*p == ',') {
            ++p;
            if (parse_pads(&p, bd->pad, &bd->npad)) return fail("dma_bd: bad padding list");
        }
    }
    const char *body, *bend;
    if (attr_block(p, &body, &bend) == 0) {
        long v;
        if (attr_uint(body, bend, "bd_id", &v) == 0) bd->bd_id = (uint32_t)v;
        if (attr_uint(body, bend, "next_bd_id", &v) == 0) { bd->next_bd_id = (uint32_t)v; bd->has_next = 1; }
        if (attr_uint(body, bend, "burst_length", &v) == 0) bd->burst_length = (int)v;
        if (attr_uint(body, bend, "pkt_type", &v) == 0) { bd->pkt_type = (int)v; bd->has_packet = 1; }
        if (attr_uint(body, bend, "pkt_id", &v) == 0) { bd->pkt_id = (int)v; bd->has_packet = 1; }
    }
    bd->used = 1;
    return 0;
}

/* Walk one aie.mem / aie.memtile_dma / aie.shim_dma region and build the block
 * graph. Blocks are introduced by the region entry and by each ^bb label. */
static int parse_chain_region(struct model *m, const char *p, const char *end,
                              unsigned col, unsigned row, int kind) {
    if (m->n_region >= MAX_REGIONS) return fail("too many DMA regions");
    struct region *reg = &m->regions[m->n_region++];
    reg->used = 1; reg->col = col; reg->row = row; reg->kind = kind;
    /* Map "^bbN" to a block index. Block 0 is the region entry. */
    for (int i = 0; i < MAX_BLOCKS; ++i) reg->label[i] = -1;
    /* Block 0 is the region entry block. */
    reg->blk[0].used = 1;
    reg->n_blk = 1;
    int cur = 0;
    struct bd curbd;
    int have_bd = 0;
    int pending_pkt = 0, pending_type = 0, pending_id = 0;
    struct bd locks = {0};
    const char *r = p;
    while (r < end) {
        const char *nl = memchr(r, '\n', (size_t)(end - r));
        const char *le = nl ? nl : end;
        const char *t = skip_ws(r);
        {
            /* Only strip a leading SSA definition ("%name = aie.op(...)").
             * Lines whose operands contain '=' (attribute blocks) must not be
             * rewritten. */
            const char *eq = memchr(r, '=', (size_t)(le - r));
            int clean = eq != NULL;
            for (const char *z = r; clean && z < eq; ++z)
                if (*z == '(' || *z == ')' || *z == ',' || *z == '<' || *z == '>') clean = 0;
            if (clean && eq && *skip_ws(eq + 1) == 'a') t = skip_ws(eq + 1);
        }
        if (*t == '^') {
            /* ^bbN:  // preds */
            const char *u = t + 1;
            if (u[0] == 'b' && u[1] == 'b') {
                unsigned long n;
                const char *v = u + 2;
                if (!parse_uint(&v, &n) && n < MAX_BLOCKS) {
                    if (cur >= 0 && have_bd) { reg->blk[cur].has_bd = 1; reg->blk[cur].bd = curbd; have_bd = 0; }
                    pending_pkt = 0;
                    memset(&locks, 0, sizeof locks);
                    if (reg->label[n] < 0) {
                        if (reg->n_blk >= MAX_BLOCKS) return fail("too many DMA blocks");
                        reg->label[n] = reg->n_blk;
                        reg->blk[reg->n_blk].used = 1;
                        ++reg->n_blk;
                    }
                    cur = reg->label[n];
                }
            }
        } else if (!strncmp(t, "aie.dma_bd(", 11)) {
            if (have_bd) return fail("DMA block has more than one dma_bd");
            memset(&curbd, 0, sizeof curbd);
            if (parse_dma_bd(&curbd, m, t + 11, le)) return -1;
            curbd.has_acq = locks.has_acq; curbd.acq_en = locks.acq_en;
            curbd.acq_id = locks.acq_id; curbd.acq_val = locks.acq_val;
            curbd.has_rel = locks.has_rel; curbd.rel_id = locks.rel_id; curbd.rel_val = locks.rel_val;
            if (pending_pkt) {
                curbd.has_packet = 1; curbd.pkt_type = pending_type; curbd.pkt_id = pending_id;
                pending_pkt = 0;
            }
            have_bd = 1;
        } else if (!strncmp(t, "aie.dma_bd_packet(", 18)) {
            const char *u = t + 18;
            unsigned long typ, id;
            if (parse_uint(&u, &typ) || expect(&u, ',') || parse_uint(&u, &id))
                return fail("dma_bd_packet: bad operands");
            if (have_bd) {
                curbd.has_packet = 1; curbd.pkt_type = (int)typ; curbd.pkt_id = (int)id;
            } else {
                pending_pkt = 1; pending_type = (int)typ; pending_id = (int)id;
            }
        } else if (!strncmp(t, "aie.use_lock(", 13)) {
            char lsym[MAX_SYM];
            const char *u = t + 13;
            if (parse_sym(&u, lsym, sizeof lsym)) return fail("use_lock: missing lock");
            if (expect(&u, ',')) return fail("use_lock: missing mode");
            u = skip_ws(u);
            int is_rel = !strncmp(u, "Release", 7);
            int is_acq_ge = !strncmp(u, "AcquireGreaterEqual", 19);
            int is_acq = !strncmp(u, "Acquire", 7);
            if (!is_rel && !is_acq) return fail("use_lock: unknown mode");
            while (*u && *u != ',' && *u != ')') ++u;
            unsigned long val = 1;
            if (*u == ',') { ++u; if (parse_uint(&u, &val)) return fail("use_lock: bad value"); }
            struct lock *l = find_lock(m, lsym);
            if (!l) return fail("use_lock: unknown lock %s", lsym);
            int local = l->id;
            if (kind == 1) {
                int side = memtile_neighbour(col, row, l->col, l->row);
                if (side < 0) return fail("use_lock: lock %s is not reachable from memtile", lsym);
                local += side * MEMTILE_LOCKS;
            }
            const char *ae = strstr(u, "acq_en");
            int acq_en = !(ae && ae < le && strstr(ae, "false") && strstr(ae, "false") < le);
            struct bd *dst = have_bd ? &curbd : &locks;
            if (is_acq) {
                dst->acq_en = acq_en; dst->acq_id = local;
                dst->acq_val = is_acq_ge ? -(int)val : (int)val;
                dst->has_acq = 1;
            } else {
                dst->rel_id = local; dst->rel_val = (int)val; dst->has_rel = 1;
            }
        } else if (!strncmp(t, "aie.next_bd", 11)) {
            const char *u = t + 11;
            if (expect(&u, '^') == 0) {
                /* next_bd ^bbN */
                if (u[0] == 'b' && u[1] == 'b') {
                    unsigned long n;
                    const char *v = u + 2;
                    if (!parse_uint(&v, &n) && n < MAX_BLOCKS && cur >= 0 && reg->blk[cur].nsucc < 8)
                        reg->blk[cur].succ[reg->blk[cur].nsucc++] = (int)n;
                }
            }
        } else if (!strncmp(t, "aie.dma_start(", 14)) {
            /* aie.dma_start(S2MM, ch, ^bbEntry, ^bbExit) */
            const char *u = t + 14;
            u = skip_ws(u);
            int dir;
            if (!strncmp(u, "S2MM", 4)) { dir = 0; u += 4; }
            else if (!strncmp(u, "MM2S", 4)) { dir = 1; u += 4; }
            else return fail("dma_start: unknown direction");
            if (expect(&u, ',')) return fail("dma_start: missing channel");
            unsigned long ch;
            if (parse_uint(&u, &ch)) return fail("dma_start: bad channel");
            int entry = -1, exit = -1;
            /* two labels: entry then exit */
            for (int k = 0; k < 2; ++k) {
                while (*u && *u != '^') ++u;
                if (*u != '^') break;
                ++u;
                if (u[0] == 'b' && u[1] == 'b') {
                    unsigned long n; const char *v = u + 2;
                    if (!parse_uint(&v, &n)) { if (k == 0) entry = (int)n; else exit = (int)n; }
                }
            }
            /* The dma_start terminator's successors are the entry and exit
             * blocks; both become edges from the current block. */
            if (cur >= 0 && reg->blk[cur].nsucc < 8) {
                if (entry >= 0) reg->blk[cur].succ[reg->blk[cur].nsucc++] = entry;
                if (exit >= 0 && reg->blk[cur].nsucc < 8) reg->blk[cur].succ[reg->blk[cur].nsucc++] = exit;
            }
            long repeat = 0;
            const char *rp = strstr(u, "repeat_count");
            if (rp && rp < le) {
                const char *v = skip_ws(rp + 12);
                if (*v == '=') { ++v; unsigned long n; if (!parse_uint(&v, &n)) repeat = (long)n; }
            }
            if (reg->n_start < MAX_BLOCKS) {
                reg->start[reg->n_start].dir = dir;
                reg->start[reg->n_start].ch = (int)ch;
                reg->start[reg->n_start].entry = entry;
                reg->start[reg->n_start].repeat = (int)repeat;
                reg->start[reg->n_start].block = cur;
                ++reg->n_start;
            }
        }
        if (!nl) break;
        r = nl + 1;
    }
    if (cur >= 0 && have_bd) { reg->blk[cur].has_bd = 1; reg->blk[cur].bd = curbd; }
    return 0;
}

/* Resolve every next_bd target label to a block index (they are 1-based label
 * numbers, but block 0 is the entry, so store label numbers directly and
 * translate during the walk). */

/* MLIR-AIE's getOrderedChainOfBlocks: insert the entry block, then pop from a
 * LIFO worklist, inserting each unseen successor. Returns the visited order. */
static int ordered_blocks(const struct region *reg, int *order, int *n_order) {
    int seen[MAX_BLOCKS] = {0};
    int work[MAX_BLOCKS];
    int wtop = 0;
    int n = 0;
    if (reg->n_blk == 0) { *n_order = 0; return 0; }
    seen[0] = 1; order[n++] = 0; work[wtop++] = 0;
    while (wtop > 0) {
        int b = work[--wtop];
        const struct block *blk = &reg->blk[b];
        for (int i = 0; i < blk->nsucc; ++i) {
            /* succ[] holds a ^bb label number; map it to a block index. */
            int lbl = blk->succ[i];
            int idx = (lbl >= 0 && lbl < MAX_BLOCKS) ? reg->label[lbl] : -1;
            if (idx < 0 || idx >= reg->n_blk) continue;
            if (!seen[idx]) { seen[idx] = 1; order[n++] = idx; work[wtop++] = idx; }
        }
    }
    *n_order = n;
    return 0;
}

static const struct amsel *find_amsel(const struct sb *sb, const char *sym) {
    for (int i = 0; i < sb->n_amsel; ++i)
        if (!strcmp(sb->amsel[i].sym, sym)) return &sb->amsel[i];
    return NULL;
}

/* Parse the ops in a switchbox, shim_switchbox, or shim_mux region. */
static int parse_switchbox(struct sb *sb, const char *p, const char *end) {
    int rule_type = -1, rule_num = 0, rule_slot = 0;
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        const char *le = nl ? nl : end;
        const char *t = skip_ws(p);
        char def[MAX_SYM] = {0};
        const char *eq = memchr(p, '=', (size_t)(le - p));
        if (*t == '%' && eq) {
            const char *sp = t;
            if (parse_sym(&sp, def, sizeof def) || expect(&sp, '=')) return fail("switchbox: bad definition");
            t = skip_ws(sp);
        }
        if (!strncmp(t, "aie.connect<", 12)) {
            const char *u = t + 12;
            int st, sn, dt, dn;
            if (parse_wire(&u, &st, &sn)) return fail("connect: bad source wire");
            if (expect(&u, ',')) return fail("connect: missing dest");
            if (parse_wire(&u, &dt, &dn)) return fail("connect: bad dest wire");
            if (sb->n_conn >= MAX_CONN) return fail("switchbox: too many connections");
            sb->conn[sb->n_conn++] = (struct conn){st, sn, dt, dn};
        } else if (!strncmp(t, "aie.amsel<", 10)) {
            const char *u = t + 10;
            unsigned long arb, msel;
            if (parse_uint(&u, &arb) || expect(&u, '>') || expect(&u, '(') || parse_uint(&u, &msel))
                return fail("amsel: bad operands");
            if (!def[0] || sb->n_amsel >= 64) return fail("amsel: missing result or too many");
            struct amsel *a = &sb->amsel[sb->n_amsel++];
            snprintf(a->sym, sizeof a->sym, "%s", def);
            a->arbiter = (int)arb; a->msel = (int)msel;
        } else if (!strncmp(t, "aie.masterset(", 14)) {
            const char *u = t + 14;
            int dt, dn;
            if (parse_wire(&u, &dt, &dn)) return fail("masterset: bad wire");
            int mask = 0, arb = -1;
            while (expect(&u, ',') == 0) {
                char asym[MAX_SYM];
                if (parse_sym(&u, asym, sizeof asym)) return fail("masterset: bad amsel");
                const struct amsel *a = find_amsel(sb, asym);
                if (!a) return fail("masterset: unknown amsel %s", asym);
                arb = a->arbiter; mask |= 1 << a->msel;
            }
            if (expect(&u, ')')) return fail("masterset: missing ')'");
            const char *body, *bend;
            int keep = 1, has_keep = 0;
            if (attr_block(u, &body, &bend) == 0) {
                const char *k = strstr(body, "keep_pkt_header");
                if (k && k < bend) { has_keep = 1; keep = strstr(k, "true") && strstr(k, "true") < bend; }
            }
            if (arb < 0) return fail("masterset: no amsel");
            if (sb->n_master >= 64) return fail("switchbox: too many mastersets");
            sb->master[sb->n_master++] = (struct master){dt, dn, mask, arb, keep, has_keep};
        } else if (!strncmp(t, "aie.packet_rules(", 17)) {
            const char *u = t + 17;
            if (parse_wire(&u, &rule_type, &rule_num)) return fail("packet_rules: bad wire");
            rule_slot = 0;
        } else if (!strncmp(t, "aie.rule(", 9)) {
            const char *u = t + 9;
            unsigned long mask, value;
            char asym[MAX_SYM];
            if (rule_type < 0 || parse_uint(&u, &mask) || expect(&u, ',') || parse_uint(&u, &value) ||
                expect(&u, ',') || parse_sym(&u, asym, sizeof asym))
                return fail("rule: bad operands");
            const struct amsel *a = find_amsel(sb, asym);
            if (!a) return fail("rule: unknown amsel %s", asym);
            if (sb->n_rule >= 256) return fail("switchbox: too many packet rules");
            sb->rule[sb->n_rule++] = (struct rule){rule_type, rule_num, rule_slot++, (int)value,
                                                   (int)mask, a->msel, a->arbiter};
        }
        if (!nl) break;
        p = nl + 1;
    }
    return 0;
}

/* Extract the (col,row) a switchbox symbol refers to, e.g. %switchbox_0_2. */
static int sb_location(const char *sym, unsigned *col, unsigned *row) {
    const char *p = strrchr(sym, '_');
    if (!p) return -1;
    const char *rowstart = p + 1;
    /* find the previous underscore */
    const char *q = p;
    while (q > sym && q[-1] != '_') --q;
    if (q == sym) return -1;
    unsigned long r, c;
    const char *rp = rowstart;
    if (parse_uint(&rp, &r)) return -1;
    const char *cp = q;
    if (parse_uint(&cp, &c)) return -1;
    *col = (unsigned)c; *row = (unsigned)r;
    return 0;
}

/* ------------------------------------------------------------------ */
/* The top-level line scanner. */

/* Find the end of a brace-delimited region that starts at the '{' pointed to
 * by lb. Returns the position of the matching '}', or NULL. */
static const char *region_close(const char *lb, const char *end) {
    int depth = 0;
    for (const char *q = lb; q < end; ++q) {
        if (*q == '{') ++depth;
        else if (*q == '}') { if (--depth == 0) return q; }
    }
    return NULL;
}

static int parse_ir(struct model *m, const char *s, size_t size) {
    const char *end = s + size;
    const char *p = s;
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        const char *line_end = nl ? nl : end;
        const char *t = skip_ws(p);
        /* A definition line is "%name = aie.op(...)"; skip past the
         * assignment so the dispatch below sees the op keyword. Lines with no
         * '=' (aie.device, aie.flow, ...) are matched at t directly. */
        const char *stmt = t;
        {
            const char *eq = memchr(p, '=', (size_t)(line_end - p));
            if (eq) stmt = skip_ws(eq + 1);
        }

        if (!strncmp(stmt, "aie.tile(", 9)) {
            /* capture the SSA name before aie.tile: "%name = aie.tile(col, row)" */
            char sym[MAX_SYM] = {0};
            const char *eq = memchr(p, '=', (size_t)(line_end - p));
            if (eq) {
                const char *sp = p;
                if (!parse_sym(&sp, sym, sizeof sym)) {
                    const char *u = stmt + 9;
                    unsigned long c, r;
                    if (parse_uint(&u, &c) || expect(&u, ',') || parse_uint(&u, &r))
                        return fail("tile %s: bad coordinates", sym);
                    if (add_tile(m, sym, (unsigned)c, (unsigned)r)) return -1;
                }
            }
        } else if (!strncmp(stmt, "aie.buffer(", 11)) {
            char sym[MAX_SYM] = {0};
            const char *sp = p;
            if (!parse_sym(&sp, sym, sizeof sym) && expect(&sp, '=') == 0) {
                const char *u = stmt + 11;
                if (parse_buffer(m, sym, u)) return -1;
            }
        } else if (!strncmp(stmt, "aie.external_buffer", 19)) {
            char sym[MAX_SYM] = {0};
            const char *sp = p;
            if (parse_sym(&sp, sym, sizeof sym) || expect(&sp, '=')) return fail("external_buffer: missing result");
            if (m->n_buf >= MAX_BUFS) return fail("too many buffers");
            struct buffer *eb = &m->bufs[m->n_buf++];
            memset(eb, 0, sizeof *eb);
            snprintf(eb->sym, sizeof eb->sym, "%s", sym);
            eb->external = 1;
            const char *body, *bend;
            long addr;
            if (attr_block(stmt + 19, &body, &bend) == 0 && attr_uint(body, bend, "address", &addr) == 0)
                eb->addr = (uint64_t)addr;
        } else if (!strncmp(stmt, "aie.configure_cascade(", 22)) {
            const char *u = stmt + 22;
            char tsym[MAX_SYM];
            int in, out;
            if (parse_sym(&u, tsym, sizeof tsym) || expect(&u, ',')) return fail("configure_cascade: missing tile");
            u = skip_ws(u);
            if (!strncmp(u, "North", 5)) { in = 0; u += 5; }
            else if (!strncmp(u, "West", 4)) { in = 1; u += 4; }
            else return fail("configure_cascade: input must be North or West");
            if (expect(&u, ',')) return fail("configure_cascade: missing output");
            u = skip_ws(u);
            if (!strncmp(u, "South", 5)) out = 0;
            else if (!strncmp(u, "East", 4)) out = 1;
            else return fail("configure_cascade: output must be South or East");
            if (m->n_cascade >= MAX_CASCADES) return fail("too many cascade configurations");
            struct cascade *cc = &m->cascade[m->n_cascade++];
            if (tile_lookup(m, tsym, &cc->col, &cc->row) || tile_kind(cc->row) != 2)
                return fail("configure_cascade: %s is not a compute tile", tsym);
            cc->input = in; cc->output = out;
        } else if (!strncmp(stmt, "aie.lock(", 9)) {
            char sym[MAX_SYM] = {0};
            const char *sp = p;
            if (!parse_sym(&sp, sym, sizeof sym) && expect(&sp, '=') == 0) {
                const char *u = stmt + 9;
                if (parse_lock(m, sym, u)) return -1;
            }
        } else if (!strncmp(stmt, "aie.core(", 9)) {
            const char *u = stmt + 9;
            char tsym[MAX_SYM];
            if (parse_sym(&u, tsym, sizeof tsym)) return fail("core: missing tile");
            {
                unsigned c, r;
                if (tile_lookup(m, tsym, &c, &r)) return fail("core: unknown tile %s", tsym);
                if (tile_kind(r) != 2) return fail("core: %s is not a compute tile", tsym);
                if (m->n_core >= MAX_CORES) return fail("too many cores");
                m->core[m->n_core++] = (struct core_tile){c, r};
            }
        } else if (!strncmp(stmt, "aie.mem(", 8) || !strncmp(stmt, "aie.memtile_dma(", 16) ||
                   !strncmp(stmt, "aie.shim_dma(", 13)) {
            int is_mem = !strncmp(stmt, "aie.mem(", 8);
            const char *u = stmt + (is_mem ? 8 : (!strncmp(stmt, "aie.memtile_dma(", 16) ? 16 : 13));
            char tsym[MAX_SYM];
            if (parse_sym(&u, tsym, sizeof tsym)) return fail("dma region: missing tile");
            unsigned c, r;
            if (tile_lookup(m, tsym, &c, &r)) return fail("dma region: unknown tile %s", tsym);
            int kind = tile_kind(r);
            if ((is_mem && kind != 2) || (!is_mem && !strncmp(stmt, "aie.memtile_dma(", 16) && kind != 1) ||
                (!strncmp(stmt, "aie.shim_dma(", 13) && kind != 0))
                return fail("DMA region is attached to the wrong tile type");
            /* The region body spans to the matching close brace on its own
             * line. Find "{" then scan to the line that is just "}". */
            const char *lb = memchr(p, '{', (size_t)((nl ? nl : end) - p));
            if (!lb) { if (!nl) break; p = nl + 1; continue; }
            const char *body = lb + 1;
            const char *region_end = region_close(lb, end);
            if (!region_end) return fail("dma region: unbalanced braces");
            if (parse_chain_region(m, body, region_end, c, r, kind)) return -1;
            p = region_end + 1;
            continue;
        } else if (!strncmp(stmt, "aie.switchbox(", 14) || !strncmp(stmt, "aie.shim_mux(", 13) ||
                   !strncmp(stmt, "aie.shim_switchbox(", 19)) {
            int is_mux = !strncmp(stmt, "aie.shim_mux(", 13);
            int is_shim_sb = !strncmp(stmt, "aie.shim_switchbox(", 19);
            const char *u = stmt + (is_mux ? 13 : (is_shim_sb ? 19 : 14));
            char tsym[MAX_SYM];
            if (parse_sym(&u, tsym, sizeof tsym)) return fail("switchbox: missing symbol");
            unsigned c, r;
            if (tile_lookup(m, tsym, &c, &r) && sb_location(tsym, &c, &r))
                return fail("switchbox %s: unknown location", tsym);
            if (m->n_sb >= MAX_SB) return fail("too many switchboxes");
            struct sb *sb = &m->sb[m->n_sb++];
            sb->used = 1; sb->col = c; sb->row = r; sb->type = is_mux ? SB_SHIM_MUX : (is_shim_sb ? SB_SHIM_SWITCHBOX : SB_SWITCHBOX);
            if (is_shim_sb) sb->row = 0;
            const char *lb = strchr(p, '{');
            if (!lb) { if (!nl) break; p = nl + 1; continue; }
            const char *body = lb + 1;
            const char *region_end = region_close(lb, end);
            if (!region_end) return fail("switchbox: unbalanced braces");
            if (parse_switchbox(sb, body, region_end)) return -1;
            p = region_end + 1;
            continue;
        }

        if (!nl) break;
        p = nl + 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Lowering: physical IR model -> CDO commands. */

static uint32_t field(uint32_t v, int lsb, uint32_t mask) { return (v << lsb) & mask; }

/* ---- DMA buffer descriptors ---- */

/* XAie_DmaSetMultiDimAddr after AIERT's conversion: dimensions are reversed so
 * the innermost access pattern is libxaie dimension 0. The innermost size and
 * outer strides are scaled from elements to 32-bit words. */
struct bd_dims { uint32_t step[MAX_DIM], wrap[MAX_DIM]; uint32_t before[MAX_DIM], after[MAX_DIM]; };

static int bd_dims(const struct bd *bd, int max_dims, struct bd_dims *d) {
    for (int i = 0; i < MAX_DIM; ++i) { d->step[i] = 1; d->wrap[i] = 0; d->before[i] = d->after[i] = 0; }
    if (bd->ndim > max_dims) return fail("dma_bd %u: %d dimensions exceed tile limit %d", bd->bd_id, bd->ndim, max_dims);
    for (int i = 0; i < bd->ndim; ++i) {
        int j = bd->ndim - i - 1;
        uint32_t stride, size;
        if (j > 0) {
            stride = bd->dim[i].stride * bd->elem_bytes / 4;
            size = bd->dim[i].size;
        } else {
            stride = bd->dim[i].stride;
            size = bd->dim[i].size * bd->elem_bytes / 4;
        }
        d->step[j] = stride ? stride : 1;
        d->wrap[j] = size;
    }
    if (bd->npad > 3) return fail("dma_bd %u: too many padding dimensions", bd->bd_id);
    for (int i = 0; i < bd->npad; ++i) {
        int j = bd->npad - i - 1;
        uint32_t scale_num = j > 0 ? 4 : bd->elem_bytes;
        d->before[j] = bd->pad[i].before * scale_num / 4;
        d->after[j] = bd->pad[i].after * scale_num / 4;
    }
    return 0;
}

static uint32_t lock_word(const struct bd *bd, int rel_val_lsb, uint32_t rel_val_mask,
                          int rel_id_lsb, uint32_t rel_id_mask, int acq_en_lsb,
                          int acq_val_lsb, uint32_t acq_val_mask, uint32_t acq_id_mask) {
    uint32_t w = 0;
    if (bd->has_acq) {
        w |= field((uint32_t)bd->acq_en, acq_en_lsb, 1u << acq_en_lsb) |
             field((uint32_t)bd->acq_val, acq_val_lsb, acq_val_mask) |
             field((uint32_t)bd->acq_id, 0, acq_id_mask);
    }
    if (bd->has_rel) {
        w |= field((uint32_t)bd->rel_val, rel_val_lsb, rel_val_mask) |
             field((uint32_t)bd->rel_id, rel_id_lsb, rel_id_mask);
    }
    return w;
}

/* Memory tile BD: XAIE2PGBL_MEM_TILE_MODULE_DMA_BD0_0..7. */
static int emit_mem_bd(struct buf *b, uint64_t addr, const struct bd *bd) {
    struct bd_dims d;
    if (bd_dims(bd, 4, &d)) return -1;
    uint32_t w[8] = {0};
    w[0] = field((uint32_t)bd->has_packet, 31, 0x80000000) |
           field((uint32_t)bd->pkt_type, 28, 0x70000000) |
           field((uint32_t)bd->pkt_id, 23, 0x0f800000) |
           field(bd->len >> 2, 0, 0x1ffff);
    w[1] = field(d.before[0], 26, 0xfc000000) |
           field(bd->next_bd_id, 20, 0x03f00000) |
           field((uint32_t)bd->has_next, 19, 0x00080000) |
           field((uint32_t)(bd->base >> 2), 0, 0x7ffff);
    w[2] = field(d.wrap[0], 17, 0x07fe0000) | field(d.step[0] - 1, 0, 0x1ffff);
    w[3] = field(d.before[1], 27, 0xf8000000) | field(d.wrap[1], 17, 0x07fe0000) |
           field(d.step[1] - 1, 0, 0x1ffff);
    w[4] = field(d.before[2], 27, 0x78000000) | field(d.wrap[2], 17, 0x07fe0000) |
           field(d.step[2] - 1, 0, 0x1ffff);
    w[5] = field(d.after[2], 28, 0xf0000000) | field(d.after[1], 23, 0x0f800000) |
           field(d.after[0], 17, 0x007e0000) | field(d.step[3] - 1, 0, 0x1ffff);
    w[7] = 0x80000000u | lock_word(bd, 24, 0x7f000000, 16, 0x00ff0000, 15, 8, 0x7f00, 0xff);
    return dma_write(b, addr, w, 8);
}

/* Shim NOC BD: XAIE2PGBL_NOC_MODULE_DMA_BD0_0..7. A missing burst length uses
 * the largest NPU2 burst, 512 bytes (encoding 3). */
static int emit_shim_bd(struct buf *b, uint64_t addr, const struct bd *bd) {
    struct bd_dims d;
    if (bd_dims(bd, 3, &d)) return -1;
    uint32_t burst;
    switch (bd->burst_length) {
    case 0: case 512: burst = 3; break;
    case 64: burst = 0; break;
    case 128: burst = 1; break;
    case 256: burst = 2; break;
    default: return fail("dma_bd %u: unsupported burst_length %d", bd->bd_id, bd->burst_length);
    }
    uint32_t w[8] = {0};
    w[0] = bd->len >> 2;
    w[1] = (uint32_t)bd->base & 0xfffffffcu;
    w[2] = field((uint32_t)bd->has_packet, 30, 0x40000000) |
           field((uint32_t)bd->pkt_id, 19, 0x00f80000) |
           field((uint32_t)bd->pkt_type, 16, 0x00070000) |
           field((uint32_t)(bd->base >> 32), 0, 0xffff);
    w[3] = field(d.wrap[0], 20, 0x3ff00000) | field(d.step[0] - 1, 0, 0xfffff);
    w[4] = field(burst, 30, 0xc0000000) | field(d.wrap[1], 20, 0x3ff00000) |
           field(d.step[1] - 1, 0, 0xfffff);
    w[5] = field(d.step[2] - 1, 0, 0xfffff);
    w[7] = field((uint32_t)bd->next_bd_id, 27, 0x78000000) |
           field((uint32_t)bd->has_next, 26, 0x04000000) | 0x02000000u |
           lock_word(bd, 18, 0x01fc0000, 13, 0x1e000, 12, 5, 0xfe0, 0xf);
    return dma_write(b, addr, w, 8);
}

/* Compute tile BD: XAIE2PGBL_MEMORY_MODULE_DMA_BD0_0..5. */
static int emit_core_bd(struct buf *b, uint64_t addr, const struct bd *bd) {
    struct bd_dims d;
    if (bd_dims(bd, 3, &d)) return -1;
    if (bd->npad) return fail("dma_bd %u: compute tile DMA has no padding", bd->bd_id);
    uint32_t w[6] = {0};
    w[0] = field((uint32_t)(bd->base >> 2), 14, 0x0fffc000) | field(bd->len >> 2, 0, 0x3fff);
    w[1] = field((uint32_t)bd->has_packet, 30, 0x40000000) |
           field((uint32_t)bd->pkt_id, 19, 0x00f80000) |
           field((uint32_t)bd->pkt_type, 16, 0x00070000);
    w[2] = field(d.step[1] - 1, 13, 0x03ffe000) | field(d.step[0] - 1, 0, 0x1fff);
    w[3] = field(d.wrap[1], 21, 0x1fe00000) | field(d.wrap[0], 13, 0x001fe000) |
           field(d.step[2] - 1, 0, 0x1fff);
    w[5] = field((uint32_t)bd->next_bd_id, 27, 0x78000000) |
           field((uint32_t)bd->has_next, 26, 0x04000000) | 0x02000000u |
           lock_word(bd, 18, 0x01fc0000, 13, 0x1e000, 12, 5, 0xfe0, 0xf);
    return dma_write(b, addr, w, 6);
}

static int bd_base(int kind) {
    if (kind == 0) return SHIM_DMA_BD0;
    if (kind == 1) return MEM_DMA_BD0;
    return CORE_DMA_BD0;
}

/* Emit a BD for an arbitrary tile/region, using the parsed BD descriptor. */
static int emit_region_bd(struct buf *b, const struct region *reg, struct bd *bd) {
    int kind = reg->kind;
    if (kind == 1 && bd->has_buf_tile) {
        int side = memtile_neighbour(reg->col, reg->row, bd->buf_col, bd->buf_row);
        if (side < 0) return fail("dma_bd %u: buffer is not reachable from memtile", bd->bd_id);
        bd->base += (uint64_t)side * MEMTILE_BYTES;
    }
    uint64_t addr = tile_address(reg->col, reg->row) + bd_base(kind) + (uint64_t)bd->bd_id * 0x20;
    if (kind == 0) return emit_shim_bd(b, addr, bd);
    if (kind == 1) return emit_mem_bd(b, addr, bd);
    return emit_core_bd(b, addr, bd);
}

/* MLIR-AIE's next_bd stores a *label* number, not a block index. Translate. */
static int label_block(const struct region *reg, int lbl) {
    if (lbl >= 0 && lbl < MAX_BLOCKS && reg->label[lbl] >= 0) return reg->label[lbl];
    return -1;
}

static uint32_t channel_ctrl(int kind, int dir, int ch) {
    if (kind == 0) return SHIM_DMA_S2MM_CTRL0 + (uint32_t)dir * 0x10 + (uint32_t)ch * 8;
    /* The memtile packs its six S2MM channels at 0xa0600 then six MM2S
     * channels at 0xa0630, each 8 bytes apart. */
    if (kind == 1) return MEM_DMA_S2MM_CTRL0 + (uint32_t)dir * 0x30 + (uint32_t)ch * MEM_DMA_CH_STRIDE;
    return CORE_DMA_S2MM0 + (uint32_t)dir * 0x10 + (uint32_t)ch * 8;
}

/* AIERTControl::pushToBdQueueAndEnable: XAie_DmaChannelSetStartQueue writes
 * START_BD_ID, REPEAT_COUNT and ENABLE_TOKEN_ISSUE, then XAie_DmaChannelEnable
 * sets the channel enable bit. Shim S2MM channels always issue tokens. */
static int push_start_queue(struct buf *b, const struct region *reg, const struct start *st) {
    int entry = label_block(reg, st->entry);
    if (entry < 0 || !reg->blk[entry].has_bd) return fail("dma_start: entry block has no dma_bd");
    if (st->repeat < 0 || st->repeat > 255) return fail("dma_start: repeat_count %d out of range", st->repeat);
    uint64_t base = tile_address(reg->col, reg->row);
    uint32_t ctrl = channel_ctrl(reg->kind, st->dir, st->ch);
    uint32_t q = field(reg->blk[entry].bd.bd_id, 0, 0x3f) | field((uint32_t)st->repeat, 16, 0x00ff0000);
    if (reg->row == ROW_SHIM && st->dir == 0) q |= 1u << 31;
    int rc = write64(b, base + ctrl + 4, q);
    if (rc) return rc;
    /* XAie_DmaChannelEnable's masked write goes out with a zero mask; the
     * vendor CDOs carry exactly this word, so it is reproduced as is. */
    return mask_write64(b, base + ctrl, 0, 1);
}


/* ---- Stream switch ---- */

/* tile type index into the generated port tables. */
static int ss_kind(unsigned row) {
    int k = tile_kind(row);
    return k < 0 ? 0 : k;
}

static const struct aie2p_ss_port *ss_port(const struct aie2p_ss_port *const tbl[3],
                                           int kind, int type, int num) {
    if (type < 0 || type > 8) return NULL;
    const struct aie2p_ss_port *p = &tbl[kind][type];
    if (num < 0 || (unsigned)num >= p->nports) return NULL;
    return p;
}

/* Master config register offset for (type, num): base + 4*num. */
static int master_config_addr(int kind, int type, int num) {
    const struct aie2p_ss_port *p = ss_port(aie2p_ss_mstr, kind, type, num);
    return p ? (int)p->base + 4 * num : -1;
}

/* Slave config register offset for (type, num): base + 4*num. */
static int slave_config_addr(int kind, int type, int num) {
    const struct aie2p_ss_port *p = ss_port(aie2p_ss_slv, kind, type, num);
    return p ? (int)p->base + 4 * num : -1;
}

/* Slave packet-switch slot register offset: base + 0x10*num + 4*slot. */
static int packet_slot_addr(int kind, int type, int num, int slot) {
    const struct aie2p_ss_port *p = ss_port(aie2p_ss_slot, kind, type, num);
    if (!p || slot < 0 || slot > 3) return -1;
    return (int)p->base + 0x10 * num + 4 * slot;
}

/* _XAie_StreamSwitchConfigureCct: MASTER_ENABLE plus the slave index in
 * CONFIGURATION, then SLAVE_ENABLE. */
static int emit_conn(struct buf *b, unsigned col, unsigned row, const struct conn *c) {
    int kind = ss_kind(row);
    int moff = master_config_addr(kind, c->dst_type, c->dst_num);
    int soff = slave_config_addr(kind, c->src_type, c->src_num);
    if (moff < 0 || soff < 0) return fail("connection uses a port the tile lacks");
    static const uint32_t slave_base[3] = {SHIM_SS_SLV0, MEM_SS_SLV0, CORE_SS_SLV0};
    uint32_t slave_index = ((uint32_t)soff - slave_base[kind]) / 4;
    uint64_t base = tile_address(col, row);
    int rc = write64(b, base + moff, 0x80000000u | field(slave_index, 0, 0x7f));
    if (rc) return rc;
    return write64(b, base + soff, 0x80000000u);
}

static int emit_packet_switch(struct buf *b, unsigned col, unsigned row, const struct sb *sb) {
    int kind = ss_kind(row);
    uint64_t base = tile_address(col, row);
    for (int i = 0; i < sb->n_master; ++i) {
        const struct master *ms = &sb->master[i];
        int moff = master_config_addr(kind, ms->type, ms->num);
        if (moff < 0) return fail("masterset references a port the tile lacks");
        int keep = 1;
        if (ms->type == SS_DMA || (row == 0 && ms->type == SS_SOUTH)) keep = 0;
        if (ms->has_keep) keep = ms->keep;
        uint32_t cfg = field((uint32_t)!keep, 7, 0x80) | field((uint32_t)ms->arbiter, 0, 0x7) |
                       field((uint32_t)ms->mask, 3, 0x78);
        int rc = write64(b, base + moff, 0xc0000000u | cfg);
        if (rc) return rc;
    }
    for (int i = 0; i < sb->n_rule; ++i) {
        const struct rule *r = &sb->rule[i];
        int soff = slave_config_addr(kind, r->src_type, r->src_num);
        int slot = packet_slot_addr(kind, r->src_type, r->src_num, r->slot);
        if (soff < 0 || slot < 0) return fail("packet rule references a port the tile lacks");
        int rc = write64(b, base + soff, 0xc0000000u);
        if (rc) return rc;
        uint32_t val = field((uint32_t)r->pkt_id, 24, 0x1f000000) |
                       field((uint32_t)r->mask, 16, 0x1f0000) | 0x100u |
                       field((uint32_t)r->msel, 4, 0x30) | field((uint32_t)r->arbiter, 0, 0x7);
        rc = write64(b, base + slot, val);
        if (rc) return rc;
    }
    return 0;
}

/* XAie_EnableAieToShimDmaStrmPort and XAie_EnableShimDmaToAieStrmPort select
 * DMA (value 1) in the NOC demux or mux field for the South port. */
static int emit_shim_mux(struct buf *b, unsigned col, const struct sb *sb) {
    uint64_t base = tile_address(col, ROW_SHIM);
    for (int i = 0; i < sb->n_conn; ++i) {
        const struct conn *c = &sb->conn[i];
        if (c->src_type == SS_NORTH) {
            int lsb;
            switch (c->src_num) { case 2: lsb = 4; break; case 3: lsb = 6; break;
                                  case 4: lsb = 8; break; case 5: lsb = 10; break;
                                  default: return fail("shim demux: unsupported South port %d", c->src_num); }
            int rc = mask_write64(b, base + NOC_DEMUX_CONFIG, 3u << lsb, 1u << lsb);
            if (rc) return rc;
        }
        if (c->dst_type == SS_NORTH) {
            int lsb;
            switch (c->dst_num) { case 2: lsb = 8; break; case 3: lsb = 10; break;
                                  case 6: lsb = 12; break; case 7: lsb = 14; break;
                                  default: return fail("shim mux: unsupported South port %d", c->dst_num); }
            int rc = mask_write64(b, base + NOC_MUX_CONFIG, 3u << lsb, 1u << lsb);
            if (rc) return rc;
        }
    }
    return 0;
}

/* ---- init ---- */

/* CORE_CONTROL reset/unreset: the same MASK_WRITE64 twice. */
static int core_reset(struct buf *b, unsigned col, unsigned row, uint32_t val) {
    return mask_write64(b, tile_address(col, row) + CORE_CONTROL, 0x2, val);
}

/* Tile-local lock value register base. Core tiles keep their 16 locks at
 * 0x1f000, memory tiles at 0xc0000 and shim/NOC tiles at 0x14000; the stride
 * between lock ids is 0x10 in every case (XAIE2PGBL_*_LOCK0_VALUE). */
static uint32_t lock_base(int kind) {
    if (kind == 0) return 0x14000;
    if (kind == 1) return 0xc0000;
    return 0x1f000;
}

static int init_locks(struct buf *b, struct model *m) {
    for (int i = 0; i < m->n_lock; ++i) {
        struct lock *l = &m->locks[i];
        int kind = tile_kind(l->row);
        uint64_t addr = tile_address(l->col, l->row) + lock_base(kind) + 0x10u * (uint32_t)l->id;
        if (!l->has_init) continue;
        int rc = write64(b, addr, (uint32_t)l->init);
        if (rc) return rc;
    }
    return 0;
}

/* The shared body of addInitConfig: locks, buffer initializers, BD chains,
 * start queues, then the stream switches. */
static int emit_init(struct buf *b, struct model *m) {
    int rc = emit(b, 0x111, NULL, 0);
    if (rc) return rc;
    /* initLocks: for every compute tile with a core, reset and unreset the
     * core and clear its 16 lock values, in tile order. */
    for (int i = 0; i < m->n_core; ++i) {
        rc = core_reset(b, m->core[i].col, m->core[i].row, 2);
        if (rc) return rc;
        rc = core_reset(b, m->core[i].col, m->core[i].row, 0);
        if (rc) return rc;
        uint64_t base = tile_address(m->core[i].col, m->core[i].row) + lock_base(2);
        for (int l = 0; l < 16; ++l) {
            rc = write64(b, base + 0x10u * (uint32_t)l, 0);
            if (rc) return rc;
        }
    }
    rc = init_locks(b, m);
    if (rc) return rc;
    /* AIERT::addInitConfig visits aie.mem regions, then aie.memtile_dma, then
     * aie.shim_dma. Each region writes its reachable BDs in the reference DFS
     * order, then the start queue of every dma_start in that same order. */
    for (int pass = 2; pass >= 0; --pass) {
        for (int i = 0; i < m->n_region; ++i) {
            struct region *reg = &m->regions[i];
            if (reg->kind != pass) continue;
            int order[MAX_BLOCKS], n_order;
            ordered_blocks(reg, order, &n_order);
            for (int k = 0; k < n_order; ++k) {
                struct block *blk = &reg->blk[order[k]];
                if (!blk->has_bd) continue;
                rc = emit_region_bd(b, reg, &blk->bd);
                if (rc) return rc;
            }
            for (int k = 0; k < n_order; ++k) {
                for (int s = 0; s < reg->n_start; ++s) {
                    if (reg->start[s].block != order[k]) continue;
                    rc = push_start_queue(b, reg, &reg->start[s]);
                    if (rc) return rc;
                }
            }
        }
    }
    /* configureSwitches: switchboxes, then shim muxes, then shim switchboxes. */
    for (int pass = 0; pass < 3; ++pass) {
        for (int i = 0; i < m->n_sb; ++i) {
            struct sb *sb = &m->sb[i];
            if (sb->type != pass) continue;
            if (sb->type == SB_SHIM_MUX) {
                rc = emit_shim_mux(b, sb->col, sb);
                if (rc) return rc;
                continue;
            }
            for (int j = 0; j < sb->n_conn; ++j) {
                rc = emit_conn(b, sb->col, sb->row, &sb->conn[j]);
                if (rc) return rc;
            }
            rc = emit_packet_switch(b, sb->col, sb->row, sb);
            if (rc) return rc;
        }
    }
    /* XAie_CoreConfigAccumulatorControl: input 0 north, 1 west; output 0
     * south, 1 east. */
    for (int i = 0; i < m->n_cascade; ++i) {
        const struct cascade *c = &m->cascade[i];
        rc = write64(b, tile_address(c->col, c->row) + ACCUMULATOR_CONTROL,
                     (uint32_t)(c->input | c->output << 1));
        if (rc) return rc;
    }
    return 0;
}

/* The enable CDO releases every core reset with a single MASK_WRITE64. */
static int emit_enable(struct buf *b, struct model *m) {
    int rc = emit(b, 0x111, NULL, 0);
    if (rc) return rc;
    for (int i = 0; i < m->n_core; ++i) {
        rc = mask_write64(b, tile_address(m->core[i].col, m->core[i].row) + CORE_CONTROL,
                          0x1, 0x1);
        if (rc) return rc;
    }
    return 0;
}

int amdoss_npu_cdo_generate(enum amdoss_npu_cdo_kind kind, const char *mlir,
                            size_t size, void **out, size_t *out_size) {
    if (out) *out = NULL;
    if (out_size) *out_size = 0;
    last_error[0] = 0;
    if (!out || !out_size || !mlir) return -EINVAL;
    if (kind != AMDOSS_NPU_CDO_INIT && kind != AMDOSS_NPU_CDO_ENABLE)
        return fail("unknown CDO kind %d", (int)kind);
    if (size == SIZE_MAX) return -ENOMEM;
    char *copy = malloc(size + 1);
    if (!copy) return -ENOMEM;
    if (size) memcpy(copy, mlir, size);
    copy[size] = '\0';
    struct model *m = calloc(1, sizeof *m);
    if (!m) { free(copy); return -ENOMEM; }
    int rc = parse_ir(m, copy, size);
    if (!rc) {
        struct buf b = {0};
        rc = (kind == AMDOSS_NPU_CDO_INIT) ? emit_init(&b, m) : emit_enable(&b, m);
        if (!rc) rc = finish(&b, out, out_size);
        free(b.v);
    }
    free(m);
    free(copy);
    return rc;
}










