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

#include "kiln/gpu.h"
#include "kiln/kfd.h"
#include "kiln/uapi/kfd_ioctl.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s (errno %d)\n", __FILE__, __LINE__, #x, errno); result = 1; goto out; } } while (0)

#define WORDS 4096u

int main(void) {
    kiln_gpu *gpu = NULL;
    kiln_kfd *kfd = NULL;
    kiln_kfd_queue *queue = NULL;
    kiln_gpu_buffer *src = NULL, *dst = NULL;
    int result = 1;

    if (kiln_gpu_open(NULL, &gpu) != 0) return 77;
    int fd = kiln_gpu_fd(gpu);
    if (fd < 0) { result = 77; goto out; }
    if (kiln_kfd_open(NULL, fd, &kfd) != 0) { result = 77; goto out; }

    /* An SDMA queue. -ENOTSUP or -EINVAL means this device will not give one. */
    int r = kiln_kfd_queue_create_type(kfd, KFD_IOC_QUEUE_TYPE_SDMA, 256, &queue);
    if (r) { fprintf(stderr, "SDMA queue unavailable: %d\n", r); result = 77; goto out; }

    /* COMPUTE_AQL still comes back through the same entry point. */
    kiln_kfd_queue *aql = NULL;
    CHECK(kiln_kfd_queue_create_type(kfd, KFD_IOC_QUEUE_TYPE_COMPUTE_AQL, 64, &aql) == 0);
    kiln_kfd_queue_destroy(aql);

    /* Rejected types and arguments. */
    kiln_kfd_queue *none = NULL;
    CHECK(kiln_kfd_queue_create_type(kfd, 99u, 64, &none) == -ENOTSUP);
    CHECK(none == NULL);
    if (kiln_kfd_sdma_xgmi_engines(kfd) == 0) {
        kiln_kfd_queue *xgmi = NULL;
        CHECK(kiln_kfd_queue_create_type(kfd, KFD_IOC_QUEUE_TYPE_SDMA_XGMI, 256, &xgmi) < 0);
        CHECK(xgmi == NULL);
    }

    const uint64_t bytes = WORDS * 4;
    CHECK(kiln_gpu_buffer_alloc(gpu, bytes, KILN_GPU_HEAP_GTT, &src) == 0);
    CHECK(kiln_gpu_buffer_alloc(gpu, bytes, KILN_GPU_HEAP_GTT, &dst) == 0);

    void *src_map = NULL, *dst_map = NULL;
    CHECK(kiln_gpu_buffer_map(src, &src_map) == 0);
    CHECK(kiln_gpu_buffer_map(dst, &dst_map) == 0);

    uint32_t *in = src_map;
    for (uint32_t i = 0; i < WORDS; i++) in[i] = 0x9e3779b9u * i + 7u;
    memset(dst_map, 0, bytes);

    CHECK(kiln_kfd_sdma_copy(queue, kiln_gpu_buffer_address(src),
                               kiln_gpu_buffer_address(dst), (uint32_t)bytes) == 0);

    /* Arguments that cannot be a copy. */
    CHECK(kiln_kfd_sdma_copy(NULL, 0, 0, 4) == -EINVAL);
    CHECK(kiln_kfd_sdma_copy(queue, kiln_gpu_buffer_address(src),
                               kiln_gpu_buffer_address(dst), 3) == -EINVAL);

    const uint32_t *out = dst_map;
    for (uint32_t i = 0; i < WORDS; i++)
        CHECK(out[i] == 0x9e3779b9u * i + 7u);

    if (kiln_kfd_sdma_xgmi_engines(kfd) > 0) {
        kiln_kfd_queue *xgmi = NULL;
        CHECK(kiln_kfd_queue_create_type(kfd, KFD_IOC_QUEUE_TYPE_SDMA_XGMI, 256, &xgmi) == 0);
        memset(dst_map, 0, bytes);
        int xr = kiln_kfd_sdma_copy(xgmi, kiln_gpu_buffer_address(src),
                                      kiln_gpu_buffer_address(dst), (uint32_t)bytes);
        kiln_kfd_queue_destroy(xgmi);
        CHECK(xr == 0);
        for (uint32_t i = 0; i < WORDS; i++)
            CHECK(out[i] == 0x9e3779b9u * i + 7u);
    }

    printf("PASS: SDMA copy of %u bytes through KFD matched the CPU model\n", (unsigned)bytes);
    result = 0;

out:
    if (dst) kiln_gpu_buffer_free(dst);
    if (src) kiln_gpu_buffer_free(src);
    if (queue) kiln_kfd_queue_destroy(queue);
    if (kfd) kiln_kfd_close(kfd);
    if (gpu) kiln_gpu_close(gpu);
    return result;
}
