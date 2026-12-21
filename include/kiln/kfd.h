/* SPDX-License-Identifier: MIT */
#ifndef KILN_KFD_H
#define KILN_KFD_H

/* A minimal, low-latency userspace compute driver over the AMD KFD (amdkfd)
 * ABI. The DRM render-node path in kiln_gpu.c submits prebuilt PM4 through
 * the kernel's command submission ioctl, which cannot program per-VMID
 * private/scratch apertures and incurs per-submission ioctl overhead. KFD
 * assigns the process a VMID, programs SH_MEM_BASES, and provides userspace
 * AQL and SDMA queues ringed directly through BAR2 doorbells with zero
 * syscalls per dispatch.
 *
 * The KFD process VM is the same address space as a DRM render node's VM, so
 * buffers allocated with kiln_gpu_buffer_alloc or loaded as a code object
 * are directly addressable by an AQL dispatch once the queue is bound to that
 * render fd (see kiln_kfd_open). All functions return zero on success or a
 * negative errno value. */
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct kiln_kfd kiln_kfd;
typedef struct kiln_kfd_buffer kiln_kfd_buffer;
typedef struct kiln_kfd_queue kiln_kfd_queue;
typedef struct kiln_kfd_signal kiln_kfd_signal;

/* Open /dev/kfd and bind the calling process to the GPU whose DRM VM is owned
 * by drm_fd (an amdgpu render-node fd, e.g. kiln_gpu_fd). This must be a
 * render node so the AQL queue and any kiln_gpu buffers share one address
 * space. kfd_node may be NULL, which selects /dev/kfd. drm_fd is borrowed: it
 * is not duplicated or closed by kiln_kfd, and the caller must keep it open
 * (and keep its kiln_gpu open) until kiln_kfd_close returns. */
int kiln_kfd_open(const char *kfd_node, int drm_fd, kiln_kfd **out_kfd);
void kiln_kfd_close(kiln_kfd *kfd);

/* The GPU id KFD assigned this process's device, from GET_PROCESS_APERTURES. */
uint32_t kiln_kfd_gpu_id(const kiln_kfd *kfd);
/* GFX ISA target version from KFD topology (e.g. 110501 for gfx1151, 90402 for
 * gfx942), or 0 when unavailable. */
uint32_t kiln_kfd_gfx_version(const kiln_kfd *kfd);
/* Number of XCCs (shader dies) on this GPU partition (1 on APUs/dGPUs, 8 on
 * MI300X/MI325X SPX). */
uint32_t kiln_kfd_num_xcc(const kiln_kfd *kfd);
/* XGMI hive identifier shared by peer GPUs in the same fabric, or 0 if none. */
uint64_t kiln_kfd_hive_id(const kiln_kfd *kfd);
/* LDS size per compute unit in KiB (typically 64). */
uint32_t kiln_kfd_lds_size_kb(const kiln_kfd *kfd);
/* Number of XGMI SDMA engines advertised in KFD topology (0 on non-XGMI GPUs). */
uint32_t kiln_kfd_sdma_xgmi_engines(const kiln_kfd *kfd);
/* Query whether a direct XGMI IO link exists between kfd and peer. Returns 1
 * if a direct XGMI link exists (setting *out_bandwidth_mb_s if non-NULL),
 * 0 if no direct XGMI link exists, or a negative errno on invalid arguments. */
int kiln_kfd_has_xgmi_peer(const kiln_kfd *kfd, const kiln_kfd *peer,
                             uint32_t *out_bandwidth_mb_s);

/* The four GPU apertures KFD reserved in the process's flat address space:
 * LDS and scratch are 4 GiB windows selected by SH_MEM_BASES, GPUVM is the
 * pointer aperture. These are the authoritative values; the kiln_gpu VM must
 * map buffers inside gpuvm_base..gpuvm_limit. */
struct kiln_kfd_aperture {
    uint64_t lds_base, lds_limit;
    uint64_t scratch_base, scratch_limit;
    uint64_t gpuvm_base, gpuvm_limit;
};
int kiln_kfd_aperture(const kiln_kfd *kfd, struct kiln_kfd_aperture *out);

/* GPU-visible memory allocated through KFD, mapped for CPU access. Used for a
 * queue's control structures and for kernarg or scratch backing. size is
 * rounded up to 4 KiB; 0 or a size that would overflow returns -EINVAL. */
int kiln_kfd_buffer_alloc(kiln_kfd *kfd, uint64_t size, kiln_kfd_buffer **out);
/* Allocate GPU-local HBM/VRAM memory through KFD (CPU-visible on large-BAR
 * GPUs such as MI300X/MI325X). Requests EXT_COHERENT VRAM first and retries
 * with standard COHERENT VRAM (never GTT) if the kernel rejects EXT_COHERENT. */
int kiln_kfd_buffer_alloc_vram(kiln_kfd *kfd, uint64_t size, kiln_kfd_buffer **out);
/* Map a KFD buffer allocated on one GPU into a peer GPU's page tables for
 * direct XGMI / PCIe peer-to-peer access at the same GPU virtual address. */
int kiln_kfd_buffer_map_peer(kiln_kfd_buffer *buffer, kiln_kfd *peer);
/* Export a KFD buffer as a dma-buf file descriptor for cross-process XGMI/P2P
 * sharing (e.g. via SCM_RIGHTS). Caller owns *out_fd and must close it. */
int kiln_kfd_buffer_export_dmabuf(kiln_kfd_buffer *buffer, int *out_fd);
/* Import a dma-buf file descriptor into kfd's GPUVM and map it onto kfd's GPU
 * for direct cross-process XGMI/P2P access. Caller retains ownership of fd. */
int kiln_kfd_buffer_import_dmabuf(kiln_kfd *kfd, int dmabuf_fd,
                                    kiln_kfd_buffer **out);
void *kiln_kfd_buffer_map(kiln_kfd_buffer *buffer);
uint64_t kiln_kfd_buffer_address(const kiln_kfd_buffer *buffer);
uint64_t kiln_kfd_buffer_size(const kiln_kfd_buffer *buffer);
void kiln_kfd_buffer_free(kiln_kfd_buffer *buffer);

/* User-mode HSA/AQL completion signal backed by coherent GPU-visible memory.
 * The command processor atomically decrements the signal value by 1 when an
 * AQL packet carrying it retires. */
int kiln_kfd_signal_create(kiln_kfd *kfd, int64_t initial_value,
                             kiln_kfd_signal **out);
void kiln_kfd_signal_destroy(kiln_kfd_signal *signal);
void kiln_kfd_signal_store(kiln_kfd_signal *signal, int64_t value);
int64_t kiln_kfd_signal_load(const kiln_kfd_signal *signal);
/* Wait until the signal's value equals expected_value (typically 0).
 * timeout_ms == 0 checks once without waiting; UINT32_MAX waits indefinitely. */
int kiln_kfd_signal_wait(const kiln_kfd_signal *signal,
                           int64_t expected_value, uint32_t timeout_ms);

/* A userspace AQL compute queue. ring_entries is the number of 64-byte AQL
 * packets (rounded up to a power of two, minimum 16, maximum 1 << 20; larger
 * values return -EINVAL). */
int kiln_kfd_queue_create(kiln_kfd *kfd, uint32_t ring_entries,
                            kiln_kfd_queue **out_queue);
void kiln_kfd_queue_destroy(kiln_kfd_queue *queue);

/* Create a queue of an explicit KFD_IOC_QUEUE_TYPE_*. COMPUTE, COMPUTE_AQL,
 * SDMA, and SDMA_XGMI (on XGMI-capable GPUs) are supported; SDMA_BY_ENG_ID
 * returns -ENOTSUP. */
int kiln_kfd_queue_create_type(kiln_kfd *kfd, uint32_t queue_type,
                                 uint32_t ring_entries, kiln_kfd_queue **out);

/* One SDMA linear copy on an SDMA queue, then a fence. Arbitrary lengths are
 * chunked across 4 MiB hardware packets before a single completion fence.
 * The call is synchronous and returns once the engine has written the fence.
 * src/dst are GPU addresses (4-byte aligned), bytes is a multiple of 4.
 * Returns -EINVAL on a non-SDMA queue or bad arguments, -ETIMEDOUT when the
 * fence does not land within 10 seconds. */
int kiln_kfd_sdma_copy(kiln_kfd_queue *queue, uint64_t src, uint64_t dst,
                         uint32_t bytes);
/* Asynchronous SDMA linear copy: submits chunked COPY_LINEAR packets plus a
 * completion fence and rings the doorbell without blocking, allowing multiple
 * GPUs' SDMA/XGMI engines to transfer in parallel. Call
 * kiln_kfd_sdma_wait_idle() to wait for completion. */
int kiln_kfd_sdma_copy_async(kiln_kfd_queue *queue, uint64_t src, uint64_t dst,
                               uint32_t bytes);
/* Wait until all previously submitted async SDMA packets on queue have retired.
 * timeout_ms == UINT32_MAX waits indefinitely. */
int kiln_kfd_sdma_wait_idle(kiln_kfd_queue *queue, uint32_t timeout_ms);

/* One AQL kernel dispatch. kernel_object is the GPU address of an AMDHSA
 * kernel descriptor (the .kd symbol); kernarg_address is the GPU address of the
 * packed kernarg segment. grid counts work-items, not workgroups.
 * private_segment_size is per work-item, group_segment_size is the LDS bytes
 * per workgroup. */
struct kiln_kfd_dispatch {
    uint64_t kernel_object;
    uint64_t kernarg_address;
    uint32_t grid[3];
    uint32_t block[3];
    uint32_t private_segment_size;
    uint32_t group_segment_size;
};

/* Synchronous AQL dispatch: writes the packet, rings the doorbell, and waits
 * for the packet's completion signal to reach zero. Returns -ETIMEDOUT if the
 * signal does not fire within kiln_kfd_default_timeout_ms(); the queue is then
 * unusable (later dispatches return -EIO) and must be destroyed. */
int kiln_kfd_dispatch(kiln_kfd_queue *queue, const struct kiln_kfd_dispatch *d);

/* Asynchronous AQL dispatch with zero syscalls on the hot path: writes the
 * 64-byte AQL packet into the queue ring and rings the doorbell immediately.
 * If completion_signal is non-NULL, the caller must arm it (e.g. store 1)
 * before submission and wait on it afterwards. If barrier is non-zero, the
 * packet sets the AQL barrier bit so the command processor waits for all prior
 * packets in this queue to finish before launching this kernel. */
int kiln_kfd_dispatch_async(kiln_kfd_queue *queue,
                              const struct kiln_kfd_dispatch *d,
                              kiln_kfd_signal *completion_signal,
                              int barrier);

/* Flush any batched async AQL packets on this queue by ringing the doorbell. */
int kiln_kfd_queue_flush(kiln_kfd_queue *queue);

/* One entry in a pre-validated AQL dispatch batch (for graph replay). */
struct kiln_kfd_batch_item {
    struct kiln_kfd_dispatch dispatch;
    int barrier;
};

/* Submit a batch of pre-built AQL dispatches directly into the ring with
 * immediate first-packet doorbell kick and batched trailing doorbells. */
int kiln_kfd_dispatch_batch(kiln_kfd_queue *queue,
                              const struct kiln_kfd_batch_item *items,
                              uint32_t count);

/* Submit a pre-compiled PM4 indirect buffer via an AMD AQL VENDOR_SPECIFIC
 * PM4_IB packet on this AQL compute queue (zero syscalls, single ring slot).
 * ib_va must be 4-byte aligned GPU-accessible memory; ib_dwords must be
 * 1..0xFFFFF. Call kiln_kfd_queue_wait_idle() to wait for completion. */
int kiln_kfd_submit_pm4_ib(kiln_kfd_queue *queue,
                             uint64_t ib_va,
                             uint32_t ib_dwords);

/* Submit an AQL barrier-and packet with an internal completion signal and wait
 * until all previously enqueued packets on this AQL queue have retired. */
int kiln_kfd_queue_wait_idle(kiln_kfd_queue *queue, uint32_t timeout_ms);

/* Default timeout in milliseconds for internal KFD waits (ring-wrap/queue-full
 * drains and synchronous dispatch). Defaults to 120000 ms (120 s) and can be
 * overridden via KILN_WAIT_TIMEOUT_MS (valid range: 1000..3600000). */
uint32_t kiln_kfd_default_timeout_ms(void);

#ifdef __cplusplus
}
#endif
#endif
