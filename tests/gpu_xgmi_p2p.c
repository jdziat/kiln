/* SPDX-License-Identifier: MIT */
/* Live multi-GPU XGMI P2P validation (e.g. 2x AMD Instinct MI325X).
 * Verifies:
 *   1. Multi-GPU enumeration via kiln_gpu_enumerate()
 *   2. Shared /dev/kfd process handle across two GPUs in one process
 *   3. Direct XGMI IO link detection and hive_id verification
 *   4. HBM/VRAM allocation on GPU0 + GPU1 with EXT_COHERENT
 *   5. Zero-copy peer mapping of GPU1 HBM into GPU0's page tables
 *   6. Live XGMI SDMA P2P copy (64 MiB GPU0 HBM -> GPU1 HBM) & bandwidth!
 * Exits 77 (CTest SKIP) on single-GPU or non-XGMI machines. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <kiln/gpu.h>
#include <kiln/kfd.h>
#include <kiln/uapi/kfd_ioctl.h>

#include <errno.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

int main(void) {
    char nodes[16][64];
    uint32_t ngpu = 0;
    if (kiln_gpu_enumerate(nodes, 16, &ngpu) != 0 || ngpu < 2u) {
        fprintf(stderr, "SKIP: fewer than 2 AMD GPUs present (found %u)\n", ngpu);
        return 77;
    }

    kiln_gpu *gpu0 = NULL, *gpu1 = NULL;
    kiln_kfd *kfd0 = NULL, *kfd1 = NULL;
    kiln_kfd_buffer *hbm0 = NULL, *hbm1 = NULL;
    kiln_kfd_queue *xgmi_q = NULL;
    int rc = 1;

    if (kiln_gpu_open(nodes[0], &gpu0) != 0 || kiln_gpu_open(nodes[1], &gpu1) != 0) {
        fprintf(stderr, "SKIP: could not open both GPUs (%s, %s)\n", nodes[0], nodes[1]);
        rc = 77;
        goto out;
    }
    if (kiln_gpu_vendor(gpu0) != KILN_GPU_VENDOR_AMD ||
        kiln_gpu_vendor(gpu1) != KILN_GPU_VENDOR_AMD) {
        fprintf(stderr, "SKIP: XGMI KFD P2P test requires AMD GPUs\n");
        rc = 77;
        goto out;
    }
    if (kiln_kfd_open(NULL, kiln_gpu_fd(gpu0), &kfd0) != 0 ||
        kiln_kfd_open(NULL, kiln_gpu_fd(gpu1), &kfd1) != 0) {
        fprintf(stderr, "FAIL: multi-GPU kiln_kfd_open failed\n");
        goto out;
    }

    uint32_t link_bw = 0;
    int has_xgmi = kiln_kfd_has_xgmi_peer(kfd0, kfd1, &link_bw);
    if (has_xgmi <= 0) {
        fprintf(stderr, "SKIP: no direct XGMI link between GPU0 (%u) and GPU1 (%u)\n",
                kiln_kfd_gpu_id(kfd0), kiln_kfd_gpu_id(kfd1));
        rc = 77;
        goto out;
    }

    if (kiln_kfd_hive_id(kfd0) == 0 ||
        kiln_kfd_hive_id(kfd0) != kiln_kfd_hive_id(kfd1)) {
        fprintf(stderr, "FAIL: XGMI hive_id mismatch (0x%" PRIx64 " vs 0x%" PRIx64 ")\n",
                kiln_kfd_hive_id(kfd0), kiln_kfd_hive_id(kfd1));
        goto out;
    }

    const uint32_t copy_bytes = 64u << 20; /* 64 MiB HBM-to-HBM over XGMI */
    int r = kiln_kfd_buffer_alloc_vram(kfd0, copy_bytes, &hbm0);
    if (r) { fprintf(stderr, "FAIL: hbm0 alloc: %d\n", r); goto out; }
    r = kiln_kfd_buffer_alloc_vram(kfd1, copy_bytes, &hbm1);
    if (r) { fprintf(stderr, "FAIL: hbm1 alloc: %d\n", r); goto out; }

    /* Peer-map GPU1 HBM into GPU0's page tables (and vice versa). */
    r = kiln_kfd_buffer_map_peer(hbm1, kfd0);
    if (r) { fprintf(stderr, "FAIL: peer map hbm1->gpu0: %d\n", r); goto out; }
    r = kiln_kfd_buffer_map_peer(hbm0, kfd1);
    if (r) { fprintf(stderr, "FAIL: peer map hbm0->gpu1: %d\n", r); goto out; }

    /* Populate GPU0 HBM with deterministic pattern, zero GPU1 HBM. */
    uint32_t *src = kiln_kfd_buffer_map(hbm0);
    uint32_t *dst = kiln_kfd_buffer_map(hbm1);
    if (!src || !dst) { fprintf(stderr, "FAIL: HBM buffers not CPU-visible\n"); goto out; }
    const uint32_t nwords = copy_bytes / 4u;
    for (uint32_t i = 0; i < 4096u; ++i) {
        src[i] = 0x51a3e219u ^ (i * 2654435761u);
        dst[i] = 0u;
    }
    src[nwords - 1u] = 0xcafebabeu;
    dst[nwords - 1u] = 0u;

    int used_xgmi_queue = 1;
    r = kiln_kfd_queue_create_type(kfd0, KFD_IOC_QUEUE_TYPE_SDMA_XGMI, 1024, &xgmi_q);
    if (r) {
        used_xgmi_queue = 0;
        fprintf(stderr, "WARN: SDMA_XGMI queue unavailable (%d), falling back to SDMA\n", r);
        r = kiln_kfd_queue_create_type(kfd0, KFD_IOC_QUEUE_TYPE_SDMA, 1024, &xgmi_q);
        if (r) { fprintf(stderr, "FAIL: SDMA queue create: %d\n", r); goto out; }
    }

    uint64_t src_va = kiln_kfd_buffer_address(hbm0);
    uint64_t dst_va = kiln_kfd_buffer_address(hbm1);
    r = kiln_kfd_sdma_copy(xgmi_q, src_va, dst_va, copy_bytes);
    if (r) { fprintf(stderr, "FAIL: XGMI SDMA P2P copy: %d\n", r); goto out; }

    for (uint32_t i = 0; i < 4096u; ++i) {
        uint32_t want = 0x51a3e219u ^ (i * 2654435761u);
        if (dst[i] != want) {
            fprintf(stderr, "FAIL: XGMI P2P mismatch at word %u: got 0x%08x want 0x%08x\n",
                    i, dst[i], want);
            goto out;
        }
    }
    if (dst[nwords - 1u] != 0xcafebabeu) {
        fprintf(stderr, "FAIL: XGMI P2P tail mismatch: got 0x%08x\n", dst[nwords - 1u]);
        goto out;
    }

    /* Measure sustained 64 MiB XGMI HBM->HBM P2P bandwidth. */
    const int iters = 16;
    uint64_t t0 = now_ns();
    for (int it = 0; it < iters; ++it) {
        r = kiln_kfd_sdma_copy(xgmi_q, src_va, dst_va, copy_bytes);
        if (r) { fprintf(stderr, "FAIL: XGMI timed copy %d: %d\n", it, r); goto out; }
    }
    uint64_t dt = now_ns() - t0;
    double gb_s = ((double)copy_bytes * (double)iters) / (double)dt;

    printf("PASS: 2x GPU XGMI P2P verified (GPU0 id=%u -> GPU1 id=%u, queue=%s, hive=0x%" PRIx64
           ", topo=%u MB/s, measured 64 MiB HBM->HBM = %.2f GB/s)\n",
           kiln_kfd_gpu_id(kfd0), kiln_kfd_gpu_id(kfd1),
           used_xgmi_queue ? "SDMA_XGMI" : "SDMA-fallback",
           kiln_kfd_hive_id(kfd0), link_bw, gb_s);
    rc = 0;

out:
    if (xgmi_q) kiln_kfd_queue_destroy(xgmi_q);
    if (hbm1) kiln_kfd_buffer_free(hbm1);
    if (hbm0) kiln_kfd_buffer_free(hbm0);
    if (kfd1) kiln_kfd_close(kfd1);
    if (kfd0) kiln_kfd_close(kfd0);
    if (gpu1) kiln_gpu_close(gpu1);
    if (gpu0) kiln_gpu_close(gpu0);
    return rc;
}
