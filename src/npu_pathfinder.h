/* SPDX-License-Identifier: MIT */
#ifndef AMDOSS_NPU_PATHFINDER_H
#define AMDOSS_NPU_PATHFINDER_H
#include "npu_route.h"
/* Deterministic MLIR-AIE-compatible routing for the placed FIFO lowering.
 * control_columns is a bitset of shim TileControl -> South:0 packet routes. */
int npu_pathfinder(int columns, unsigned control_columns,
                   const struct npu_route_flow *flows, size_t count,
                   struct npu_route_path **output);
#endif
