/* SPDX-License-Identifier: MIT */
#include "../src/npu_route_model.h"

#include <stdio.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)

int main(void) {
    CHECK(npu_route_source_ports(1, 0, 2, NPU_SOUTH) == 6);
    CHECK(npu_route_dest_ports(1, 0, 2, NPU_SOUTH) == 4);
    CHECK(npu_route_dest_ports(1, 0, 5, NPU_NORTH) == 0);
    CHECK(npu_route_source_ports(8, 0, 0, NPU_WEST) == 0);
    CHECK(npu_route_dest_ports(8, 7, 0, NPU_EAST) == 0);
    CHECK(npu_route_source_ports(1, 0, 0, NPU_DMA) == 2);
    CHECK(npu_route_dest_ports(1, 0, 0, NPU_PLIO) == 6);
    CHECK(npu_route_legal(1, 0, 1, NPU_DMA, 3, NPU_DMA, 3));
    CHECK(!npu_route_legal(1, 0, 1, NPU_DMA, 3, NPU_DMA, 2));
    CHECK(npu_route_legal(1, 0, 1, NPU_TILE_CONTROL, 0, NPU_DMA, 5));
    CHECK(npu_route_legal(1, 0, 0, NPU_TILE_CONTROL, 0, NPU_SOUTH, 0));
    CHECK(!npu_route_legal(1, 0, 2, NPU_TILE_CONTROL, 0, NPU_DMA, 0));
    CHECK(npu_route_legal(1, 0, 2, NPU_SOUTH, 1, NPU_DMA, 0));
    CHECK(!npu_route_legal(1, 0, 0, NPU_TILE_CONTROL, 0, NPU_DMA, 0));
    CHECK(npu_route_edge(1, 0, 0, NPU_DMA, 0, NPU_NORTH, 1));
    CHECK(!npu_route_edge(1, 0, 0, NPU_DMA, 2, NPU_NORTH, 1));
    CHECK(!npu_route_source_ports(0, 0, 0, NPU_DMA));
    CHECK(!npu_route_dest_ports(1, 1, 0, NPU_DMA));
    CHECK(!npu_route_dest_ports(8, 0, 6, NPU_DMA));
    CHECK(!npu_route_edge(8, 0, 0, (enum npu_bundle)-1, 0, NPU_DMA, 0));
    CHECK(!npu_route_edge(8, 0, 0, NPU_DMA, 0, NPU_BUNDLE_COUNT, 0));
    /* Every accepted graph edge must have real endpoints in the graph. */
    for (int row = 0; row < 6; ++row)
        for (int col = 0; col < 8; ++col)
            for (int s = 0; s < NPU_BUNDLE_COUNT; ++s)
                for (int d = 0; d < NPU_BUNDLE_COUNT; ++d) {
                    int ns = npu_route_source_ports(8, col, row, s);
                    int nd = npu_route_dest_ports(8, col, row, d);
                    CHECK(!npu_route_edge(8, col, row, s, ns, d, 0));
                    CHECK(!npu_route_edge(8, col, row, s, 0, d, nd));
                }
    return 0;
}
