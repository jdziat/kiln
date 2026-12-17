/* SPDX-License-Identifier: MIT */
#ifndef AMDOSS_HETERO_H
#define AMDOSS_HETERO_H

/* Unified heterogeneous CPU + AMD GPU + AMD XDNA NPU runtime.
 *
 * Bridges amdoss_gpu (DRM + zero-syscall KFD AQL) and amdoss_npu (AMDXDNA)
 * behind a single zero-copy DMA-BUF buffer abstraction and concurrent async
 * execution API — eliminating the ROCm vs. XRT stack split on Ryzen AI /
 * Strix Halo APUs. All integer-returning functions return 0 or negative errno. */

#include <amdoss/gpu.h>
#include <amdoss/npu.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct amdoss_hetero amdoss_hetero;
typedef struct amdoss_hetero_buffer amdoss_hetero_buffer;
typedef struct amdoss_hetero_npu_program amdoss_hetero_npu_program;

enum amdoss_hetero_open_flags {
    AMDOSS_HETERO_OPEN_DEFAULT = 0,
    AMDOSS_HETERO_REQUIRE_GPU = 1u << 0,
    AMDOSS_HETERO_REQUIRE_NPU = 1u << 1,
    AMDOSS_HETERO_REQUIRE_BOTH = AMDOSS_HETERO_REQUIRE_GPU | AMDOSS_HETERO_REQUIRE_NPU,
};

enum amdoss_hetero_buffer_flags {
    AMDOSS_HETERO_BUF_SHARED = 0,     /* Zero-copy DMA-BUF shared by CPU, GPU, and NPU */
    AMDOSS_HETERO_BUF_GPU_ONLY = 1u,  /* GPU GTT/VRAM only (when NPU absent or unneeded) */
    AMDOSS_HETERO_BUF_NPU_ONLY = 2u,  /* NPU SHMEM only (when GPU absent or unneeded) */
};

/* Open GPU and/or NPU devices. Either node path may be NULL for auto-discovery.
 * Returns -ENODEV if neither device is available or a required device is absent. */
int amdoss_hetero_open(amdoss_hetero **out, const char *gpu_node,
                       const char *npu_node, uint32_t flags);
void amdoss_hetero_close(amdoss_hetero *ctx);

/* Borrowed handles to the underlying devices (NULL if that device is absent). */
amdoss_gpu *amdoss_hetero_gpu(amdoss_hetero *ctx);
amdoss_npu *amdoss_hetero_npu(amdoss_hetero *ctx);

/* Allocate a unified buffer accessible by CPU, GPU, and/or NPU without copies.
 * AMDOSS_HETERO_BUF_SHARED allocates in GPU GTT, exports a DMA-BUF, and imports
 * it into the NPU PASID address space when both devices are open. */
int amdoss_hetero_buffer_alloc(amdoss_hetero *ctx, size_t size, uint32_t flags,
                               amdoss_hetero_buffer **out);
void amdoss_hetero_buffer_free(amdoss_hetero_buffer *buf);

void *amdoss_hetero_buffer_host(amdoss_hetero_buffer *buf);
size_t amdoss_hetero_buffer_size(const amdoss_hetero_buffer *buf);
amdoss_gpu_buffer *amdoss_hetero_buffer_gpu(amdoss_hetero_buffer *buf);
amdoss_npu_buffer *amdoss_hetero_buffer_npu(amdoss_hetero_buffer *buf);
uint64_t amdoss_hetero_buffer_gpu_address(const amdoss_hetero_buffer *buf);
uint64_t amdoss_hetero_buffer_npu_address(const amdoss_hetero_buffer *buf);

/* Load a compiled NPU program (PDI + XAie transaction instruction template),
 * create an NPU hardware context of `columns` columns (1..8), and configure CU 0.
 * insts_bytes must be a multiple of 4. */
int amdoss_hetero_npu_program_load(amdoss_hetero *ctx,
                                   const void *pdi, size_t pdi_bytes,
                                   const void *insts, size_t insts_bytes,
                                   uint32_t columns,
                                   amdoss_hetero_npu_program **out);
void amdoss_hetero_npu_program_free(amdoss_hetero_npu_program *prog);

/* Resolve DDR patches for `buffers[0..buffer_count-1]` and submit the NPU
 * program asynchronously. Returns the submission sequence number in *out_seq.
 * Can be overlapped immediately with amdoss_gpu_launch_kernel_async(). */
int amdoss_hetero_npu_submit(amdoss_hetero *ctx,
                             amdoss_hetero_npu_program *prog,
                             amdoss_hetero_buffer *const *buffers,
                             size_t buffer_count,
                             uint64_t *out_seq);

/* Wait for an asynchronous NPU program submission and check its ERT state.
 * Returns 0 only when the command reaches ERT_CMD_STATE_COMPLETE (4). */
int amdoss_hetero_npu_wait(amdoss_hetero *ctx,
                           amdoss_hetero_npu_program *prog,
                           uint64_t seq, uint32_t timeout_ms);

/* Convenience synchronous wrapper: submit + wait. */
int amdoss_hetero_npu_run(amdoss_hetero *ctx,
                          amdoss_hetero_npu_program *prog,
                          amdoss_hetero_buffer *const *buffers,
                          size_t buffer_count, uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif
#endif
