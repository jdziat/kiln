/* SPDX-License-Identifier: MIT */
/* Compiled at -O0 so the array spills into scratch memory. The launcher does
 * not program a scratch buffer, so it must reject this kernel rather than run
 * it with a wrong register map. */
__kernel void scratch(__global uint *c, uint n, uint seed) {
    uint tmp[64];
    uint i = __builtin_amdgcn_workgroup_id_x() * 64u + __builtin_amdgcn_workitem_id_x();
    for (uint k = 0; k < 64; ++k) tmp[(k * seed + i) & 63u] = k + i;
    uint s = 0;
    for (uint k = 0; k < 64; ++k) s += tmp[(k * 7u + seed) & 63u];
    if (i < n) c[i] = s;
}
