/* SPDX-License-Identifier: MIT */
/* Compiled by CMake into grid2d.co. Uses a two-dimensional global id so the
 * launcher must enable the second workgroup-id SGPR and pass a 2D grid. */
__kernel void grid2d(__global uint *out, uint rows, uint cols) {
    uint x = __builtin_amdgcn_workgroup_id_x() * 16u + __builtin_amdgcn_workitem_id_x();
    uint y = __builtin_amdgcn_workgroup_id_y();
    if (y < rows && x < cols) out[y * cols + x] = y * 1000u + x;
}
