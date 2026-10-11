/* SPDX-License-Identifier: MIT */
/* Two kernels in one code object, to exercise multi-kernel loading. */
__kernel void fill_a(__global uint *c) {
    uint i = __builtin_amdgcn_workgroup_id_x() * 64u + __builtin_amdgcn_workitem_id_x();
    c[i] = i + 1u;
}

__kernel void fill_b(__global uint *c) {
    uint i = __builtin_amdgcn_workgroup_id_x() * 64u + __builtin_amdgcn_workitem_id_x();
    c[i] = 0x100u + i;
}
