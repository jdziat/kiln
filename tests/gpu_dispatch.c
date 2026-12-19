/* SPDX-License-Identifier: MIT */
/* Runs c[i] = a[i] + b[i] on the GPU's compute queue and checks every result. */
#include <amdoss/gpu.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* GFX11 wave32 code assembled with llvm-mc -mcpu=gfx1151 from:
 *   s_lshl_b32 s8, s7, 6            ; workgroup x * 64
 *   v_and_b32 v0, 0x3ff, v0         ; local x
 *   v_add_nc_u32 v0, s8, v0         ; global index i
 *   v_cmp_gt_u32 vcc_lo, s6, v0     ; i < n
 *   s_and_saveexec_b32 s9, vcc_lo
 *   s_cbranch_execz end
 *   v_lshlrev_b32 v1, 2, v0
 *   global_load_b32 v2, v1, s[0:1]  ; a[i]
 *   global_load_b32 v3, v1, s[2:3]  ; b[i]
 *   s_waitcnt vmcnt(0)
 *   v_add_nc_u32 v2, v2, v3
 *   global_store_b32 v1, v2, s[4:5] ; c[i]
 * end: s_endpgm
 * User data: s[0:1]=a, s[2:3]=b, s[4:5]=c, s6=n; s7 is the workgroup id. */
static const uint32_t vector_add[] = { 0x84088607, 0x360000ff, 0x000003ff, 0x4a000008, 0x7c980006, 0xbe89206a, 0xbfa50009, 0x30020082, 0xdc520000, 0x02000001, 0xdc520000, 0x03020001, 0xbf8903f7, 0x4a040702, 0xdc6a0000, 0x00040201, 0xbfb00000 };

#define COUNT 100003u /* not a multiple of the workgroup size */

int main(void) {
    amdoss_gpu *gpu = NULL;
    amdoss_gpu_buffer *code = NULL, *a = NULL, *b = NULL, *c = NULL;
    void *map = NULL;
    int r = amdoss_gpu_open(NULL, &gpu);
    if (r) return r == -ENOENT || r == -EACCES || r == -ENODEV ? 77 : 1;
    const uint64_t bytes = COUNT * sizeof(uint32_t);
    if ((r = amdoss_gpu_buffer_alloc(gpu, 4096, AMDOSS_GPU_HEAP_GTT, &code)) ||
        (r = amdoss_gpu_buffer_alloc(gpu, bytes, AMDOSS_GPU_HEAP_GTT, &a)) ||
        (r = amdoss_gpu_buffer_alloc(gpu, bytes, AMDOSS_GPU_HEAP_GTT, &b)) ||
        (r = amdoss_gpu_buffer_alloc(gpu, bytes + 4, AMDOSS_GPU_HEAP_VRAM, &c))) goto fail;
    if ((r = amdoss_gpu_buffer_map(code, &map))) goto fail;
    memcpy(map, vector_add, sizeof(vector_add));
    if ((r = amdoss_gpu_buffer_unmap(code)) || (r = amdoss_gpu_buffer_map(a, &map))) goto fail;
    for (uint32_t i = 0; i < COUNT; ++i) ((uint32_t *)map)[i] = i * 3u;
    if ((r = amdoss_gpu_buffer_unmap(a)) || (r = amdoss_gpu_buffer_map(b, &map))) goto fail;
    for (uint32_t i = 0; i < COUNT; ++i) ((uint32_t *)map)[i] = 0x10000000u - i;
    if ((r = amdoss_gpu_buffer_unmap(b)) || (r = amdoss_gpu_buffer_map(c, &map))) goto fail;
    memset(map, 0xcd, bytes + 4);
    if ((r = amdoss_gpu_buffer_unmap(c))) goto fail;

    uint64_t pa = amdoss_gpu_buffer_address(a), pb = amdoss_gpu_buffer_address(b);
    uint64_t pc = amdoss_gpu_buffer_address(c);
    uint32_t user[7] = { (uint32_t)pa, (uint32_t)(pa >> 32), (uint32_t)pb, (uint32_t)(pb >> 32),
                         (uint32_t)pc, (uint32_t)(pc >> 32), COUNT };
    amdoss_gpu_buffer *buffers[] = { a, b, c };
    struct amdoss_gpu_dispatch dispatch = {
        .code = code, .vgpr_count = 4, .user_data = user, .user_data_count = 7,
        .workgroup_size = { 64, 1, 1 }, .grid_workgroups = { (COUNT + 63) / 64, 1, 1 },
        .buffers = buffers, .buffer_count = 3 };
    if ((r = amdoss_gpu_dispatch(gpu, &dispatch))) goto fail;
    if ((r = amdoss_gpu_buffer_map(c, &map))) goto fail;
    for (uint32_t i = 0; i < COUNT; ++i) {
        uint32_t want = i * 3u + 0x10000000u - i;
        if (((uint32_t *)map)[i] != want) {
            fprintf(stderr, "c[%u] = 0x%08x, want 0x%08x\n", i, ((uint32_t *)map)[i], want);
            r = -EIO; goto fail;
        }
    }
    /* The bounds check must keep the shader from writing past n. */
    if (((uint32_t *)map)[COUNT] != 0xcdcdcdcdu) { r = -EIO; goto fail; }
    if ((r = amdoss_gpu_buffer_unmap(c))) goto fail;

    dispatch.code_offset = 4;
    if (amdoss_gpu_dispatch(gpu, &dispatch) != -EINVAL) { r = -EIO; goto fail; }
    printf("PASS: GPU computed %u vector-add results\n", COUNT);
    amdoss_gpu_buffer_free(c); amdoss_gpu_buffer_free(b); amdoss_gpu_buffer_free(a);
    amdoss_gpu_buffer_free(code); amdoss_gpu_close(gpu);
    return 0;
fail:
    if (r != -ENOTSUP) fprintf(stderr, "gpu dispatch failed: %d\n", r);
    amdoss_gpu_buffer_free(c); amdoss_gpu_buffer_free(b); amdoss_gpu_buffer_free(a);
    amdoss_gpu_buffer_free(code); amdoss_gpu_close(gpu);
    return r == -ENOTSUP ? 77 : 1;
}
