/* SPDX-License-Identifier: MIT */
/* Compiled by CMake into local.co. Uses an LDS array plus a by-value
 * argument, so the loader sees a code object with a non-zero group segment
 * size. */
__kernel void local_sum(__global const uint *in, __global uint *out, uint add) {
    __local uint scratch[64];
    uint lid = __builtin_amdgcn_workitem_id_x();
    uint gid = __builtin_amdgcn_workgroup_id_x() * 64u + lid;
    scratch[lid] = in[gid];
    __builtin_amdgcn_s_barrier();
    out[gid] = scratch[lid] + add;
}
