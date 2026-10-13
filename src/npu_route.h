/* SPDX-License-Identifier: MIT */
#ifndef AMDOSS_NPU_ROUTE_H
#define AMDOSS_NPU_ROUTE_H

#include "npu_route_model.h"
#include <stddef.h>

struct npu_route_port {
    int col, row;
    enum npu_bundle bundle;
    int channel;
};

struct npu_route_flow {
    struct npu_route_port source, dest;
};

/* In traversal order. Inter-tile wires are implicit between connections.
 * Shim virtual endpoints still need conversion to physical mux connections. */
struct npu_route_connect {
    struct npu_route_port source, dest;
};

struct npu_route_path {
    struct npu_route_connect *connects;
    size_t count;
};

/* Route independent circuit streams on an AIE2P partition. No packet sharing
 * or multicast is implied by duplicate endpoints: those return -EINVAL.
 * Returns malloc-owned paths on success; output is NULL on failure.
 * -ENOSPC means the negotiated-congestion iteration limit was reached.
 * -ENETUNREACH means there is no path in the topology.
 * Does not access hardware or invoke an external compiler. */
int npu_route_circuits(int columns, const struct npu_route_flow *flows,
                        size_t count, struct npu_route_path **output);
void npu_route_paths_free(struct npu_route_path *paths, size_t count);

#endif
