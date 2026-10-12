/* SPDX-License-Identifier: MIT */
/* Shares one buffer between the NPU and GPU. The NPU allocates a shmem BO and
 * exports it as a dma-buf; the GPU imports that dma-buf, fills it with SDMA,
 * and the NPU-side mapping is checked to observe the GPU's writes. This proves
 * both devices address the same memory. */
#include <amdoss/npu.h>
#include <amdoss/gpu.h>

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define WORDS 4096u

int main(void) {
    amdoss_npu *npu = NULL;
    amdoss_gpu *gpu = NULL;
    int rc = amdoss_npu_open(&npu, NULL);
    if (rc) return rc == -ENODEV || rc == -ENOENT || rc == -EACCES ? 77 : 1;
    rc = amdoss_gpu_open(NULL, &gpu);
    if (rc) { amdoss_npu_close(npu); return rc == -ENODEV || rc == -ENOENT || rc == -EACCES ? 77 : 1; }

    amdoss_npu_buffer *npu_bo = NULL;
    if ((rc = amdoss_npu_buffer_create(npu, WORDS * sizeof(uint32_t),
                                       AMDOSS_NPU_BUFFER_SHMEM, &npu_bo))) goto fail;
    void *npu_map = amdoss_npu_buffer_map(npu_bo);
    if (!npu_map) { rc = -EIO; goto fail; }
    memset(npu_map, 0x11, WORDS * sizeof(uint32_t));

    int fd = -1;
    if ((rc = amdoss_npu_buffer_export_fd(npu_bo, &fd))) goto fail;

    amdoss_gpu_buffer *gpu_bo = NULL;
    if ((rc = amdoss_gpu_buffer_import_dmabuf(gpu, fd, &gpu_bo))) goto fail;
    if (amdoss_gpu_buffer_size(gpu_bo) < WORDS * sizeof(uint32_t)) {
        fprintf(stderr, "imported buffer too small: %llu\n",
                (unsigned long long)amdoss_gpu_buffer_size(gpu_bo));
        rc = -EIO; goto fail;
    }

    /* The GPU writes the whole range; the NPU-side mapping must see it. */
    const uint32_t pattern = 0x7e57c0deu;
    if ((rc = amdoss_gpu_fill(gpu, gpu_bo, 0, WORDS * sizeof(uint32_t), pattern))) goto fail;

    uint32_t *w = amdoss_npu_buffer_map(npu_bo);
    if (!w) { rc = -EIO; goto fail; }
    for (uint32_t i = 0; i < WORDS; ++i) {
        if (w[i] != pattern) {
            fprintf(stderr, "npu saw 0x%08x at %u, want 0x%08x\n", w[i], i, pattern);
            rc = -EIO; goto fail;
        }
    }
    printf("PASS: GPU wrote %u dwords through a dma-buf shared with the NPU\n", WORDS);

    /* Reverse direction: the NPU writes, and the GPU observes the change by
     * copying the shared buffer out with SDMA and reading the destination. */
    memset(w, 0x22, WORDS * sizeof(uint32_t));
    amdoss_gpu_buffer *dst = NULL;
    if ((rc = amdoss_gpu_buffer_alloc(gpu, WORDS * sizeof(uint32_t), AMDOSS_GPU_HEAP_GTT, &dst))) goto fail;
    if ((rc = amdoss_gpu_copy(gpu, dst, 0, gpu_bo, 0, WORDS * sizeof(uint32_t)))) goto fail;
    void *dst_map = NULL;
    if ((rc = amdoss_gpu_buffer_map(dst, &dst_map))) goto fail;
    if (((uint32_t *)dst_map)[0] != 0x22222222u || ((uint32_t *)dst_map)[WORDS - 1] != 0x22222222u) {
        fprintf(stderr, "GPU copy of NPU write wrong: %08x ... %08x\n",
                ((uint32_t *)dst_map)[0], ((uint32_t *)dst_map)[WORDS - 1]);
        rc = -EIO; goto fail;
    }
    amdoss_gpu_buffer_free(dst);
    printf("PASS: GPU read back the NPU's write to the shared dma-buf\n");

    close(fd);
    amdoss_gpu_buffer_free(gpu_bo);
    amdoss_npu_buffer_destroy(npu_bo);

    /* Also exercise the reverse ownership: the GPU allocates and exports the
     * dma-buf and the NPU imports it. After the import the NPU mapping must
     * report a usable device address so commands can target the buffer. */
    amdoss_gpu_buffer *gbo2 = NULL;
    if ((rc = amdoss_gpu_buffer_alloc(gpu, WORDS * sizeof(uint32_t), AMDOSS_GPU_HEAP_GTT, &gbo2))) goto fail;
    if ((rc = amdoss_gpu_fill(gpu, gbo2, 0, WORDS * sizeof(uint32_t), 0x12345678u))) goto fail;
    int gfd = -1;
    if ((rc = amdoss_gpu_buffer_export_dmabuf(gbo2, &gfd))) goto fail;
    amdoss_npu_buffer *nbo2 = NULL;
    if ((rc = amdoss_npu_buffer_import_fd(npu, gfd, &nbo2))) goto fail;
    uint32_t *nw2 = amdoss_npu_buffer_map(nbo2);
    if (!nw2) { rc = -EIO; goto fail; }
    for (uint32_t i = 0; i < WORDS; ++i) {
        if (nw2[i] != 0x12345678u) {
            fprintf(stderr, "npu import saw 0x%08x at %u\n", nw2[i], i);
            rc = -EIO; goto fail;
        }
    }
    if (amdoss_npu_buffer_device_address(nbo2) == 0 ||
        amdoss_npu_buffer_device_address(nbo2) == UINT64_MAX) {
        fprintf(stderr, "imported NPU buffer has no usable device address\n");
        rc = -EIO; goto fail;
    }
    printf("PASS: NPU imported a GPU dma-buf (device address 0x%llx)\n",
           (unsigned long long)amdoss_npu_buffer_device_address(nbo2));
    close(gfd);
    amdoss_npu_buffer_destroy(nbo2);
    amdoss_gpu_buffer_free(gbo2);

    amdoss_gpu_close(gpu);
    amdoss_npu_close(npu);
    return 0;
fail:
    fprintf(stderr, "gpu-npu dma-buf test failed: %s\n", strerror(-rc));
    if (fd >= 0) close(fd);
    amdoss_gpu_buffer_free(gpu_bo);
    amdoss_npu_buffer_destroy(npu_bo);
    amdoss_gpu_close(gpu);
    amdoss_npu_close(npu);
    return 1;
}

