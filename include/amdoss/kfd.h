/* SPDX-License-Identifier: MIT */
#ifndef AMDOSS_KFD_H
#define AMDOSS_KFD_H

/* A minimal userspace compute driver over the AMD KFD (amdkfd) ABI. The DRM
 * render-node path in amdoss_gpu.c submits prebuilt PM4 through the kernel's
 * command submission ioctl, which cannot program per-VMID private/scratch
 * apertures. KFD owns those: it assigns the process a VMID, programs
 * SH_MEM_BASES, and provides a userspace AQL queue the kernel rings through the
 * MEC. AQL is what makes private (scratch) memory reachable from a dispatch.
 *
 * The KFD process VM is the same address space as a DRM render node's VM, so
 * buffers allocated with amdoss_gpu_buffer_alloc or loaded as a code object are
 * directly addressable by an AQL dispatch once the queue is bound to that
 * render fd (see amdoss_kfd_open). All functions return zero on success or a
 * negative errno value. */
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct amdoss_kfd amdoss_kfd;
typedef struct amdoss_kfd_buffer amdoss_kfd_buffer;
typedef struct amdoss_kfd_queue amdoss_kfd_queue;

/* Open /dev/kfd and bind the calling process to the GPU whose DRM VM is owned
 * by drm_fd (an amdgpu render-node fd, e.g. amdoss_gpu_fd). This must be a
 * render node so the AQL queue and any amdoss_gpu buffers share one address
 * space. kfd_node may be NULL, which selects /dev/kfd. drm_fd is borrowed: it is not
 * duplicated or closed by amdoss_kfd, and the caller must keep it open (and
 * keep its amdoss_gpu open) until amdoss_kfd_close returns. */
int amdoss_kfd_open(const char *kfd_node, int drm_fd, amdoss_kfd **out_kfd);
void amdoss_kfd_close(amdoss_kfd *kfd);

/* The GPU id KFD assigned this process's device, from GET_PROCESS_APERTURES. */
uint32_t amdoss_kfd_gpu_id(const amdoss_kfd *kfd);
/* The four GPU apertures KFD reserved in the process's flat address space:
 * LDS and scratch are 4 GiB windows selected by SH_MEM_BASES, GPUVM is the
 * pointer aperture. These are the authoritative values; the amdoss_gpu VM must
 * map buffers inside gpuvm_base..gpuvm_limit. */
struct amdoss_kfd_aperture {
    uint64_t lds_base, lds_limit;
    uint64_t scratch_base, scratch_limit;
    uint64_t gpuvm_base, gpuvm_limit;
};
int amdoss_kfd_aperture(const amdoss_kfd *kfd, struct amdoss_kfd_aperture *out);

/* GPU-visible memory allocated through KFD, mapped for CPU access. Used for a
 * queue's control structures and for kernarg or scratch backing. size is
 * rounded up to 4 KiB; 0 or a size that would overflow returns -EINVAL. */
int amdoss_kfd_buffer_alloc(amdoss_kfd *kfd, uint64_t size, amdoss_kfd_buffer **out);
void *amdoss_kfd_buffer_map(amdoss_kfd_buffer *buffer);
uint64_t amdoss_kfd_buffer_address(const amdoss_kfd_buffer *buffer);
uint64_t amdoss_kfd_buffer_size(const amdoss_kfd_buffer *buffer);
void amdoss_kfd_buffer_free(amdoss_kfd_buffer *buffer);

/* A userspace AQL compute queue. ring_entries is the number of 64-byte AQL
 * packets (rounded up to a power of two, minimum 16, maximum 1 << 20; larger
 * values return -EINVAL). */
int amdoss_kfd_queue_create(amdoss_kfd *kfd, uint32_t ring_entries,
                            amdoss_kfd_queue **out_queue);
void amdoss_kfd_queue_destroy(amdoss_kfd_queue *queue);

/* Create a queue of an explicit KFD_IOC_QUEUE_TYPE_*. COMPUTE, COMPUTE_AQL and
 * SDMA are reachable; SDMA_XGMI and SDMA_BY_ENG_ID return -ENOTSUP because this
 * tree never sets up an XGMI peer or an engine id. */
int amdoss_kfd_queue_create_type(amdoss_kfd *kfd, uint32_t queue_type,
                                 uint32_t ring_entries, amdoss_kfd_queue **out);

/* One SDMA linear copy on an SDMA queue, then a fence. The call is synchronous
 * and returns once the engine has written the fence, so the destination can be
 * read on return. src/dst are GPU addresses (4-byte aligned), bytes is a
 * multiple of 4. Returns -EINVAL on a non-SDMA queue or bad arguments,
 * -ETIMEDOUT when the fence does not land within 10 seconds. */
int amdoss_kfd_sdma_copy(amdoss_kfd_queue *queue, uint64_t src, uint64_t dst,
                         uint32_t bytes);

/* One AQL kernel dispatch. kernel_object is the GPU address of an AMDHSA
 * kernel descriptor (the .kd symbol); kernarg_address is the GPU address of the
 * packed kernarg segment. grid counts work-items, not workgroups. The call is
 * synchronous: it writes the packet, rings the doorbell, and waits for the
 * packet's completion signal to reach zero, which the CP does after the
 * kernel's stores are released, so output buffers can be read on return.
 * It returns -ETIMEDOUT if the signal does not fire within 10 seconds; the
 * queue is then unusable (later dispatches return -EIO) and must be destroyed.
 * private_segment_size is per
 * work-item, group_segment_size is the LDS bytes per workgroup. */
struct amdoss_kfd_dispatch {
    uint64_t kernel_object;
    uint64_t kernarg_address;
    uint32_t grid[3];
    uint32_t block[3];
    uint32_t private_segment_size;
    uint32_t group_segment_size;
};
int amdoss_kfd_dispatch(amdoss_kfd_queue *queue, const struct amdoss_kfd_dispatch *d);

#ifdef __cplusplus
}
#endif
#endif
