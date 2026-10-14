/* SPDX-License-Identifier: MIT */
/* tests/drv-gpu-kfd.c - host unit test for the /dev/kfd side of the amdoss GPU
 * module (driver/amdoss_gpu/amdoss_gpu_kfd.c), PLAN-driver.md Phase 3b.
 *
 * Queue-slot bookkeeping, ioctl argument validation and the compute-scratch
 * layout are hardware-independent, so they are exercised here against the
 * driver/amdoss_gpu/shim surface with no GPU and no kernel module. */
#include "amdoss_shim.h"
#include "amdoss_gpu.h"
#include <string.h>

/* The project's KFD UAPI is the ABI this module owns.  The shim's
 * linux/types.h shadows the system one and does not define the kernel scalar
 * spellings the imported UAPI uses, so supply them first. */
#include <stdint.h>
#include <stddef.h>
#if !defined(__u32) && !defined(_AMDOSS_UAPI_SCALARS)
#define _AMDOSS_UAPI_SCALARS
typedef uint8_t __u8;   typedef uint16_t __u16;
typedef uint32_t __u32; typedef uint64_t __u64;
typedef int8_t __s8;    typedef int16_t __s16;
typedef int32_t __s32;  typedef int64_t __s64;
typedef size_t __kernel_size_t;
#endif
#include "../../include/amdoss/uapi/kfd_ioctl.h"

static struct amdoss_gpu_kfd_queue kfd_request(u32 type, u64 ring_base, u32 ring_size)
{
	struct amdoss_gpu_kfd_queue req;

	memset(&req, 0, sizeof(req));
	req.type = type;
	req.ring_base = ring_base;
	req.ring_size = ring_size;

	return req;
}

static void test_find_slot(void)
{
	struct amdoss_gpu_kfd kfd;
	u32 slot = 0xffffffffu;
	int rc;

	memset(&kfd, 0, sizeof(kfd));

	/* A fresh table hands out slot 0. */
	rc = amdoss_gpu_kfd_find_slot(&kfd, &slot);
	amdoss_check(rc == 0 && slot == 0, "find_slot: fresh table returns slot 0");

	/* An occupied low slot is skipped. */
	kfd.queue[0].active = true;
	slot = 0xffffffffu;
	rc = amdoss_gpu_kfd_find_slot(&kfd, &slot);
	amdoss_check(rc == 0 && slot == 1 && kfd.queue[0].active,
		     "find_slot: skips an active slot and keeps the active one");

	/* Every slot live means no room. */
	memset(&kfd, 0, sizeof(kfd));
	for (u32 i = 0; i < AMDOSS_GPU_KFD_MAX_QUEUES; i++)
		kfd.queue[i].active = true;
	rc = amdoss_gpu_kfd_find_slot(&kfd, &slot);
	amdoss_check(rc == -ENOSPC, "find_slot: -ENOSPC when all slots are live");

	/* NULL arguments are refused. */
	rc = amdoss_gpu_kfd_find_slot(NULL, &slot);
	amdoss_check(rc == -EINVAL, "find_slot: NULL kfd -> -EINVAL");
	rc = amdoss_gpu_kfd_find_slot(&kfd, NULL);
	amdoss_check(rc == -EINVAL, "find_slot: NULL out_slot -> -EINVAL");
}

static void test_queue_create_invalid(void)
{
	struct amdoss_gpu_kfd kfd;
	struct amdoss_gpu_kfd_queue req;
	u32 slot = 0xffffffffu;
	int rc;

	memset(&kfd, 0, sizeof(kfd));
	req = kfd_request(KFD_IOC_QUEUE_TYPE_COMPUTE_AQL, 0x10000000ull, 4096);

	rc = amdoss_gpu_kfd_queue_create(NULL, &req, &slot);
	amdoss_check(rc == -EINVAL, "queue_create: NULL kfd -> -EINVAL");
	rc = amdoss_gpu_kfd_queue_create(&kfd, NULL, &slot);
	amdoss_check(rc == -EINVAL, "queue_create: NULL req -> -EINVAL");
	rc = amdoss_gpu_kfd_queue_create(&kfd, &req, NULL);
	amdoss_check(rc == -EINVAL, "queue_create: NULL out_slot -> -EINVAL");

	/* A rejected request must not consume a slot. */
	amdoss_check(kfd.num_queues == 0 && !kfd.queue[0].active,
		     "queue_create: rejected requests leave the table untouched");

	req = kfd_request(99u, 0x10000000ull, 4096);
	rc = amdoss_gpu_kfd_queue_create(&kfd, &req, &slot);
	amdoss_check(rc == -EINVAL, "queue_create: unknown queue type 99 -> -EINVAL");

	req = kfd_request(KFD_IOC_QUEUE_TYPE_COMPUTE_AQL, 0x10000000ull, 0);
	rc = amdoss_gpu_kfd_queue_create(&kfd, &req, &slot);
	amdoss_check(rc == -EINVAL, "queue_create: ring_size 0 -> -EINVAL");

	req = kfd_request(KFD_IOC_QUEUE_TYPE_COMPUTE_AQL, 0x10000000ull, 6);
	rc = amdoss_gpu_kfd_queue_create(&kfd, &req, &slot);
	amdoss_check(rc == -EINVAL, "queue_create: ring_size 6 (not a multiple of 4) -> -EINVAL");

	req = kfd_request(KFD_IOC_QUEUE_TYPE_COMPUTE_AQL, 0, 4096);
	rc = amdoss_gpu_kfd_queue_create(&kfd, &req, &slot);
	amdoss_check(rc == -EINVAL, "queue_create: ring_base 0 -> -EINVAL");

	amdoss_check(kfd.num_queues == 0, "queue_create: no invalid request counted a queue");
}

static void test_queue_create_valid(void)
{
	struct amdoss_gpu_kfd kfd;
	struct amdoss_gpu_kfd_queue req;
	u32 slot = 0xffffffffu;
	int rc;

	memset(&kfd, 0, sizeof(kfd));

	/* A compute-AQL queue with a well-formed ring is accepted at slot 0. */
	req = kfd_request(KFD_IOC_QUEUE_TYPE_COMPUTE_AQL, 0x10000000ull, 4096);
	rc = amdoss_gpu_kfd_queue_create(&kfd, &req, &slot);
	amdoss_check(rc == 0 && slot == 0,
		     "queue_create: valid compute-AQL request accepted at slot 0");
	amdoss_check(kfd.num_queues == 1, "queue_create: num_queues incremented to 1");
	amdoss_check(kfd.queue[0].active, "queue_create: taken slot is marked active");

	/* The request is copied in verbatim. */
	amdoss_check(kfd.queue[0].ring_base == 0x10000000ull &&
		     kfd.queue[0].ring_size == 4096,
		     "queue_create: ring_base and ring_size copied in verbatim");
	amdoss_check(kfd.queue[0].type == KFD_IOC_QUEUE_TYPE_COMPUTE_AQL,
		     "queue_create: queue type copied in verbatim");

	/* A 4-byte ring is the smallest legal one. */
	req = kfd_request(KFD_IOC_QUEUE_TYPE_SDMA, 0x20000000ull, 4);
	rc = amdoss_gpu_kfd_queue_create(&kfd, &req, &slot);
	amdoss_check(rc == 0 && slot == 1 && kfd.num_queues == 2,
		     "queue_create: 4-byte SDMA ring accepted at the next slot");
}

static void test_queue_create_exhaustion(void)
{
	struct amdoss_gpu_kfd kfd;
	struct amdoss_gpu_kfd_queue req;
	u32 slot = 0xffffffffu;
	int rc = 0;

	memset(&kfd, 0, sizeof(kfd));

	for (u32 i = 0; i < AMDOSS_GPU_KFD_MAX_QUEUES; i++) {
		req = kfd_request(KFD_IOC_QUEUE_TYPE_COMPUTE_AQL,
				  0x10000000ull + (u64)i * 0x1000ull, 4096);
		rc = amdoss_gpu_kfd_queue_create(&kfd, &req, &slot);
		if (rc || slot != i)
			break;
	}

	amdoss_check(rc == 0 && kfd.num_queues == AMDOSS_GPU_KFD_MAX_QUEUES &&
		     slot == AMDOSS_GPU_KFD_MAX_QUEUES - 1,
		     "queue_create: MAX successful creates fill the table");

	req = kfd_request(KFD_IOC_QUEUE_TYPE_COMPUTE_AQL, 0x90000000ull, 4096);
	rc = amdoss_gpu_kfd_queue_create(&kfd, &req, &slot);
	amdoss_check(rc == -ENOSPC, "queue_create: -ENOSPC once every slot is taken");
	amdoss_check(kfd.num_queues == AMDOSS_GPU_KFD_MAX_QUEUES,
		     "queue_create: a refused create does not change num_queues");
}

static void test_queue_destroy(void)
{
	struct amdoss_gpu_kfd kfd;
	struct amdoss_gpu_kfd_queue req;
	u32 slot = 0xffffffffu;
	int rc;

	memset(&kfd, 0, sizeof(kfd));

	rc = amdoss_gpu_kfd_queue_destroy(&kfd, AMDOSS_GPU_KFD_MAX_QUEUES);
	amdoss_check(rc == -EINVAL, "queue_destroy: slot == MAX_QUEUES -> -EINVAL");
	rc = amdoss_gpu_kfd_queue_destroy(NULL, 0);
	amdoss_check(rc == -EINVAL, "queue_destroy: NULL kfd -> -EINVAL");

	rc = amdoss_gpu_kfd_queue_destroy(&kfd, 0);
	amdoss_check(rc == -ENOENT, "queue_destroy: inactive slot -> -ENOENT");

	req = kfd_request(KFD_IOC_QUEUE_TYPE_COMPUTE_AQL, 0x10000000ull, 4096);
	rc = amdoss_gpu_kfd_queue_create(&kfd, &req, &slot);
	amdoss_check(rc == 0 && kfd.num_queues == 1, "queue_destroy: setup queue live");

	rc = amdoss_gpu_kfd_queue_destroy(&kfd, slot);
	amdoss_check(rc == 0 && !kfd.queue[slot].active && kfd.num_queues == 0,
		     "queue_destroy: live slot cleared and num_queues decremented");

	rc = amdoss_gpu_kfd_queue_destroy(&kfd, slot);
	amdoss_check(rc == -ENOENT, "queue_destroy: destroying it again -> -ENOENT");
}

static void test_scratch_layout(void)
{
	u64 base = 0;
	u64 size = 0;
	int rc;

	/* An unaligned base is rounded up to the wave granule. */
	rc = amdoss_gpu_kfd_scratch_layout(0x1001ull, 4, &base, &size);
	amdoss_check(rc == 0 && base >= 0x1001ull && (base & 0xffull) == 0,
		     "scratch_layout: aligned base >= requested input");
	amdoss_check(rc == 0 && size > 0, "scratch_layout: nonzero per-CU scratch size");

	/* An already aligned base is left where it is. */
	rc = amdoss_gpu_kfd_scratch_layout(0x2000ull, 2, &base, &size);
	amdoss_check(rc == 0 && base == 0x2000ull,
		     "scratch_layout: already aligned base is unchanged");

	/* The region covers each CU. */
	rc = amdoss_gpu_kfd_scratch_layout(0x2000ull, 4, &base, &size);
	amdoss_check(rc == 0 && size >= 4 * 256ull,
		     "scratch_layout: size covers every CU");

	rc = amdoss_gpu_kfd_scratch_layout(0x2000ull, 0, &base, &size);
	amdoss_check(rc == -EINVAL, "scratch_layout: num_cu 0 -> -EINVAL");
	rc = amdoss_gpu_kfd_scratch_layout(0x2000ull, 4, NULL, &size);
	amdoss_check(rc == -EINVAL, "scratch_layout: NULL out_base -> -EINVAL");
	rc = amdoss_gpu_kfd_scratch_layout(0x2000ull, 4, &base, NULL);
	amdoss_check(rc == -EINVAL, "scratch_layout: NULL out_size -> -EINVAL");
}

static void test_init_fini(void)
{
	struct amdoss_gpu_device adev;
	int rc;

	memset(&adev, 0, sizeof(adev));

	rc = amdoss_gpu_kfd_init(&adev);
	amdoss_check(rc == 0 && adev.kfd.initialized,
		     "kfd_init: marks the device KFD state initialized");
	amdoss_check(adev.kfd.num_queues == 0, "kfd_init: starts with no live queues");

	adev.kfd.num_queues = 3;
	adev.kfd.queue[0].active = true;
	amdoss_gpu_kfd_fini(&adev);
	amdoss_check(!adev.kfd.initialized && adev.kfd.num_queues == 0 &&
		     !adev.kfd.queue[0].active,
		     "kfd_fini: clears the KFD state");

	rc = amdoss_gpu_kfd_init(NULL);
	amdoss_check(rc == -EINVAL, "kfd_init: NULL adev -> -EINVAL");
}

int main(void)
{
	/* The driver file repeats the queue-type numbering for the Kbuild build;
	 * here the UAPI header is authoritative, so pin the two together. */
	amdoss_check(KFD_IOC_QUEUE_TYPE_COMPUTE == 0x0 &&
		     KFD_IOC_QUEUE_TYPE_SDMA == 0x1 &&
		     KFD_IOC_QUEUE_TYPE_COMPUTE_AQL == 0x2 &&
		     KFD_IOC_QUEUE_TYPE_SDMA_XGMI == 0x3,
		     "uapi: KFD_IOC_QUEUE_TYPE_* numbering is 0x0..0x3");

	test_find_slot();
	test_queue_create_invalid();
	test_queue_create_valid();
	test_queue_create_exhaustion();
	test_queue_destroy();
	test_scratch_layout();
	test_init_fini();

	return amdoss_summary();
}
