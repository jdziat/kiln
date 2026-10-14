// SPDX-License-Identifier: MIT
/* amdoss_gpu_kfd.c - the /dev/kfd side of the amdoss GPU module.
 *
 * Queue-slot bookkeeping, ioctl argument validation and the compute-scratch
 * layout (PLAN-driver.md Phase 3b).  This source is compiled twice: by Kbuild
 * into amdoss_gpu.ko and by CMakeLists.txt into the host library
 * amdoss_gpu_logic against driver/amdoss_gpu/shim, so everything here stays
 * inside the shim surface and needs no GPU to be exercised.
 *
 * The scratch numbers mirror the userspace library's AQL scratch descriptor
 * (src/kfd.c, kfd_prepare_scratch): a wave of 32 lanes, one scratch slot per
 * CU, rounded to the 256-byte WAVESIZE granule.  That makes the smallest
 * per-CU scratch slot exactly 256 bytes, which is AMDOSS_GPU_KFD_SCRATCH_PER_CU
 * below.
 */
#include "amdoss_gpu.h"

#include <linux/errno.h>

/* KFD_IOC_QUEUE_TYPE_* from include/amdoss/uapi/kfd_ioctl.h - the KFD UAPI this
 * project owns.  The values are repeated here because this file is also built
 * by Kbuild, where the userspace UAPI header is not on the module include path;
 * tests/drv-gpu-kfd.c includes that header and checks the two agree. */
#define AMDOSS_KFD_QUEUE_TYPE_COMPUTE		0x0u
#define AMDOSS_KFD_QUEUE_TYPE_SDMA		0x1u
#define AMDOSS_KFD_QUEUE_TYPE_COMPUTE_AQL	0x2u
#define AMDOSS_KFD_QUEUE_TYPE_SDMA_XGMI		0x3u

/* Scratch alignment the UAPI declares for a wave; 256 bytes when it names
 * none, which is the granule the library rounds its wave slots to. */
#define AMDOSS_GPU_KFD_WAVE_ALIGN		256ULL
/* One wave slot worth of scratch on one CU: 32 lanes at the 8-byte-granular
 * per-thread minimum the library rounds up to, i.e. ALIGN(8 * 32, 256). */
#define AMDOSS_GPU_KFD_SCRATCH_PER_CU		256ULL

static bool amdoss_gpu_kfd_type_valid(u32 type)
{
	switch (type) {
	case AMDOSS_KFD_QUEUE_TYPE_COMPUTE:
	case AMDOSS_KFD_QUEUE_TYPE_SDMA:
	case AMDOSS_KFD_QUEUE_TYPE_COMPUTE_AQL:
	case AMDOSS_KFD_QUEUE_TYPE_SDMA_XGMI:
		return true;
	default:
		return false;
	}
}

int amdoss_gpu_kfd_find_slot(struct amdoss_gpu_kfd *kfd, u32 *out_slot)
{
	u32 i;

	if (!kfd || !out_slot)
		return -EINVAL;

	for (i = 0; i < AMDOSS_GPU_KFD_MAX_QUEUES; i++) {
		if (!kfd->queue[i].active) {
			*out_slot = i;
			return 0;
		}
	}

	return -ENOSPC;
}

int amdoss_gpu_kfd_queue_create(struct amdoss_gpu_kfd *kfd,
				const struct amdoss_gpu_kfd_queue *req,
				u32 *out_slot)
{
	struct amdoss_gpu_kfd_queue *slot;
	u32 index;
	int rc;

	if (!kfd || !req || !out_slot)
		return -EINVAL;

	/* Validate the whole request before a slot is taken, so a rejected ioctl
	 * can never leave the table changed. */
	if (!amdoss_gpu_kfd_type_valid(req->type))
		return -EINVAL;
	if (!req->ring_size || (req->ring_size & 0x3u))
		return -EINVAL;
	if (!req->ring_base)
		return -EINVAL;

	rc = amdoss_gpu_kfd_find_slot(kfd, &index);
	if (rc)
		return rc;

	slot = &kfd->queue[index];
	*slot = *req;			/* ring_base, ring_size, ... verbatim */
	slot->slot = index;
	slot->active = true;
	kfd->num_queues++;
	*out_slot = index;

	return 0;
}

int amdoss_gpu_kfd_queue_destroy(struct amdoss_gpu_kfd *kfd, u32 slot)
{
	if (!kfd || slot >= AMDOSS_GPU_KFD_MAX_QUEUES)
		return -EINVAL;

	if (!kfd->queue[slot].active)
		return -ENOENT;

	kfd->queue[slot] = (struct amdoss_gpu_kfd_queue){ 0 };
	kfd->num_queues--;

	return 0;
}

int amdoss_gpu_kfd_scratch_layout(u64 base, u32 num_cu, u64 *out_base,
				  u64 *out_size)
{
	if (!out_base || !out_size || !num_cu)
		return -EINVAL;

	/* The scratch backing starts at the next wave-granule boundary; the
	 * region is one 256-byte wave slot per CU, which is what the library
	 * programs into the queue's scratch descriptor (src/kfd.c). */
	*out_base = (base + AMDOSS_GPU_KFD_WAVE_ALIGN - 1) &
		    ~(AMDOSS_GPU_KFD_WAVE_ALIGN - 1);
	*out_size = AMDOSS_GPU_KFD_SCRATCH_PER_CU * (u64)num_cu;

	return 0;
}

int amdoss_gpu_kfd_init(struct amdoss_gpu_device *adev)
{
	if (!adev)
		return -EINVAL;

	adev->kfd = (struct amdoss_gpu_kfd){ 0 };
	adev->kfd.initialized = true;

	return 0;
}

void amdoss_gpu_kfd_fini(struct amdoss_gpu_device *adev)
{
	if (!adev)
		return;

	adev->kfd = (struct amdoss_gpu_kfd){ 0 };
}
