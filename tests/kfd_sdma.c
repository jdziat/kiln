/* SPDX-License-Identifier: MIT */
/*
 * Drives an SDMA copy through KFD and checks the destination against the CPU.
 *
 * The copy is issued as an SDMA command stream on a queue created with
 * KFD_IOC_QUEUE_TYPE_SDMA, which is PM4-format, not AQL. Exits 77 when the
 * device cannot give an SDMA queue, so a machine without one reports a skip
 * rather than a failure.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "amdoss/gpu.h"
#include "amdoss/kfd.h"
#include "amdoss/uapi/kfd_ioctl.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s (errno %d)\n", __FILE__, __LINE__, #x, errno); result = 1; goto out; } } while (0)

#define WORDS 4096u

int main(void) {
    amdoss_gpu *gpu = NULL;
    amdoss_kfd *kfd = NULL;
    amdoss_kfd_queue *queue = NULL;
    amdoss_gpu_buffer *src = NULL, *dst = NULL;
    int result = 1;

    if (amdoss_gpu_open(NULL, &gpu) != 0) return 77;
    int fd = amdoss_gpu_fd(gpu);
    if (fd < 0) { result = 77; goto out; }
    if (amdoss_kfd_open(NULL, fd, &kfd) != 0) { result = 77; goto out; }

    /* An SDMA queue. -ENOTSUP or -EINVAL means this device will not give one. */
    int r = amdoss_kfd_queue_create_type(kfd, KFD_IOC_QUEUE_TYPE_SDMA, 256, &queue);
    if (r) { fprintf(stderr, "SDMA queue unavailable: %d\n", r); result = 77; goto out; }

    /* COMPUTE_AQL still comes back through the same entry point. */
    amdoss_kfd_queue *aql = NULL;
    CHECK(amdoss_kfd_queue_create_type(kfd, KFD_IOC_QUEUE_TYPE_COMPUTE_AQL, 64, &aql) == 0);
    amdoss_kfd_queue_destroy(aql);

    /* Rejected types and arguments. */
    amdoss_kfd_queue *none = NULL;
    CHECK(amdoss_kfd_queue_create_type(kfd, 99u, 64, &none) == -ENOTSUP);
    CHECK(none == NULL);
    if (amdoss_kfd_sdma_xgmi_engines(kfd) == 0) {
        amdoss_kfd_queue *xgmi = NULL;
        CHECK(amdoss_kfd_queue_create_type(kfd, KFD_IOC_QUEUE_TYPE_SDMA_XGMI, 256, &xgmi) < 0);
        CHECK(xgmi == NULL);
    }

    const uint64_t bytes = WORDS * 4;
    CHECK(amdoss_gpu_buffer_alloc(gpu, bytes, AMDOSS_GPU_HEAP_GTT, &src) == 0);
    CHECK(amdoss_gpu_buffer_alloc(gpu, bytes, AMDOSS_GPU_HEAP_GTT, &dst) == 0);

    void *src_map = NULL, *dst_map = NULL;
    CHECK(amdoss_gpu_buffer_map(src, &src_map) == 0);
    CHECK(amdoss_gpu_buffer_map(dst, &dst_map) == 0);

    uint32_t *in = src_map;
    for (uint32_t i = 0; i < WORDS; i++) in[i] = 0x9e3779b9u * i + 7u;
    memset(dst_map, 0, bytes);

    CHECK(amdoss_kfd_sdma_copy(queue, amdoss_gpu_buffer_address(src),
                               amdoss_gpu_buffer_address(dst), (uint32_t)bytes) == 0);

    /* Arguments that cannot be a copy. */
    CHECK(amdoss_kfd_sdma_copy(NULL, 0, 0, 4) == -EINVAL);
    CHECK(amdoss_kfd_sdma_copy(queue, amdoss_gpu_buffer_address(src),
                               amdoss_gpu_buffer_address(dst), 3) == -EINVAL);

    const uint32_t *out = dst_map;
    for (uint32_t i = 0; i < WORDS; i++)
        CHECK(out[i] == 0x9e3779b9u * i + 7u);

    if (amdoss_kfd_sdma_xgmi_engines(kfd) > 0) {
        amdoss_kfd_queue *xgmi = NULL;
        CHECK(amdoss_kfd_queue_create_type(kfd, KFD_IOC_QUEUE_TYPE_SDMA_XGMI, 256, &xgmi) == 0);
        memset(dst_map, 0, bytes);
        int xr = amdoss_kfd_sdma_copy(xgmi, amdoss_gpu_buffer_address(src),
                                      amdoss_gpu_buffer_address(dst), (uint32_t)bytes);
        amdoss_kfd_queue_destroy(xgmi);
        CHECK(xr == 0);
        for (uint32_t i = 0; i < WORDS; i++)
            CHECK(out[i] == 0x9e3779b9u * i + 7u);
    }

    printf("PASS: SDMA copy of %u bytes through KFD matched the CPU model\n", (unsigned)bytes);
    result = 0;

out:
    if (dst) amdoss_gpu_buffer_free(dst);
    if (src) amdoss_gpu_buffer_free(src);
    if (queue) amdoss_kfd_queue_destroy(queue);
    if (kfd) amdoss_kfd_close(kfd);
    if (gpu) amdoss_gpu_close(gpu);
    return result;
}
