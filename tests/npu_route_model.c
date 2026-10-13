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
    return 0;
}
