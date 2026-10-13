/* SPDX-License-Identifier: MIT */
#ifndef AMDOSS_NPU_ROUTE_MODEL_H
#define AMDOSS_NPU_ROUTE_MODEL_H

/* AIE2P stream-switch topology used by the physical-IR router. Bundle values
 * match MLIR-AIE's WireBundle enum, so sorting by value reproduces its order. */
enum npu_bundle {
    NPU_CORE, NPU_DMA, NPU_FIFO, NPU_SOUTH, NPU_WEST, NPU_NORTH,
    NPU_EAST, NPU_PLIO, NPU_NOC, NPU_TRACE, NPU_TILE_CONTROL, NPU_BUNDLE_COUNT
};

int npu_route_source_ports(int cols, int col, int row, enum npu_bundle bundle);
int npu_route_dest_ports(int cols, int col, int row, enum npu_bundle bundle);
int npu_route_legal(int cols, int col, int row, enum npu_bundle src, int src_ch,
                    enum npu_bundle dst, int dst_ch);

#endif
