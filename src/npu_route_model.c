/* SPDX-License-Identifier: MIT */
#include "npu_route_model.h"

static int is_in(enum npu_bundle b, unsigned mask) { return (mask >> b) & 1u; }
#define B(x) (1u << (x))

static int valid(int cols, int col, int row, enum npu_bundle bundle) {
    return cols > 0 && cols <= 8 && col >= 0 && col < cols &&
           row >= 0 && row < 6 && (unsigned)bundle < NPU_BUNDLE_COUNT;
}

static int edge_ports(int cols, int col, enum npu_bundle bundle) {
    if (bundle == NPU_WEST) return col ? 4 : 0;
    if (bundle == NPU_EAST) return col + 1 < cols ? 4 : 0;
    return -1;
}

static int shim_mux_ports(enum npu_bundle bundle, int source) {
    switch (bundle) {
    case NPU_DMA: return 2;
    case NPU_NOC: return 4;
    case NPU_PLIO: return source ? 8 : 6;
    case NPU_SOUTH: return source ? 6 : 8;
    default: return 0;
    }
}

int npu_route_source_ports(int cols, int col, int row, enum npu_bundle bundle) {
    if (!valid(cols, col, row, bundle)) return 0;
    int edge = edge_ports(cols, col, bundle);
    int n = 0;
    if (row == 1) {
        switch (bundle) {
        case NPU_DMA: case NPU_SOUTH: n = 6; break;
        case NPU_NORTH: n = 4; break;
        case NPU_TRACE: case NPU_TILE_CONTROL: n = 1; break;
        default: break;
        }
    } else if (row == 0) {
        if (edge >= 0) return edge;
        switch (bundle) {
        case NPU_FIFO: case NPU_TRACE: case NPU_TILE_CONTROL: n = 1; break;
        case NPU_NORTH: n = 4; break;
        case NPU_SOUTH: n = 8; break;
        default: break;
        }
        if (!n) n = shim_mux_ports(bundle, 1);
    } else {
        if (edge >= 0) return edge;
        switch (bundle) {
        case NPU_CORE: case NPU_FIFO: case NPU_TILE_CONTROL: n = 1; break;
        case NPU_DMA: case NPU_TRACE: n = 2; break;
        case NPU_NORTH: n = row == 5 ? 0 : 4; break;
        case NPU_SOUTH: n = 6; break;
        default: break;
        }
    }
    return n;
}

int npu_route_dest_ports(int cols, int col, int row, enum npu_bundle bundle) {
    if (!valid(cols, col, row, bundle)) return 0;
    int edge = edge_ports(cols, col, bundle);
    int n = 0;
    if (row == 1) {
        switch (bundle) {
        case NPU_DMA: case NPU_NORTH: n = 6; break;
        case NPU_SOUTH: n = 4; break;
        case NPU_TILE_CONTROL: n = 1; break;
        default: break;
        }
    } else if (row == 0) {
        if (edge >= 0) return edge;
        switch (bundle) {
        case NPU_FIFO: case NPU_TILE_CONTROL: n = 1; break;
        case NPU_NORTH: case NPU_SOUTH: n = 6; break;
        default: break;
        }
        if (!n) n = shim_mux_ports(bundle, 0);
    } else {
        if (edge >= 0) return edge;
        switch (bundle) {
        case NPU_CORE: case NPU_FIFO: case NPU_TILE_CONTROL: n = 1; break;
        case NPU_DMA: n = 2; break;
        case NPU_NORTH: n = row == 5 ? 0 : 6; break;
        case NPU_SOUTH: n = 4; break;
        default: break;
        }
    }
    return n;
}

int npu_route_legal(int cols, int col, int row, enum npu_bundle src, int src_ch,
                    enum npu_bundle dst, int dst_ch) {
    if (src_ch < 0 || dst_ch < 0 || src_ch >= npu_route_source_ports(cols, col, row, src) ||
        dst_ch >= npu_route_dest_ports(cols, col, row, dst))
        return 0;
    if (row == 1) {
        if (src == NPU_DMA) {
            if (dst == NPU_DMA) return src_ch == dst_ch;
            return is_in(dst, B(NPU_TILE_CONTROL) | B(NPU_SOUTH) | B(NPU_NORTH));
        }
        if (src == NPU_TILE_CONTROL) {
            if (dst == NPU_DMA) return dst_ch == 5;
            return is_in(dst, B(NPU_SOUTH) | B(NPU_NORTH));
        }
        if (is_in(src, B(NPU_SOUTH) | B(NPU_NORTH))) {
            if (is_in(dst, B(NPU_DMA) | B(NPU_TILE_CONTROL))) return 1;
            if (is_in(dst, B(NPU_SOUTH) | B(NPU_NORTH))) return src_ch == dst_ch;
        }
        if (src == NPU_TRACE) {
            if (dst == NPU_DMA) return dst_ch == 5;
            return dst == NPU_SOUTH;
        }
        return 0;
    }
    if (row == 0) {
        /* These endpoints exist only in the combined routing graph. */
        unsigned virtual_ports = B(NPU_DMA) | B(NPU_NOC) | B(NPU_PLIO);
        if (is_in(src, virtual_ports) || is_in(dst, virtual_ports)) return 0;
        if (src == NPU_TILE_CONTROL) return dst != NPU_TILE_CONTROL;
        if (is_in(src, B(NPU_FIFO) | B(NPU_SOUTH)))
            return is_in(dst, B(NPU_TILE_CONTROL) | B(NPU_FIFO) | B(NPU_SOUTH) |
                                  B(NPU_WEST) | B(NPU_NORTH) | B(NPU_EAST));
        if (is_in(src, B(NPU_WEST) | B(NPU_NORTH) | B(NPU_EAST))) {
            if (src == dst) return src_ch == dst_ch;
            return is_in(dst, B(NPU_TILE_CONTROL) | B(NPU_FIFO) | B(NPU_SOUTH) |
                                  B(NPU_WEST) | B(NPU_NORTH) | B(NPU_EAST));
        }
        if (src == NPU_TRACE) return is_in(dst, B(NPU_FIFO) | B(NPU_SOUTH));
        return 0;
    }
    if (is_in(src, B(NPU_DMA) | B(NPU_FIFO) | B(NPU_SOUTH) | B(NPU_WEST) |
                       B(NPU_NORTH) | B(NPU_EAST)))
        if (is_in(dst, B(NPU_CORE) | B(NPU_DMA) | B(NPU_TILE_CONTROL) | B(NPU_FIFO) |
                           B(NPU_SOUTH) | B(NPU_WEST) | B(NPU_NORTH) | B(NPU_EAST)))
            return src == dst ? src_ch == dst_ch : 1;
    if (src == NPU_CORE) return dst != NPU_CORE;
    if (src == NPU_TILE_CONTROL) return dst != NPU_TILE_CONTROL && dst != NPU_DMA;
    if (src == NPU_TRACE) {
        if (dst == NPU_DMA) return dst_ch == 0;
        return is_in(dst, B(NPU_FIFO) | B(NPU_SOUTH));
    }
    return 0;
}

int npu_route_edge(int cols, int col, int row, enum npu_bundle src, int src_ch,
                   enum npu_bundle dst, int dst_ch) {
    if (src_ch < 0 || dst_ch < 0 ||
        src_ch >= npu_route_source_ports(cols, col, row, src) ||
        dst_ch >= npu_route_dest_ports(cols, col, row, dst))
        return 0;
    if (row == 0) {
        unsigned virtual_ports = B(NPU_DMA) | B(NPU_NOC) | B(NPU_PLIO);
        if (is_in(src, virtual_ports) || is_in(dst, virtual_ports)) return 1;
    }
    return npu_route_legal(cols, col, row, src, src_ch, dst, dst_ch);
}
