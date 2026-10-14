/* SPDX-License-Identifier: MIT */
#include "npu_pathfinder.h"
#include <errno.h>
#include <float.h>
#include <limits.h>
#include <stdlib.h>

/* Reproduce the reference's endpoint graph (input and output ports share an
 * identity), sorted adjacency, and distance-only four-ary heap. Equal distances
 * retain insertion/heap order; a lexicographic minimum scan changes routes. */
enum { CHANNELS = 8, PORTS = NPU_BUNDLE_COUNT * CHANNELS, ROWS = 7,
       NEIGHBORS = PORTS + 1, ITERATIONS = 1000 };
struct edge { int dest; double demand; unsigned used, history, priority; };
struct vertex {
    struct edge edge[NEIGHBORS];
    unsigned count, color;
    int pred, pred_edge;
    double distance;
};
struct graph { struct vertex *v; int *heap; size_t heap_size; int count, columns; };

static int id(struct npu_route_port p) {
    return (p.col * ROWS + p.row) * PORTS + p.bundle * CHANNELS + p.channel;
}
static struct npu_route_port port(int n) {
    int t = n / PORTS, p = n % PORTS;
    return (struct npu_route_port){t / ROWS, t % ROWS, p / CHANNELS, p % CHANNELS};
}
static void push(struct graph *g, int v) {
    size_t i = g->heap_size++;
    while (i && g->v[v].distance < g->v[g->heap[(i-1)/4]].distance) {
        g->heap[i] = g->heap[(i-1)/4]; i = (i-1)/4;
    }
    g->heap[i] = v;
}
static int pop(struct graph *g) {
    int result = g->heap[0], last = g->heap[--g->heap_size];
    if (!g->heap_size) return result;
    size_t i = 0;
    while (4*i+1 < g->heap_size) {
        size_t first = 4*i+1, best = first;
        for (size_t k = first+1; k < first+4 && k < g->heap_size; ++k)
            if (g->v[g->heap[k]].distance < g->v[g->heap[best]].distance) best = k;
        if (g->v[g->heap[best]].distance >= g->v[last].distance) break;
        g->heap[i] = g->heap[best]; i = best;
    }
    g->heap[i] = last;
    return result;
}
static int compare_edge(const void *a, const void *b) {
    const struct edge *x = a, *y = b;
    return (x->dest > y->dest) - (x->dest < y->dest);
}
static void add(struct graph *g, int src, int dest) {
    struct vertex *v = &g->v[src];
    v->edge[v->count++] = (struct edge){.dest = dest, .demand = 1};
}

/* The reference initializes one extra column and row. These boundary vertices
 * participate in heap ties but valid paths may never use them. Translate their
 * port counts to equivalent interior tiles while retaining real edge rules. */
static int model_col(const struct graph *g, int col) {
    return col == g->columns ? (g->columns == 1 ? 1 : g->columns - 2) : col;
}
static int model_columns(const struct graph *g, int col) {
    return col == g->columns && g->columns == 1 ? 3 : g->columns;
}
static int ports(const struct graph *g, struct npu_route_port p, int output) {
    int c = model_col(g, p.col), cols = model_columns(g, p.col), row = p.row == 6 ? 4 : p.row;
    return output ? npu_route_dest_ports(cols, c, row, p.bundle)
                  : npu_route_source_ports(cols, c, row, p.bundle);
}
static int legal(const struct graph *g, struct npu_route_port s, struct npu_route_port d) {
    return npu_route_edge(model_columns(g, s.col), model_col(g, s.col), s.row == 6 ? 4 : s.row,
                          s.bundle, s.channel, d.bundle, d.channel);
}
static void initialize(struct graph *g) {
    for (int n = 0; n < g->count; ++n) {
        struct npu_route_port s = port(n);
        if (s.channel >= ports(g, s, 0)) continue;
        for (int b = 0; b < NPU_BUNDLE_COUNT; ++b) {
            struct npu_route_port d = {s.col, s.row, b, 0};
            for (int ch = 0; ch < ports(g, d, 1); ++ch) {
                d.channel = ch;
                if (legal(g, s, d)) add(g, n, id(d));
            }
        }
    }
    /* Each outgoing cardinal port has a wire to the opposing input port. */
    for (int c = 0; c <= g->columns; ++c) for (int r = 0; r <= 6; ++r)
        for (int b = NPU_SOUTH; b <= NPU_EAST; ++b) {
            struct npu_route_port s = {c, r, b, 0}, d = s;
            if (b == NPU_SOUTH) { --d.row; d.bundle = NPU_NORTH; }
            if (b == NPU_NORTH) { ++d.row; d.bundle = NPU_SOUTH; }
            if (b == NPU_WEST) { --d.col; d.bundle = NPU_EAST; }
            if (b == NPU_EAST) { ++d.col; d.bundle = NPU_WEST; }
            if (d.col < 0 || d.col > g->columns || d.row < 0 || d.row > 6) continue;
            /* Reference interconnect width uses destination switchbox width. */
            int width = ports(g, s, 1);
            for (int ch = 0; ch < width; ++ch) {
                s.channel = d.channel = ch;
                add(g, id(s), id(d));
            }
        }
    for (int n = 0; n < g->count; ++n)
        qsort(g->v[n].edge, g->v[n].count, sizeof(struct edge), compare_edge);
}
static void shortest(struct graph *g, int source) {
    g->heap_size = 0;
    for (int n = 0; n < g->count; ++n) {
        g->v[n].distance = DBL_MAX;
        g->v[n].color = 0;
        g->v[n].pred = -1;
    }
    g->v[source].distance = 0;
    push(g, source);
    while (g->heap_size) {
        int n = pop(g);
        struct vertex *v = &g->v[n];
        for (unsigned i = 0; i < v->count; ++i) {
            struct edge *e = &v->edge[i];
            struct vertex *d = &g->v[e->dest];
            double distance = v->distance + e->demand;
            if (!d->color || d->color == 1) {
                if (distance < d->distance) {
                    d->distance = distance; d->pred = n; d->pred_edge = (int)i;
                }
                if (!d->color) { d->color = 1; push(g, e->dest); }
                /* Reference changes gray distances without decrease-key. */
            }
        }
        v->color = 2;
    }
}
static void bump(struct edge *e) {
    if (e->used) e->demand *= e->priority ? INT_MAX : 1.1;
}
static int route(struct graph *g, struct npu_route_flow f, int priority, struct npu_route_path *out) {
    int source = id(f.source), dest = id(f.dest);
    shortest(g, source);
    int n = dest;
    size_t count = 0, steps = 0;
    while (n != source) {
        if (++steps > (size_t)g->count || g->v[n].pred < 0) return -ENETUNREACH;
        int prev = g->v[n].pred;
        struct edge *e = &g->v[prev].edge[g->v[n].pred_edge];
        ++e->used; e->priority = (unsigned)priority; bump(e);
        if (prev / PORTS == n / PORTS) ++count;
        n = prev;
    }
    if (!out) return 0;
    free(out->connects);
    out->connects = NULL;
    out->count = 0;
    out->connects = calloc(count ? count : 1, sizeof(*out->connects));
    if (!out->connects) return -ENOMEM;
    out->count = count;
    for (n = dest; n != source; n = g->v[n].pred) {
        int prev = g->v[n].pred;
        if (prev / PORTS == n / PORTS)
            out->connects[--count] = (struct npu_route_connect){port(prev), port(n)};
    }
    return 0;
}

int npu_pathfinder(int columns, unsigned control_columns,
                   const struct npu_route_flow *flows, size_t count,
                   struct npu_route_path **output) {
    if (!output) return -EINVAL;
    *output = NULL;
    if (columns < 1 || columns > 8 || (count && !flows) || count > 64) return -EINVAL;
    struct graph g = {.count = (columns+1)*ROWS*PORTS, .columns = columns};
    g.v = calloc((size_t)g.count, sizeof(*g.v));
    g.heap = malloc((size_t)g.count * 2 * sizeof(*g.heap));
    struct npu_route_path *paths = calloc(count ? count : 1, sizeof(*paths));
    int rc = -ENOMEM;
    if (!g.v || !g.heap || !paths) goto done;
    for (size_t i = 0; i < count; ++i) {
        const struct npu_route_flow *f = &flows[i];
        if (f->source.col < 0 || f->source.col >= columns || f->dest.col < 0 || f->dest.col >= columns ||
            f->source.row < 0 || f->source.row >= 6 || f->dest.row < 0 || f->dest.row >= 6 ||
            f->source.bundle != NPU_DMA || f->dest.bundle != NPU_DMA ||
            f->source.channel < 0 || f->source.channel >= ports(&g, f->source, 0) ||
            f->dest.channel < 0 || f->dest.channel >= ports(&g, f->dest, 1)) {
            rc = -EINVAL; goto done;
        }
    }
    initialize(&g);
    for (int iteration = 0; iteration < ITERATIONS; ++iteration) {
        for (int n = 0; n < g.count; ++n) for (unsigned i = 0; i < g.v[n].count; ++i) {
            struct edge *e = &g.v[n].edge[i];
            e->demand = (1 + 0.1 * e->history) * (1 + 0.02 * e->used);
            e->used = 0;
        }
        for (int c = 0; c < columns; ++c) if (control_columns & (1u << c)) {
            struct npu_route_flow f = {{c, 0, NPU_TILE_CONTROL, 0}, {c, 0, NPU_SOUTH, 0}};
            rc = route(&g, f, 1, NULL);
            if (rc) goto done;
            for (int n = 0; n < g.count; ++n) for (unsigned i = 0; i < g.v[n].count; ++i)
                bump(&g.v[n].edge[i]);
        }
        for (size_t i = 0; i < count; ++i) {
            rc = route(&g, flows[i], 0, &paths[i]);
            if (rc) goto done;
        }
        int collisions = 0;
        for (int n = 0; n < g.count; ++n) for (unsigned i = 0; i < g.v[n].count; ++i) {
            struct edge *e = &g.v[n].edge[i];
            bump(e);
            if (e->used > 1) { ++e->history; ++collisions; }
        }
        if (!collisions) {
            /* Reject reference paths that chain switch connections on one tile
             * or escape the actual device boundary. */
            for (size_t i = 0; i < count; ++i) for (size_t j = 0; j < paths[i].count; ++j) {
                struct npu_route_physical p;
                rc = npu_route_physical_connection(columns, &paths[i].connects[j], &p);
                if (rc) goto done;
            }
            *output = paths; paths = NULL; rc = 0; goto done;
        }
    }
    rc = -ENOSPC;
done:
    npu_route_paths_free(paths, count);
    free(g.v); free(g.heap);
    return rc;
}
