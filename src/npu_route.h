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

/* One virtual connection expands to one switchbox connection and up to two
 * shim mux connections. Mux entries precede/follow the switch in data order.
 * On failure the output is unchanged. This validates one connection, not
 * resource conflicts across independent paths. */
struct npu_route_physical {
    struct npu_route_connect switchbox;
    struct npu_route_connect mux[2];
    size_t mux_count;
};
int npu_route_physical_connection(int columns,
                                  const struct npu_route_connect *connection,
                                  struct npu_route_physical *output);

/* Route independent circuit streams on an AIE2P partition. Successful paths
 * also expand to disjoint physical switchbox ports. No packet sharing
 * or multicast is implied by duplicate endpoints: those return -EINVAL.
 * Returns malloc-owned paths on success; output is NULL on failure.
 * -ENOSPC means the negotiated-congestion iteration limit was reached.
 * -ENETUNREACH means there is no path in the topology.
 * Does not access hardware or invoke an external compiler. */
int npu_route_circuits(int columns, const struct npu_route_flow *flows,
                        size_t count, struct npu_route_path **output);
void npu_route_paths_free(struct npu_route_path *paths, size_t count);

#endif
