/* SPDX-License-Identifier: MIT */
/* Compiled by CMake into vadd.co, a real AMDHSA code object. */
__kernel void vadd(__global const uint *a, __global const uint *b, __global uint *c, uint n) {
    uint i = __builtin_amdgcn_workgroup_id_x() * 64u + __builtin_amdgcn_workitem_id_x();
    if (i < n) c[i] = a[i] + b[i];
}
