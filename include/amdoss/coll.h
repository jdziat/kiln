/* SPDX-License-Identifier: MIT */
/* libamdoss_coll: Direct GPU-to-GPU XGMI P2P collective primitives.
 *
 * Replaces host-bounced TCP collectives for multi-GPU Data Parallel, ZeRO 1-3,
 * Tensor Parallel, and Expert Parallel (EP) training on AMD Instinct (CDNA3)
 * and multi-GPU KFD systems. Uses peer-mapped HBM staging buffers, full-duplex
 * KFD SDMA_XGMI queues, and deterministic rank-order CDNA3 reduction kernels.
 *
 * Pure ISO C11 with zero external runtime dependencies. All functions return
 * zero on success or a negative errno value. */
#ifndef AMDOSS_COLL_H
#define AMDOSS_COLL_H

#include <amdoss/gpu.h>
#include <amdoss/kfd.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AMDOSS_COLL_MAX_RANKS 8u

typedef struct amdoss_coll_group amdoss_coll_group;
typedef struct amdoss_coll_buffer amdoss_coll_buffer;

enum amdoss_coll_op {
    AMDOSS_COLL_SUM  = 0,
    AMDOSS_COLL_MEAN = 1
};

struct amdoss_coll_info {
    uint32_t world_size;
    uint32_t xgmi_full_mesh;     /* 1 if all distinct rank pairs have direct XGMI links */
    uint32_t min_link_bw_mb_s;   /* minimum advertised XGMI link bandwidth, or 0 */
    uint32_t using_xgmi_queues;  /* 1 if KFD_IOC_QUEUE_TYPE_SDMA_XGMI is active */
    uint32_t using_gpu_reduce;   /* 1 if CDNA3 peer-load GPU reduction kernels are active */
    uint64_t staging_bytes;      /* per-rank peer-mapped HBM staging buffer capacity */
    uint64_t hive_id;            /* shared XGMI hive ID (0 if non-XGMI) */
};

/* Verify (assemble + static hazard-check) all embedded collective kernels
 * offline without opening a GPU. Returns 0 on success or negative errno. */
int amdoss_coll_verify_kernels(uint32_t *out_kernel_count, uint32_t *out_hazard_count);

/* Create a collective communication group spanning world_size open GPUs
 * (1..AMDOSS_COLL_MAX_RANKS). staging_bytes == 0 selects a 16 MiB default
 * per rank. Peer-maps each rank's HBM staging buffer across all peers when
 * XGMI/P2P is supported, falling back cleanly to single-GPU / host-assisted
 * staging otherwise. */
int amdoss_coll_group_create(amdoss_gpu *const *gpus, uint32_t world_size,
                             uint64_t staging_bytes, amdoss_coll_group **out);
void amdoss_coll_group_destroy(amdoss_coll_group *group);
int amdoss_coll_group_info(const amdoss_coll_group *group, struct amdoss_coll_info *out);

/* Allocate an HBM buffer owned by rank and peer-mapped into every rank in
 * group for zero-copy XGMI collectives. */
int amdoss_coll_buffer_alloc(amdoss_coll_group *group, uint32_t rank,
                             uint64_t bytes, amdoss_coll_buffer **out);
void amdoss_coll_buffer_free(amdoss_coll_buffer *buf);
uint64_t amdoss_coll_buffer_address(const amdoss_coll_buffer *buf);
void *amdoss_coll_buffer_map(amdoss_coll_buffer *buf);
uint64_t amdoss_coll_buffer_size(const amdoss_coll_buffer *buf);

/* Deterministic rank-order in-place AllReduce (0 + 1 + ... + (N-1)) over
 * F32 buffers on each rank. Every rank receives bit-identical outputs.
 * When op == AMDOSS_COLL_MEAN, divides the sum by (float)world_size. */
int amdoss_coll_allreduce_f32(amdoss_coll_group *group,
                              amdoss_gpu_buffer *const *bufs,
                              uint64_t count,
                              enum amdoss_coll_op op);

/* Deterministic rank-order in-place AllReduce over BF16 buffers (accumulated
 * in FP32, rounded to nearest-even BF16 on writeback). */
int amdoss_coll_allreduce_bf16(amdoss_coll_group *group,
                               amdoss_gpu_buffer *const *bufs,
                               uint64_t count,
                               enum amdoss_coll_op op);

/* Zero-copy in-place AllReduce directly over peer-mapped amdoss_coll_buffer
 * objects (one per rank, each owned by its respective rank and peer-mapped).
 * Overwrites each rank's buffer with the deterministic rank-order reduction. */
int amdoss_coll_allreduce_f32_p2p(amdoss_coll_group *group,
                                  amdoss_coll_buffer *const *bufs,
                                  uint64_t count,
                                  enum amdoss_coll_op op);

/* Deterministic rank-order ReduceScatter over F32 buffers: each rank r
 * receives the reduced shard [r * recv_count .. (r + 1) * recv_count). */
int amdoss_coll_reduce_scatter_f32(amdoss_coll_group *group,
                                   amdoss_gpu_buffer *const *send_bufs,
                                   amdoss_gpu_buffer *const *recv_bufs,
                                   uint64_t recv_count,
                                   enum amdoss_coll_op op);

/* AllGather raw bytes (multiple of 4): rank r's send_bufs[r] (send_bytes) is
 * placed at offset r * send_bytes in every rank's recv_bufs[dst]. */
int amdoss_coll_allgather(amdoss_coll_group *group,
                          amdoss_gpu_buffer *const *send_bufs,
                          amdoss_gpu_buffer *const *recv_bufs,
                          uint64_t send_bytes);

/* Variable-length All-to-All-v for Expert Parallel (EP) token dispatch and
 * combine. Row-major world_size x world_size byte tables:
 *   send_counts_bytes[src * W + dst] : bytes rank src sends to rank dst (multiple of 4)
 *   send_displs_bytes[src * W + dst] : byte offset in send_bufs[src] (multiple of 4)
 *   recv_counts_bytes[dst * W + src] : bytes rank dst receives from rank src (must match send)
 *   recv_displs_bytes[dst * W + src] : byte offset in recv_bufs[dst] (multiple of 4)
 * Uses parallel full-duplex XGMI SDMA with zero host-RAM bounce. */
int amdoss_coll_ep_alltoall_v(amdoss_coll_group *group,
                              amdoss_gpu_buffer *const *send_bufs,
                              amdoss_gpu_buffer *const *recv_bufs,
                              const uint64_t *send_counts_bytes,
                              const uint64_t *send_displs_bytes,
                              const uint64_t *recv_counts_bytes,
                              const uint64_t *recv_displs_bytes);

/* ---- Cross-process (one rank per process or thread) XGMI P2P IPC -------- */

#define AMDOSS_COLL_IPC_ID_BYTES 32u

typedef struct amdoss_coll_ipc amdoss_coll_ipc;

struct amdoss_coll_ipc_info {
    uint32_t world_size;
    uint32_t rank;
    uint32_t use_p2p;            /* 1 if peer HBM buffers are imported over KFD DMABUF */
    uint32_t use_gpu_reduce;     /* 1 if CDNA3 peer-load GPU reduction kernels are active */
    uint32_t using_xgmi_queues;  /* 1 if KFD_IOC_QUEUE_TYPE_SDMA_XGMI is active */
    uint64_t staging_bytes;      /* per-rank staging capacity in bytes */
};

/* Generate a 32-byte unique session ID (rank 0 calls and broadcasts to peers). */
int amdoss_coll_ipc_make_id(uint8_t out_id[AMDOSS_COLL_IPC_ID_BYTES]);

/* Join a single-node multi-process/multi-thread collective group.
 * gpu may be NULL for CPU/shared-memory-only testing. Exchanges KFD VRAM
 * dma-buf handles and a lock-free shared-memory barrier over an abstract
 * AF_UNIX socket derived from id, then peer-maps all ranks' staging buffers
 * over XGMI (falling back cleanly to shared-memory staging when P2P is
 * unavailable). */
int amdoss_coll_ipc_init(amdoss_gpu *gpu, uint32_t world_size, uint32_t rank,
                         const uint8_t id[AMDOSS_COLL_IPC_ID_BYTES],
                         uint64_t staging_bytes, uint32_t timeout_ms,
                         amdoss_coll_ipc **out);
int amdoss_coll_ipc_info(const amdoss_coll_ipc *ipc,
                         struct amdoss_coll_ipc_info *out);
/* Thread-safe abort: marks the shared group aborted so any rank blocked in a
 * barrier or collective returns -ECANCELED immediately. */
void amdoss_coll_ipc_abort(amdoss_coll_ipc *ipc);
void amdoss_coll_ipc_destroy(amdoss_coll_ipc *ipc);

int amdoss_coll_ipc_barrier(amdoss_coll_ipc *ipc, uint32_t timeout_ms);

/* Cross-process deterministic rank-order collectives. Each call accepts both
 * gpu_va (for direct XGMI GPU execution when use_p2p != 0) and host_ptr (for
 * CPU/shared-memory fallback when use_p2p == 0). */
int amdoss_coll_ipc_allreduce_f32(amdoss_coll_ipc *ipc,
                                  uint64_t gpu_va, void *host_ptr,
                                  uint64_t count, enum amdoss_coll_op op,
                                  uint32_t timeout_ms);

int amdoss_coll_ipc_allreduce_bf16(amdoss_coll_ipc *ipc,
                                   uint64_t gpu_va, void *host_ptr,
                                   uint64_t count, enum amdoss_coll_op op,
                                   uint32_t timeout_ms);

/* bounds has world_size + 1 monotonic element offsets with bounds[0] == 0 and
 * bounds[world_size] == total_count. Supports equal, uneven, and empty slices. */
int amdoss_coll_ipc_reduce_scatter_f32(amdoss_coll_ipc *ipc,
                                       uint64_t in_va, const void *in_host,
                                       uint64_t out_va, void *out_host,
                                       uint64_t total_count,
                                       const uint64_t *bounds,
                                       enum amdoss_coll_op op,
                                       uint32_t timeout_ms);

int amdoss_coll_ipc_reduce_f32(amdoss_coll_ipc *ipc,
                               uint64_t in_va, const void *in_host,
                               uint64_t out_va, void *out_host,
                               uint64_t count, uint32_t root,
                               enum amdoss_coll_op op, uint32_t timeout_ms);

/* byte_bounds has world_size + 1 byte offsets with byte_bounds[0] == 0 and
 * byte_bounds[world_size] == total_bytes. Supports arbitrary byte lengths. */
int amdoss_coll_ipc_allgather(amdoss_coll_ipc *ipc,
                              uint64_t buf_va, void *buf_host,
                              uint64_t total_bytes,
                              const uint64_t *byte_bounds,
                              uint32_t timeout_ms);

int amdoss_coll_ipc_broadcast(amdoss_coll_ipc *ipc,
                              uint64_t buf_va, void *buf_host,
                              uint64_t bytes, uint32_t root,
                              uint32_t timeout_ms);

/* Variable-length all-to-all for Expert Parallelism: send_bytes[dst] and
 * recv_bytes[src] are world_size-element arrays; payloads are densely packed
 * by destination (send) and by source (recv). */
int amdoss_coll_ipc_alltoall_v(amdoss_coll_ipc *ipc,
                               uint64_t send_va, const void *send_host,
                               const uint64_t *send_bytes,
                               uint64_t recv_va, void *recv_host,
                               const uint64_t *recv_bytes,
                               uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif
#endif
