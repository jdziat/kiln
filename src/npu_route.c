/* SPDX-License-Identifier: MIT */
#include "npu_route.h"

#include <errno.h>
#include <float.h>
#include <stdlib.h>

/* Separate input/output nodes prevent a path from traversing multiple
 * switchbox connections without crossing a wire. Each output can have one
 * driver; independent streams also cannot share an input. */
enum { CHANNELS = 8, PORTS = NPU_BUNDLE_COUNT * CHANNELS,
       TILE_NODES = PORTS * 2, ROWS = 6, MAX_ITERATIONS = 256 };

struct node {
    double distance;
    unsigned history, used, physical_used;
    int predecessor, visited;
};

static int port_id(struct npu_route_port p, int output) {
    return (p.col * ROWS + p.row) * TILE_NODES +
           output * PORTS + p.bundle * CHANNELS + p.channel;
}

static struct npu_route_port port_at(int id) {
    int tile = id / TILE_NODES, port = id % PORTS;
    return (struct npu_route_port){tile / ROWS, tile % ROWS,
                                   port / CHANNELS, port % CHANNELS};
}

static int equal_port(struct npu_route_port a, struct npu_route_port b) {
    return a.col == b.col && a.row == b.row &&
           a.bundle == b.bundle && a.channel == b.channel;
}

static int valid_port(int columns, struct npu_route_port p, int output) {
    int count = output ? npu_route_dest_ports(columns, p.col, p.row, p.bundle) :
                         npu_route_source_ports(columns, p.col, p.row, p.bundle);
    return p.channel >= 0 && p.channel < count;
}

/* AIE2P shim DMA/NOC/PLIO endpoints reach the switch through its South
 * ports. Mapping recovered in MLIR-AIE AIECreatePathFindFlows.cpp,
 * ConvertFlowsToInterconnect; mux North ports face switchbox South ports.
 * The virtual side is checked by valid_port, and each mux North channel is
 * checked as the adjacent switchbox South channel below. */
static int shim_channel(struct npu_route_port p, int output) {
    if (p.bundle == NPU_DMA)
        return output ? p.channel + 2 : (p.channel ? 7 : 3);
    if (p.bundle == NPU_NOC)
        return output ? p.channel + 2 : p.channel + (p.channel < 2 ? 2 : 4);
    if (p.bundle == NPU_PLIO) return p.channel;
    return -1;
}

int npu_route_physical_connection(int columns,
                                  const struct npu_route_connect *connection,
                                  struct npu_route_physical *output) {
    if (!connection || !output) return -EINVAL;
    struct npu_route_port src = connection->source, dst = connection->dest;
    if (columns < 1 || columns > 8 || src.col != dst.col || src.row != dst.row ||
        !valid_port(columns, src, 0) || !valid_port(columns, dst, 1))
        return -EINVAL;
    struct npu_route_physical result = {.switchbox = *connection};
    if (src.row == 0) {
        int input = shim_channel(src, 0), out = shim_channel(dst, 1);
        if (input >= 0) {
            struct npu_route_port north = {src.col, 0, NPU_NORTH, input};
            result.mux[result.mux_count++] = (struct npu_route_connect){src, north};
            result.switchbox.source.bundle = NPU_SOUTH;
            result.switchbox.source.channel = input;
        }
        if (out >= 0) {
            struct npu_route_port north = {dst.col, 0, NPU_NORTH, out};
            result.mux[result.mux_count++] = (struct npu_route_connect){north, dst};
            result.switchbox.dest.bundle = NPU_SOUTH;
            result.switchbox.dest.channel = out;
        }
    }
    src = result.switchbox.source;
    dst = result.switchbox.dest;
    if (!npu_route_legal(columns, src.col, src.row, src.bundle, src.channel,
                         dst.bundle, dst.channel)) return -EINVAL;
    *output = result;
    return 0;
}

static void relax(struct node *nodes, int from, int to) {
    if (nodes[to].visited) return;
    double cost = (1.0 + nodes[to].history * 0.1) *
                  (1.0 + nodes[to].used * 4.0);
    double distance = nodes[from].distance + cost;
    if (distance < nodes[to].distance) {
        nodes[to].distance = distance;
        nodes[to].predecessor = from;
    }
}

static int routable_edge(int columns, struct npu_route_port src,
                         enum npu_bundle bundle, int channel) {
    struct npu_route_connect c = {src, {src.col, src.row, bundle, channel}};
    struct npu_route_physical ignored;
    return src.row ? npu_route_edge(columns, src.col, src.row, src.bundle,
                                    src.channel, bundle, channel) :
                     !npu_route_physical_connection(columns, &c, &ignored);
}

static void successors(struct node *nodes, int columns, int id) {
    struct npu_route_port p = port_at(id);
    if (id % TILE_NODES < PORTS) {
        for (int b = 0; b < NPU_BUNDLE_COUNT; ++b)
            for (int ch = 0; ch < npu_route_dest_ports(columns, p.col, p.row, b); ++ch)
                if (routable_edge(columns, p, b, ch)) {
                    struct npu_route_port dest = {p.col, p.row, b, ch};
                    relax(nodes, id, port_id(dest, 1));
                }
        return;
    }
    switch (p.bundle) {
    case NPU_SOUTH: --p.row; p.bundle = NPU_NORTH; break;
    case NPU_NORTH: ++p.row; p.bundle = NPU_SOUTH; break;
    case NPU_WEST: --p.col; p.bundle = NPU_EAST; break;
    case NPU_EAST: ++p.col; p.bundle = NPU_WEST; break;
    default: return;
    }
    if (valid_port(columns, p, 0)) relax(nodes, id, port_id(p, 0));
}

static int shortest_path(struct node *nodes, int columns,
                          const struct npu_route_flow *flow,
                          struct npu_route_path *path) {
    int total = columns * ROWS * TILE_NODES;
    int source = port_id(flow->source, 0), dest = port_id(flow->dest, 1);
    for (int i = 0; i < total; ++i) {
        nodes[i].distance = DBL_MAX;
        nodes[i].predecessor = -1;
        nodes[i].visited = 0;
    }
    nodes[source].distance = 0;
    for (;;) {
        int next = -1;
        double best = DBL_MAX;
        for (int i = 0; i < total; ++i)
            if (!nodes[i].visited && nodes[i].distance < best) {
                next = i;
                best = nodes[i].distance;
            }
        if (next == -1) return -ENETUNREACH;
        if (next == dest) break;
        nodes[next].visited = 1;
        successors(nodes, columns, next);
    }
    size_t count = 0;
    for (int id = dest; id != source; id = nodes[id].predecessor)
        if (id % TILE_NODES >= PORTS) ++count;
    struct npu_route_connect *connects = malloc(count * sizeof(*connects));
    if (!connects) return -ENOMEM;
    size_t at = count;
    for (int id = dest; id != source; id = nodes[id].predecessor) {
        ++nodes[id].used;
        if (id % TILE_NODES >= PORTS)
            connects[--at] = (struct npu_route_connect){
                port_at(nodes[id].predecessor), port_at(id)};
    }
    ++nodes[source].used;
    free(path->connects);
    path->connects = connects;
    path->count = count;
    return 0;
}

/* Shim virtual endpoints can share a physical switch port, e.g. DMA 0 and
 * NOC 1 both enter through South 3. Count all expanded ports, but penalize an
 * unchanged port only for usage beyond the virtual-node conflict check. */
static int physical_conflicts(struct node *nodes, int columns,
                              const struct npu_route_path *paths, size_t count) {
    int total = columns * ROWS * TILE_NODES, conflicts = 0;
    for (int n = 0; n < total; ++n) nodes[n].physical_used = 0;
    for (int pass = 0; pass < 2; ++pass)
        for (size_t i = 0; i < count; ++i)
            for (size_t j = 0; j < paths[i].count; ++j) {
                struct npu_route_physical p;
                if (npu_route_physical_connection(columns, &paths[i].connects[j], &p))
                    return -EINVAL;
                int ids[] = {port_id(p.switchbox.source, 0), port_id(p.switchbox.dest, 1)};
                int virtual_ids[] = {port_id(paths[i].connects[j].source, 0),
                                     port_id(paths[i].connects[j].dest, 1)};
                for (int k = 0; k < 2; ++k) {
                    if (!pass) {
                        ++nodes[ids[k]].physical_used;
                    } else if (nodes[ids[k]].physical_used >
                               (ids[k] == virtual_ids[k] ? nodes[ids[k]].used : 1)) {
                        ++nodes[virtual_ids[k]].history;
                        ++conflicts;
                    }
                }
            }
    return conflicts;
}

void npu_route_paths_free(struct npu_route_path *paths, size_t count) {
    if (!paths) return;
    for (size_t i = 0; i < count; ++i) free(paths[i].connects);
    free(paths);
}

int npu_route_circuits(int columns, const struct npu_route_flow *flows,
                        size_t count, struct npu_route_path **output) {
    if (!output) return -EINVAL;
    *output = NULL;
    if (columns < 1 || columns > 8 || (count && !flows)) return -EINVAL;
    /* Independent streams cannot exceed the partition's input port count. */
    if (count > (size_t)columns * ROWS * PORTS) return -E2BIG;
    for (size_t i = 0; i < count; ++i) {
        if (!valid_port(columns, flows[i].source, 0) ||
            !valid_port(columns, flows[i].dest, 1)) return -EINVAL;
        for (size_t j = 0; j < i; ++j)
            if (equal_port(flows[i].source, flows[j].source) ||
                equal_port(flows[i].dest, flows[j].dest)) return -EINVAL;
    }
    if (!count) return 0;
    int total = columns * ROWS * TILE_NODES;
    struct node *nodes = calloc((size_t)total, sizeof(*nodes));
    struct npu_route_path *paths = calloc(count, sizeof(*paths));
    if (!nodes || !paths) {
        free(nodes);
        free(paths);
        return -ENOMEM;
    }
    int rc = -ENOSPC;
    for (int iteration = 0; iteration < MAX_ITERATIONS; ++iteration) {
        for (int n = 0; n < total; ++n) nodes[n].used = 0;
        for (size_t i = 0; i < count; ++i) {
            rc = shortest_path(nodes, columns, &flows[i], &paths[i]);
            if (rc) goto done;
        }
        int conflicts = 0;
        for (int n = 0; n < total; ++n)
            if (nodes[n].used > 1) {
                ++nodes[n].history;
                ++conflicts;
            }
        int physical = physical_conflicts(nodes, columns, paths, count);
        if (physical < 0) {
            rc = physical;
            goto done;
        }
        conflicts += physical;
        if (!conflicts) {
            *output = paths;
            free(nodes);
            return 0;
        }
        rc = -ENOSPC;
    }
done:
    free(nodes);
    npu_route_paths_free(paths, count);
    return rc;
}
