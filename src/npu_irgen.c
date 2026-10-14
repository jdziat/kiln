/* SPDX-License-Identifier: MIT */
#include "amdoss/npu_irgen.h"
#include "npu_pathfinder.h"
#include "npu_placed.h"
#include "npu_resources.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ROWS 7

/* Each FIFO becomes a producer and consumer DMA endpoint. A linked pair shares
 * one memtile ring owned by the larger FIFO element; equal sizes keep the input. */
struct endpoint {
    unsigned tile, owner, depth, unit_bits, units, channel, lock[2], bd[128];
    int shared; /* adjacent compute tiles: no DMA, both cores use owner memory */
    const char *type;
    uint32_t address[128];
    unsigned bank[128];
};
struct lowering {
    struct npu_placed *design;
    struct endpoint ends[NPU_PLACED_FIFOS * 2];
    struct npu_resources resources[NPU_PLACED_TILES];
    struct npu_route_path *paths;
    char *text;
    size_t size, capacity;
    int error;
};

static void print(struct lowering *g, const char *format, ...) {
    if (g->error) return;
    va_list ap, copy;
    va_start(ap, format);
    va_copy(copy, ap);
    int n = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    if (n < 0 || (size_t)n > SIZE_MAX - g->size - 1) {
        g->error = -EOVERFLOW;
    } else if (g->size + (size_t)n + 1 > g->capacity) {
        size_t capacity = g->size + (size_t)n + 1;
        if (capacity <= SIZE_MAX / 2) capacity *= 2;
        char *p = realloc(g->text, capacity);
        if (!p) g->error = -ENOMEM;
        else { g->text = p; g->capacity = capacity; }
    }
    if (!g->error) {
        vsnprintf(g->text + g->size, g->capacity - g->size, format, ap);
        g->size += (size_t)n;
    }
    va_end(ap);
}

/* AIE2 core (cc, cr) reaches the data memory and locks of its own tile, the
 * west neighbour, and the compute tiles directly north and south of it
 * (MLIR-AIE AIE2TargetModel::isLegalMemAffinity). */
static int core_reaches(const struct npu_placed_tile *core, const struct npu_placed_tile *mem) {
    if (core->row < 2 || mem->row < 2) return 0;
    if (core->row == mem->row) return mem->col == core->col || mem->col + 1 == core->col;
    return mem->col == core->col && (mem->row == core->row + 1 || mem->row + 1 == core->row);
}

/* Index of mem's memory module in core's address view: south, west, north,
 * east (self). Data bases are 0x40000 + 0x10000 * index; locks 16 * index. */
static unsigned view_index(const struct npu_placed_tile *core, const struct npu_placed_tile *mem) {
    if (mem->row + 1 == core->row) return 0;
    if (mem->col + 1 == core->col) return 1;
    if (mem->row == core->row + 1) return 2;
    return 3;
}

/* MLIR-AIE's column control overlay routes TileControl -> South:0 only in
 * columns whose shim tile the design declares; it records the tiles before
 * creating any missing shim, so a column of only compute tiles gets none. */
static unsigned control_columns(const struct npu_placed *d) {
    unsigned control = 0;
    for (unsigned t = 0; t < d->tile_count; ++t)
        if (!d->tiles[t].row) control |= 1u << d->tiles[t].col;
    return control;
}

static int prepare(struct lowering *g) {
    struct npu_placed *d = g->design;
    for (size_t t = 0; t < d->tile_count; ++t)
        npu_resources_init(&g->resources[t], d->tiles[t].row);
    for (unsigned i = 0; i < d->fifo_count * 2; ++i) {
        const struct npu_placed_fifo *f = &d->fifos[i / 2];
        struct endpoint *e = &g->ends[i];
        e->tile = i & 1 ? f->consumer : f->producer;
        e->owner = i;
        e->unit_bits = f->bits;
        e->units = f->elements;
        e->type = f->type;
        e->depth = d->tiles[e->tile].row ? f->depth : 0;
        const struct npu_placed_tile *p = &d->tiles[f->producer];
        const struct npu_placed_tile *c = &d->tiles[f->consumer];
        if (f->producer == f->consumer) return -ENOTSUP;
        /* Neighbouring cores share one ring through the memory interface.
         * MLIR-AIE places it on the producer unless only the producer can
         * reach the consumer's memory (objectFifo share_direction). */
        if (i & 1 && (core_reaches(c, p) || core_reaches(p, c))) {
            unsigned owner = core_reaches(c, p) ? i - 1 : i;
            g->ends[i - 1].owner = e->owner = owner;
            g->ends[i - 1].shared = e->shared = 1;
        }
    }
    for (size_t i = 0; i < d->link_count; ++i) {
        unsigned a = d->links[i].input * 2 + 1, b = d->links[i].output * 2;
        const struct npu_placed_fifo *fa = &d->fifos[a / 2], *fb = &d->fifos[b / 2];
        uint64_t in_bytes = (uint64_t)fa->elements * fa->bits;
        uint64_t out_bytes = (uint64_t)fb->elements * fb->bits;
        unsigned owner = in_bytes >= out_bytes ? a : b;
        g->ends[a].owner = g->ends[b].owner = owner;
        g->ends[a].unit_bits = g->ends[b].unit_bits = g->ends[owner].unit_bits;
        g->ends[a].units = g->ends[b].units = g->ends[owner].units;
        g->ends[a].type = g->ends[b].type = g->ends[owner].type;
    }
    /* Allocate split endpoints in object-FIFO declaration order. */
    for (unsigned i = 0; i < d->fifo_count * 2; ++i) {
        struct endpoint *e = &g->ends[i];
        struct npu_resources *r = &g->resources[e->tile];
        if (e->owner == i) {
            for (int l = 0; l < 2; ++l) {
                int rc = npu_resource_lock(r, &e->lock[l]);
                if (rc) return rc;
            }
        }
        if (e->shared) continue;
        int rc = npu_resource_channel(r, !(i & 1), &e->channel);
        if (rc) return rc;
        unsigned depth = g->ends[e->owner].depth;
        if (depth > 128) return -ENOSPC;
        for (unsigned b = 0; b < depth; ++b) {
            rc = npu_resource_bd(r, e->channel, &e->bd[b]);
            if (rc) return rc;
        }
    }
    /* Physical buffer declaration order is reverse endpoint order, with each
     * ring's elements ascending. This decides equal-size bank placement. */
    for (unsigned t = 0; t < d->tile_count; ++t) {
        struct npu_buffer_allocation buffers[128];
        unsigned endpoint[128], element[128], count = 0;
        for (unsigned i = (unsigned)d->fifo_count * 2; i-- > 0;) {
            struct endpoint *e = &g->ends[i];
            if (e->tile != t || e->owner != i) continue;
            uint32_t bytes = e->units * (e->unit_bits / 8);
            if (e->unit_bits % 8 || bytes % 4) return -ENOTSUP;
            for (unsigned b = 0; b < e->depth; ++b) {
                if (count == 128) return -ENOSPC;
                buffers[count] = (struct npu_buffer_allocation){.size = bytes};
                endpoint[count] = i; element[count++] = b;
            }
        }
        int rc = npu_allocate_buffers(d->tiles[t].row,
                                      d->tiles[t].core ? 1024 : 0, buffers, count);
        if (rc) return rc;
        for (unsigned b = 0; b < count; ++b) {
            struct endpoint *e = &g->ends[endpoint[b]];
            e->address[element[b]] = buffers[b].address;
            e->bank[element[b]] = buffers[b].bank;
        }
    }
    /* Shared-memory FIFOs have no stream; their paths stay empty. */
    struct npu_route_flow flows[NPU_PLACED_FIFOS];
    unsigned routed[NPU_PLACED_FIFOS], count = 0;
    for (unsigned f = 0; f < d->fifo_count; ++f) {
        struct endpoint *a = &g->ends[2*f], *b = &g->ends[2*f+1];
        if (a->shared) continue;
        const struct npu_placed_tile *p = &d->tiles[a->tile], *c = &d->tiles[b->tile];
        routed[count] = f;
        flows[count++] = (struct npu_route_flow){
            {(int)p->col, (int)p->row, NPU_DMA, (int)a->channel},
            {(int)c->col, (int)c->row, NPU_DMA, (int)b->channel}};
    }
    struct npu_route_path *paths = NULL;
    int rc = npu_pathfinder((int)d->columns, control_columns(d), flows, count, &paths);
    if (rc) return rc;
    g->paths = calloc(d->fifo_count ? d->fifo_count : 1, sizeof *g->paths);
    if (!g->paths) { npu_route_paths_free(paths, count); return -ENOMEM; }
    for (unsigned k = 0; k < count; ++k) g->paths[routed[k]] = paths[k];
    free(paths);
    return 0;
}

static void name(struct lowering *g, char *buf, size_t size, const char *kind,
                 unsigned fifo, unsigned index) {
    /* The endpoint prefix is injective; the source FIFO name aids debugging. */
    const char *base = g->design->fifos[fifo / 2].name;
    snprintf(buf, size, "e%u_%s_%u_%s", fifo, kind, index, base);
}

static void emit_buffers(struct lowering *g) {
    const struct npu_placed *d = g->design;
    for (unsigned i = (unsigned)d->fifo_count * 2; i-- > 0;) {
        const struct endpoint *e = &g->ends[i];
        if (e->owner != i) continue;
        const struct npu_placed_fifo *f = &d->fifos[i/2];
        const struct npu_placed_tile *t = &d->tiles[e->tile];
        char sym[64];
        for (unsigned b = 0; b < e->depth; ++b) {
            name(g, sym, sizeof sym, "buff", i, b);
            print(g, "    %%%s = aie.buffer(%%tile_%u_%u) {address = %u : i32, mem_bank = %u : i32, sym_name = \"%s\"} : memref<%ux%s>\n",
                  sym, t->col, t->row, e->address[b], e->bank[b], sym,
                  e->units, e->type);
        }
        for (unsigned l = 0; l < 2; ++l) {
            name(g, sym, sizeof sym, l ? "cons_lock" : "prod_lock", i, 0);
            print(g, "    %%%s = aie.lock(%%tile_%u_%u, %u) {init = %u : i32, sym_name = \"%s\"}\n",
                  sym, t->col, t->row, e->lock[l], l ? 0 : e->depth, sym);
        }
        (void)f;
    }
}

static void emit_dma(struct lowering *g, unsigned tile) {
    const struct npu_placed *d = g->design;
    const struct npu_placed_tile *t = &d->tiles[tile];
    unsigned ends[NPU_PLACED_FIFOS * 2], count = 0;
    for (unsigned i = 0; i < d->fifo_count * 2; ++i)
        if (g->ends[i].tile == tile && !g->ends[i].shared) ends[count++] = i;
    if (!count) return;
    print(g, "    %%mem_%u_%u = aie.%s(%%tile_%u_%u) {\n", t->col, t->row,
          t->row == 1 ? "memtile_dma" : "mem", t->col, t->row);
    unsigned label = 1, start[NPU_PLACED_FIFOS * 2];
    for (unsigned k = 0; k < count; ++k) {
        start[k] = label;
        label += 1 + g->ends[g->ends[ends[k]].owner].depth;
    }
    for (unsigned k = 0; k < count; ++k) {
        unsigned i = ends[k];
        struct endpoint *e = &g->ends[i], *owner = &g->ends[e->owner];
        char prod[64], cons[64], buffers[128][64];
        name(g, prod, sizeof prod, "prod_lock", e->owner, 0);
        name(g, cons, sizeof cons, "cons_lock", e->owner, 0);
        for (unsigned b = 0; b < owner->depth; ++b)
            name(g, buffers[b], sizeof buffers[b], "buff", e->owner, b);
        if (k) print(g, "    ^bb%u:\n", start[k]);
        print(g, "      %%dma_%u = aie.dma_start(%s, %u, ^bb%u, ^bb%u)\n",
              i, i & 1 ? "S2MM" : "MM2S", e->channel, start[k] + 1,
              k + 1 < count ? start[k + 1] : label);
        for (unsigned b = 0; b < owner->depth; ++b) {
            unsigned next = (b+1) % owner->depth, receives = i & 1;
            const char *acquire_name = receives ? prod : cons;
            const char *release_name = receives ? cons : prod;
            print(g, "    ^bb%u:\n      aie.use_lock(%%%s, AcquireGreaterEqual, 1)\n",
                  start[k] + 1 + b, acquire_name);
            print(g, "      aie.dma_bd(%%%s : memref<%ux%s>, 0, %u) {bd_id = %u : i32, next_bd_id = %u : i32}\n",
                  buffers[b], owner->units,
                  owner->type, owner->units,
                  e->bd[b], e->bd[next]);
            print(g, "      aie.use_lock(%%%s, Release, 1)\n      aie.next_bd ^bb%u\n",
                  release_name, start[k] + 1 + next);
        }
    }
    print(g, "    ^bb%u:\n      aie.end\n    }\n", label);
}

static int symbol_char(unsigned char c) {
    return isalnum(c) || c == '_' || c == '.' || c == '$' || c == '-';
}

static void emit_runtime(struct lowering *g, const char *text) {
    const struct npu_placed *d = g->design;
    const char *p = text + d->runtime_offset, *end = p + d->runtime_size;
    while (p < end) {
        const char *start = p;
        if (*p == '"') {
            ++p;
            while (p < end) {
                if (*p == '\\' && p + 1 < end) { p += 2; continue; }
                if (*p++ == '"') break;
            }
        } else if (p + 1 < end && p[0] == '/' && p[1] == '/') {
            while (p < end && *p != '\n') ++p;
        } else if (*p == '@') {
            ++p;
            while (p < end && symbol_char((unsigned char)*p)) ++p;
            int found = 0;
            for (unsigned i = 0; i < d->fifo_count; ++i) {
                const struct npu_placed_fifo *f = &d->fifos[i];
                if ((size_t)(p-start-1) != strlen(f->name) || memcmp(start+1, f->name, strlen(f->name))) continue;
                /* Search the whole linked component. Ambiguous shim targets are
                 * rejected so declaration order cannot select a DMA channel. */
                unsigned char seen[NPU_PLACED_FIFOS] = {0};
                unsigned queue[NPU_PLACED_FIFOS], head = 0, tail = 0, shim = UINT32_MAX;
                seen[i] = 1; queue[tail++] = i;
                while (head < tail) {
                    unsigned n = queue[head++];
                    const struct npu_placed_fifo *x = &d->fifos[n];
                    if (!d->tiles[x->producer].row || !d->tiles[x->consumer].row) {
                        if (shim != UINT32_MAX) { shim = UINT32_MAX - 1; break; }
                        shim = n;
                    }
                    for (size_t l = 0; l < d->link_count; ++l) {
                        unsigned other = d->links[l].input == n ? d->links[l].output :
                                         d->links[l].output == n ? d->links[l].input : UINT32_MAX;
                        if (other != UINT32_MAX && !seen[other]) { seen[other] = 1; queue[tail++] = other; }
                    }
                }
                if (shim >= d->fifo_count) {
                    g->error = -ENOTSUP;
                    return;
                }
                print(g, "@%s_shim_alloc", d->fifos[shim].name);
                found = 1;
                break;
            }
            if (found) continue;
        } else ++p;
        print(g, "%.*s", (int)(p-start), start);
    }
    print(g, "\n");
}

static const char *bundle_name(enum npu_bundle bundle) {
    static const char *const names[] = {"Core", "DMA", "FIFO", "South", "West", "North",
                                        "East", "PLIO", "NOC", "Trace", "TileControl"};
    return bundle < NPU_BUNDLE_COUNT ? names[bundle] : "?";
}

static void emit_connect(struct lowering *g, const struct npu_route_connect *c) {
    print(g, "      aie.connect<%s : %d, %s : %d>\n",
          bundle_name(c->source.bundle), c->source.channel,
          bundle_name(c->dest.bundle), c->dest.channel);
}

static int emit_routes(struct lowering *g) {
    const struct npu_placed *d = g->design;
    unsigned active[9][ROWS] = {{0}}, declared[9][ROWS] = {{0}};
    unsigned order[9 * ROWS][2], ordered = 0, seen[9][ROWS] = {{0}};
    unsigned control = control_columns(d);
    for (unsigned i = 0; i < d->tile_count; ++i) {
        const struct npu_placed_tile *t = &d->tiles[i];
        declared[t->col][t->row] = 1;
        if (control & (1u << t->col)) active[t->col][0] = 1;
    }
    /* The reference creates switchboxes while rewriting each circuit flow,
     * visiting that flow's switch settings in tile-coordinate order. Columns
     * touched only by the control overlay follow during packet routing. */
    for (unsigned i = 0; i < d->fifo_count; ++i) {
        unsigned touched[9][ROWS] = {{0}};
        for (size_t j = 0; j < g->paths[i].count; ++j) {
            const struct npu_route_port *s = &g->paths[i].connects[j].source;
            active[s->col][s->row] = touched[s->col][s->row] = 1;
        }
        for (unsigned c = 0; c < d->columns; ++c) for (unsigned r = 0; r < 6; ++r)
            if (touched[c][r] && !seen[c][r]++) { order[ordered][0] = c; order[ordered++][1] = r; }
    }
    for (unsigned c = 0; c < d->columns; ++c)
        if (active[c][0] && !seen[c][0]++) { order[ordered][0] = c; order[ordered++][1] = 0; }
    for (unsigned o = 0; o < ordered; ++o) {
        unsigned c = order[o][0], r = order[o][1];
        if (!declared[c][r]) print(g, "    %%tile_%u_%u = aie.tile(%u, %u)\n", c, r, c, r);
        print(g, "    %%switch_%u_%u = aie.switchbox(%%tile_%u_%u) {\n", c, r, c, r);
        for (unsigned i = 0; i < d->fifo_count; ++i) for (size_t j = 0; j < g->paths[i].count; ++j) {
            const struct npu_route_connect *conn = &g->paths[i].connects[j];
            if (conn->source.col != (int)c || conn->source.row != (int)r) continue;
            struct npu_route_physical p;
            int rc = npu_route_physical_connection((int)d->columns, conn, &p);
            if (rc) return rc;
            emit_connect(g, &p.switchbox);
        }
        if (!r && control & (1u << c)) print(g, "      %%amsel_%u = aie.amsel<5> (3)\n"
                          "      %%master_%u = aie.masterset(South : 0, %%amsel_%u) {keep_pkt_header = true}\n"
                          "      aie.packet_rules(TileControl : 0) {\n"
                          "        aie.rule(31, 15, %%amsel_%u)\n      }\n", c, c, c, c);
        print(g, "      aie.end\n    }\n");
        if (!r) print(g, "    %%mux_%u = aie.shim_mux(%%tile_%u_0) {\n", c, c);
        if (!r) for (unsigned i = 0; i < d->fifo_count; ++i)
            for (size_t j = 0; j < g->paths[i].count; ++j) {
                const struct npu_route_connect *conn = &g->paths[i].connects[j];
                if (conn->source.col != (int)c || conn->source.row) continue;
                struct npu_route_physical p;
                int rc = npu_route_physical_connection((int)d->columns, conn, &p);
                if (rc) return rc;
                for (size_t k = 0; k < p.mux_count; ++k) emit_connect(g, &p.mux[k]);
            }
        if (!r) print(g, "      aie.end\n    }\n");
    }
    for (unsigned c = 0; c < d->columns; ++c) for (unsigned r = 0; r < 6; ++r) {
        if (!active[c][r]) continue;
        if (!r) print(g, "    aie.wire(%%mux_%u : North, %%switch_%u_0 : South)\n"
                         "    aie.wire(%%tile_%u_0 : DMA, %%mux_%u : DMA)\n", c, c, c, c);
        else print(g, "    aie.wire(%%tile_%u_%u : Core, %%switch_%u_%u : Core)\n"
                      "    aie.wire(%%tile_%u_%u : DMA, %%switch_%u_%u : DMA)\n", c,r,c,r,c,r,c,r);
        if (r && active[c][r-1]) print(g, "    aie.wire(%%switch_%u_%u : North, %%switch_%u_%u : South)\n", c,r-1,c,r);
        if (c && active[c-1][r]) print(g, "    aie.wire(%%switch_%u_%u : East, %%switch_%u_%u : West)\n", c-1,r,c,r);
    }
    return g->error;
}

/* The assembler keeps symbols and "#symbol+offset" operands in 64-byte
 * tokens. The longest generated name is <fifo>_cons_lock or _buff_127 (+10),
 * so a 40-byte FIFO name leaves room for a "+0xNNNNN" offset. */
enum { SYMBOL_FIFO_MAX = 40 };

static int symbol_name_ok(const char *s) {
    if (strlen(s) > SYMBOL_FIFO_MAX) return 0;
    if (!(*s == '_' || *s == '.' || isalpha((unsigned char)*s))) return 0;
    for (; *s; ++s)
        if (!(*s == '_' || *s == '.' || *s == '$' || isalnum((unsigned char)*s))) return 0;
    return 1;
}

/* Describe each compute-tile FIFO end in the core's own address space as
 * assembler .equ lines. AIE2P cores see their own data memory at 0x70000 and
 * their own locks from 48 (the east neighbour slot, which is the tile itself).
 * The far end of a shared-memory FIFO sees the owner's ring through the
 * south (0x40000, locks 0), west (0x50000, 16) or north (0x60000, 32) view. */
static int emit_symbols(struct lowering *g, int col, int row, char *diagnostic, size_t diagnostic_size) {
    const struct npu_placed *d = g->design;
    int seen = col < 0;
    for (unsigned t = 0; t < d->tile_count; ++t)
        if (d->tiles[t].col == (unsigned)col && d->tiles[t].row == (unsigned)row) seen = 1;
    print(g, "// Generated by amdoss-npu-irgen: core-local FIFO buffers and locks.\n");
    for (unsigned i = 0; i < d->fifo_count * 2; ++i) {
        const struct endpoint *e = &g->ends[i];
        const struct npu_placed_tile *t = &d->tiles[e->tile];
        if (col >= 0 && (t->col != (unsigned)col || t->row != (unsigned)row)) continue;
        if (t->row < 2 || (e->owner != i && !e->shared)) continue;
        const struct endpoint *o = &g->ends[e->owner];
        unsigned view = view_index(t, &d->tiles[o->tile]);
        const char *fifo = d->fifos[i / 2].name;
        if (!symbol_name_ok(fifo)) {
            if (diagnostic_size)
                snprintf(diagnostic, diagnostic_size,
                         "FIFO @%s is not a valid assembler symbol (letters, digits, '_', '.', '$'; at most %d bytes)",
                         fifo, SYMBOL_FIFO_MAX);
            return -EINVAL;
        }
        /* The parser refuses same-tile FIFOs, so a tile filter writes each
         * name once. Without one, a shared FIFO is listed from both views. */
        print(g, "// @%s: %s of tile (%u, %u)%s\n", fifo, i & 1 ? "consumer" : "producer",
              t->col, t->row, e->shared ? ", shared memory" : "");
        for (unsigned b = 0; b < o->depth; ++b)
            print(g, ".equ %s_buff_%u, 0x%x\n", fifo, b, 0x40000u + 0x10000u * view + o->address[b]);
        print(g, ".equ %s_prod_lock, 0x%x\n.equ %s_cons_lock, 0x%x\n",
              fifo, 16 * view + o->lock[0], fifo, 16 * view + o->lock[1]);
        print(g, ".equ %s_depth, %u\n.equ %s_bytes, %u\n", fifo, o->depth, fifo, o->units * (o->unit_bits / 8));
    }
    if (!seen) {
        if (diagnostic_size)
            snprintf(diagnostic, diagnostic_size, "tile (%d, %d) is not in the design", col, row);
        return -ENOENT;
    }
    return g->error;
}

/* symbols: 0 physical IR, 1 symbol lines (col < 0 means every tile). */
static int lower(const char *text, size_t size, int symbols, int col, int row,
                 char **out, size_t *out_size, char *diagnostic, size_t diagnostic_size) {
    if (out) *out = NULL;
    if (out_size) *out_size = 0;
    if (diagnostic && diagnostic_size) *diagnostic = 0;
    if (!out || !out_size || !text || (!diagnostic && diagnostic_size)) return -EINVAL;
    struct lowering *g = calloc(1, sizeof(*g));
    if (!g) return -ENOMEM;
    int rc = npu_placed_parse(text, size, &g->design, diagnostic, diagnostic_size);
    if (rc) goto done;
    rc = prepare(g);
    if (rc) goto done;
    if (symbols) {
        rc = emit_symbols(g, col, row, diagnostic, diagnostic_size);
        if (!rc) { *out = g->text; *out_size = g->size; g->text = NULL; }
        goto done;
    }
    struct npu_placed *d = g->design;
    print(g, "module {\n  aie.device(%s) {\n", d->device);
    static const unsigned controller[] = {15, 26, 27, 29, 30, 31};
    for (unsigned t = 0; t < d->tile_count; ++t) {
        const struct npu_placed_tile *tile = &d->tiles[t];
        print(g, "    %%tile_%u_%u = aie.tile(%u, %u) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = %u>}\n",
              tile->col, tile->row, tile->col, tile->row, controller[tile->row]);
    }
    emit_buffers(g);
    /* Cores keep their source order; the CDO resets them in that order. */
    for (int k = 1; k <= (int)d->tile_count; ++k)
        for (unsigned t = 0; t < d->tile_count; ++t) if (d->tiles[t].core == k)
            print(g, "    %%core_%u = aie.core(%%tile_%u_%u) {\n      aie.end\n    } {stack_size = 1024 : i32}\n",
                  t, d->tiles[t].col, d->tiles[t].row);
    if (d->runtime_size) { print(g, "    "); emit_runtime(g, text); }
    unsigned emitted[NPU_PLACED_TILES] = {0};
    for (unsigned i = 0; i < d->fifo_count * 2; ++i) {
        const struct endpoint *e = &g->ends[i];
        const struct npu_placed_tile *t = &d->tiles[e->tile];
        if (!t->row)
            print(g, "    aie.shim_dma_allocation @%s_shim_alloc(%%tile_%u_0, %s, %u)\n",
                  d->fifos[i/2].name, t->col, i & 1 ? "S2MM" : "MM2S", e->channel);
        else if (!emitted[e->tile]++) emit_dma(g, e->tile);
    }
    unsigned control = control_columns(d);
    for (unsigned c = 0; c < d->columns; ++c) {
        if (!(control & (1u << c))) continue;
        print(g, "    aie.packet_flow(15) {\n"
                 "      aie.packet_source<%%tile_%u_0, TileControl : 0>\n"
                 "      aie.packet_dest<%%tile_%u_0, South : 0>\n"
                 "    } {keep_pkt_header = true, priority_route = true}\n", c, c);
    }
    rc = emit_routes(g);
    print(g, "  }\n}\n");
    if (!rc) rc = g->error;
    if (!rc) { *out = g->text; *out_size = g->size; g->text = NULL; }
 done:
    if (rc && diagnostic && diagnostic_size && !*diagnostic)
        snprintf(diagnostic, diagnostic_size, "placed design lowering: %s", strerror(-rc));
    if (g->design) npu_route_paths_free(g->paths, g->design->fifo_count);
    free(g->design);
    free(g->text);
    free(g);
    return rc;
}

int amdoss_npu_irgen(const char *text, size_t size, char **out, size_t *out_size,
                     char *diagnostic, size_t diagnostic_size) {
    return lower(text, size, 0, -1, -1, out, out_size, diagnostic, diagnostic_size);
}

int amdoss_npu_irgen_symbols(const char *text, size_t size, char **out, size_t *out_size,
                             char *diagnostic, size_t diagnostic_size) {
    return lower(text, size, 1, -1, -1, out, out_size, diagnostic, diagnostic_size);
}

int amdoss_npu_irgen_tile_symbols(const char *text, size_t size, unsigned col, unsigned row,
                                  char **out, size_t *out_size,
                                  char *diagnostic, size_t diagnostic_size) {
    if (col > 63 || row > 63) {
        if (out) *out = NULL;
        if (out_size) *out_size = 0;
        return -EINVAL;
    }
    return lower(text, size, 1, (int)col, (int)row, out, out_size, diagnostic, diagnostic_size);
}
