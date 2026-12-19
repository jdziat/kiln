/* SPDX-License-Identifier: MIT */
/* Fills a GTT range with the SDMA 6.0 constant-fill packet and checks every
 * output dword, the byte past the range, and the input validation. */
#include <amdoss/gpu.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define DWORDS 100000u /* not a multiple of anything meaningful */

int main(void) {
    amdoss_gpu *gpu = NULL;
    amdoss_gpu_buffer *buf = NULL;
    void *map = NULL;
    int r = amdoss_gpu_open(NULL, &gpu);
    if (r) return r == -ENOENT || r == -EACCES || r == -ENODEV ? 77 : 1;
    const uint64_t bytes = DWORDS * sizeof(uint32_t);
    /* Room for the sentinel dword and for an 8 MiB request, so the oversize
     * case reaches the SDMA packet-size limit rather than the range check. */
    if ((r = amdoss_gpu_buffer_alloc(gpu, (8u << 20) + 4, AMDOSS_GPU_HEAP_GTT, &buf))) goto fail;
    if ((r = amdoss_gpu_buffer_map(buf, &map))) goto fail;
    memset(map, 0xcd, bytes + 4);
    if ((r = amdoss_gpu_buffer_unmap(buf))) goto fail;

    const uint32_t pattern = 0xa5c3f00du;
    if ((r = amdoss_gpu_fill(gpu, buf, 0, bytes, pattern))) goto fail;
    if ((r = amdoss_gpu_buffer_map(buf, &map))) goto fail;
    for (uint32_t i = 0; i < DWORDS; ++i) {
        if (((uint32_t *)map)[i] != pattern) {
            fprintf(stderr, "out[%u] = 0x%08x, want 0x%08x\n", i, ((uint32_t *)map)[i], pattern);
            r = -EIO; goto fail;
        }
    }
    if (((uint32_t *)map)[DWORDS] != 0xcdcdcdcdu) {
        fprintf(stderr, "sentinel past the range changed\n");
        r = -EIO; goto fail;
    }
    if ((r = amdoss_gpu_buffer_unmap(buf))) goto fail;

    /* A sub-range leaves the surrounding dwords alone. */
    if ((r = amdoss_gpu_fill(gpu, buf, 8, 16, 0x11223344u))) goto fail;
    if ((r = amdoss_gpu_buffer_map(buf, &map))) goto fail;
    uint32_t *w = map;
    if (w[0] != pattern || w[1] != pattern || w[2] != 0x11223344u ||
        w[5] != 0x11223344u || w[6] != pattern) {
        fprintf(stderr, "sub-range fill wrong: %08x %08x %08x %08x %08x\n",
                w[0], w[1], w[2], w[5], w[6]);
        r = -EIO; goto fail;
    }
    if ((r = amdoss_gpu_buffer_unmap(buf))) goto fail;

    /* Multi-packet chunked fill (> 4 MiB hardware packet limit) in one IB. */
    if ((r = amdoss_gpu_buffer_map(buf, &map))) goto fail;
    ((uint32_t *)map)[(8u << 20) / 4] = 0xfeedfaceu;
    if ((r = amdoss_gpu_buffer_unmap(buf))) goto fail;
    if ((r = amdoss_gpu_fill(gpu, buf, 0, 8u << 20, 0x55aa33ccu))) goto fail;
    if ((r = amdoss_gpu_buffer_map(buf, &map))) goto fail;
    w = map;
    if (w[0] != 0x55aa33ccu || w[(4u << 20) / 4 - 1] != 0x55aa33ccu ||
        w[(4u << 20) / 4] != 0x55aa33ccu || w[(8u << 20) / 4 - 1] != 0x55aa33ccu ||
        w[(8u << 20) / 4] != 0xfeedfaceu) {
        fprintf(stderr, "chunked 8 MiB fill mismatch\n");
        r = -EIO; goto fail;
    }
    if ((r = amdoss_gpu_buffer_unmap(buf))) goto fail;

    /* Validation: unaligned counts, misaligned offsets, and out-of-range calls. */
    if (amdoss_gpu_fill(gpu, buf, 0, 7, 1) != -EINVAL) { r = -EINVAL; goto fail; }
    if (amdoss_gpu_fill(gpu, buf, 0, (8u << 20) + 8, 1) != -EINVAL) { r = -EINVAL; goto fail; }
    if (amdoss_gpu_fill(gpu, buf, bytes - 3, 8, 1) != -EINVAL) { r = -EINVAL; goto fail; }
    if (amdoss_gpu_fill(gpu, NULL, 0, 4, 1) != -EINVAL) { r = -EINVAL; goto fail; }

    printf("PASS: filled %u dwords + chunked 8 MiB with SDMA 6.0 constant fill\n", DWORDS);
    amdoss_gpu_buffer_free(buf); amdoss_gpu_close(gpu);
    return 0;
fail:
    if (r != -ENOTSUP) fprintf(stderr, "gpu fill failed: %d\n", r);
    amdoss_gpu_buffer_free(buf); amdoss_gpu_close(gpu);
    return r == -ENOTSUP ? 77 : 1;
}

