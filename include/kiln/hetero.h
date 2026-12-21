/* SPDX-License-Identifier: MIT */
#ifndef KILN_HETERO_H
#define KILN_HETERO_H

/* Unified heterogeneous CPU + AMD GPU + AMD XDNA NPU runtime.
 *
 * Bridges kiln_gpu (DRM + zero-syscall KFD AQL) and kiln_npu (AMDXDNA)
 * behind a single zero-copy DMA-BUF buffer abstraction and concurrent async
 * execution API — eliminating the ROCm vs. XRT stack split on Ryzen AI /
 * Strix Halo APUs. All integer-returning functions return 0 or negative errno. */

#include <kiln/gpu.h>
#include <kiln/npu.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct kiln_hetero kiln_hetero;
typedef struct kiln_hetero_buffer kiln_hetero_buffer;
typedef struct kiln_hetero_npu_program kiln_hetero_npu_program;

enum kiln_hetero_open_flags {
    KILN_HETERO_OPEN_DEFAULT = 0,
    KILN_HETERO_REQUIRE_GPU = 1u << 0,
    KILN_HETERO_REQUIRE_NPU = 1u << 1,
    KILN_HETERO_REQUIRE_BOTH = KILN_HETERO_REQUIRE_GPU | KILN_HETERO_REQUIRE_NPU,
};

enum kiln_hetero_buffer_flags {
    KILN_HETERO_BUF_SHARED = 0,     /* Zero-copy DMA-BUF shared by CPU, GPU, and NPU */
    KILN_HETERO_BUF_GPU_ONLY = 1u,  /* GPU GTT/VRAM only (when NPU absent or unneeded) */
    KILN_HETERO_BUF_NPU_ONLY = 2u,  /* NPU SHMEM only (when GPU absent or unneeded) */
};

/* Open GPU and/or NPU devices. Either node path may be NULL for auto-discovery.
 * Returns -ENODEV if neither device is available or a required device is absent. */
int kiln_hetero_open(kiln_hetero **out, const char *gpu_node,
                       const char *npu_node, uint32_t flags);
void kiln_hetero_close(kiln_hetero *ctx);

/* Borrowed handles to the underlying devices (NULL if that device is absent). */
kiln_gpu *kiln_hetero_gpu(kiln_hetero *ctx);
kiln_npu *kiln_hetero_npu(kiln_hetero *ctx);

/* Allocate a unified buffer accessible by CPU, GPU, and/or NPU without copies.
 * KILN_HETERO_BUF_SHARED allocates in GPU GTT, exports a DMA-BUF, and imports
 * it into the NPU PASID address space when both devices are open. */
int kiln_hetero_buffer_alloc(kiln_hetero *ctx, size_t size, uint32_t flags,
                               kiln_hetero_buffer **out);
void kiln_hetero_buffer_free(kiln_hetero_buffer *buf);

void *kiln_hetero_buffer_host(kiln_hetero_buffer *buf);
size_t kiln_hetero_buffer_size(const kiln_hetero_buffer *buf);
kiln_gpu_buffer *kiln_hetero_buffer_gpu(kiln_hetero_buffer *buf);
kiln_npu_buffer *kiln_hetero_buffer_npu(kiln_hetero_buffer *buf);
uint64_t kiln_hetero_buffer_gpu_address(const kiln_hetero_buffer *buf);
uint64_t kiln_hetero_buffer_npu_address(const kiln_hetero_buffer *buf);

/* Load a compiled NPU program (PDI + XAie transaction instruction template),
 * create an NPU hardware context of `columns` columns (1..8), and configure CU 0.
 * insts_bytes must be a multiple of 4. */
int kiln_hetero_npu_program_load(kiln_hetero *ctx,
                                   const void *pdi, size_t pdi_bytes,
                                   const void *insts, size_t insts_bytes,
                                   uint32_t columns,
                                   kiln_hetero_npu_program **out);
void kiln_hetero_npu_program_free(kiln_hetero_npu_program *prog);

/* Resolve DDR patches for `buffers[0..buffer_count-1]` and submit the NPU
 * program asynchronously. Returns the submission sequence number in *out_seq.
 * Can be overlapped immediately with kiln_gpu_launch_kernel_async(). */
int kiln_hetero_npu_submit(kiln_hetero *ctx,
                             kiln_hetero_npu_program *prog,
                             kiln_hetero_buffer *const *buffers,
                             size_t buffer_count,
                             uint64_t *out_seq);

/* Wait for an asynchronous NPU program submission and check its ERT state.
 * Returns 0 only when the command reaches ERT_CMD_STATE_COMPLETE (4). */
int kiln_hetero_npu_wait(kiln_hetero *ctx,
                           kiln_hetero_npu_program *prog,
                           uint64_t seq, uint32_t timeout_ms);

/* Convenience synchronous wrapper: submit + wait. */
int kiln_hetero_npu_run(kiln_hetero *ctx,
                          kiln_hetero_npu_program *prog,
                          kiln_hetero_buffer *const *buffers,
                          size_t buffer_count, uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif
#endif
