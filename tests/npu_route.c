/* SPDX-License-Identifier: MIT */
#include "../src/npu_route.h"

#include <errno.h>
#include <stdio.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)

static int adjacent(struct npu_route_port out, struct npu_route_port in) {
    if (out.bundle == NPU_NORTH)
        return in.col == out.col && in.row == out.row + 1 && in.bundle == NPU_SOUTH;
    if (out.bundle == NPU_SOUTH)
        return in.col == out.col && in.row == out.row - 1 && in.bundle == NPU_NORTH;
    if (out.bundle == NPU_EAST)
        return in.col == out.col + 1 && in.row == out.row && in.bundle == NPU_WEST;
    if (out.bundle == NPU_WEST)
        return in.col == out.col - 1 && in.row == out.row && in.bundle == NPU_EAST;
    return 0;
}

static int same(struct npu_route_port a, struct npu_route_port b) {
    return a.col == b.col && a.row == b.row && a.bundle == b.bundle && a.channel == b.channel;
}

static int valid_path(int columns, const struct npu_route_flow *flow,
                      const struct npu_route_path *path) {
    if (!path->count || !same(path->connects[0].source, flow->source) ||
        !same(path->connects[path->count - 1].dest, flow->dest))
        return 0;
    for (size_t i = 0; i < path->count; ++i) {
        struct npu_route_connect c = path->connects[i];
        if (!npu_route_edge(columns, c.source.col, c.source.row,
                            c.source.bundle, c.source.channel,
                            c.dest.bundle, c.dest.channel))
            return 0;
        if (i && (!adjacent(path->connects[i - 1].dest, c.source) ||
                  path->connects[i - 1].dest.channel != c.source.channel))
            return 0;
    }
    return 1;
}

static int disjoint(const struct npu_route_path *paths, size_t count) {
    for (size_t a = 0; a < count; ++a)
        for (size_t i = 0; i < paths[a].count; ++i)
            for (size_t b = a; b < count; ++b)
                for (size_t j = b == a ? i + 1 : 0; j < paths[b].count; ++j)
                    if (same(paths[a].connects[i].source, paths[b].connects[j].source) ||
                        same(paths[a].connects[i].dest, paths[b].connects[j].dest))
                        return 0;
    return 1;
}

int main(void) {
    struct npu_route_flow flows[] = {
        {{0, 0, NPU_DMA, 0}, {0, 2, NPU_DMA, 0}},
        {{0, 0, NPU_DMA, 1}, {0, 2, NPU_DMA, 1}},
        {{0, 2, NPU_DMA, 0}, {0, 0, NPU_DMA, 0}},
        {{0, 1, NPU_DMA, 0}, {0, 2, NPU_CORE, 0}},
    };
    struct npu_route_path *paths = (void *)1;
    CHECK(npu_route_circuits(1, flows, 4, &paths) == 0);
    for (size_t i = 0; i < 4; ++i) CHECK(valid_path(1, &flows[i], &paths[i]));
    CHECK(disjoint(paths, 4));
    npu_route_paths_free(paths, 4);

    struct npu_route_flow crossing[] = {
        {{0, 0, NPU_DMA, 0}, {3, 5, NPU_DMA, 0}},
        {{3, 0, NPU_DMA, 0}, {0, 5, NPU_DMA, 0}},
        {{1, 0, NPU_DMA, 0}, {2, 4, NPU_DMA, 1}},
        {{2, 0, NPU_DMA, 1}, {1, 3, NPU_DMA, 1}},
    };
    CHECK(npu_route_circuits(4, crossing, 4, &paths) == 0);
    for (size_t i = 0; i < 4; ++i) CHECK(valid_path(4, &crossing[i], &paths[i]));
    CHECK(disjoint(paths, 4));
    npu_route_paths_free(paths, 4);

    struct npu_route_flow bad = {{0, 0, NPU_DMA, 2}, {0, 2, NPU_DMA, 0}};
    paths = (void *)1;
    CHECK(npu_route_circuits(1, &bad, 1, &paths) == -EINVAL && !paths);
    struct npu_route_flow duplicate[] = {flows[0], flows[0]};
    duplicate[1].dest.channel = 1;
    CHECK(npu_route_circuits(1, duplicate, 2, &paths) == -EINVAL);
    /* A one-column tile at row 5 has only four South outputs for six sources. */
    struct npu_route_flow congested[5];
    for (int i = 0; i < 5; ++i)
        congested[i] = (struct npu_route_flow){{0, 5, i < 2 ? NPU_DMA : i == 2 ? NPU_CORE :
                                                 i == 3 ? NPU_FIFO : NPU_TRACE, i < 2 ? i : 0},
                                                {0, 1, NPU_DMA, i}};
    paths = (void *)1;
    CHECK(npu_route_circuits(1, congested, 5, &paths) == -ENOSPC && !paths);
    CHECK(npu_route_circuits(1, NULL, 0, &paths) == 0 && !paths);
    return 0;
}
