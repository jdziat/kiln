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


/* Every AMDKFD_IOC_* command the dispatch decodes, joined against the UAPI
 * header: the driver file repeats the numbers because Kbuild does not see this
 * header, and this is where the two are pinned together. */
static void test_ioctl_command_table(void)
{
	/* The eight the driver decodes, in table order, and the UAPI's own
	 * encoding of each.  A command added to one side and not the other
	 * fails here. */
	static const struct {
		u32 number;
		unsigned long encoded;
		const char *name;
	} expected[AMDOSS_GPU_KFD_IOCTL_COUNT] = {
		{ 0x01u, AMDKFD_IOC_GET_VERSION, "AMDKFD_IOC_GET_VERSION" },
		{ 0x02u, AMDKFD_IOC_CREATE_QUEUE, "AMDKFD_IOC_CREATE_QUEUE" },
		{ 0x03u, AMDKFD_IOC_DESTROY_QUEUE, "AMDKFD_IOC_DESTROY_QUEUE" },
		{ 0x06u, AMDKFD_IOC_GET_PROCESS_APERTURES,
		  "AMDKFD_IOC_GET_PROCESS_APERTURES" },
		{ 0x15u, AMDKFD_IOC_ACQUIRE_VM, "AMDKFD_IOC_ACQUIRE_VM" },
		{ 0x16u, AMDKFD_IOC_ALLOC_MEMORY_OF_GPU,
		  "AMDKFD_IOC_ALLOC_MEMORY_OF_GPU" },
		{ 0x17u, AMDKFD_IOC_FREE_MEMORY_OF_GPU,
		  "AMDKFD_IOC_FREE_MEMORY_OF_GPU" },
		{ 0x18u, AMDKFD_IOC_MAP_MEMORY_TO_GPU,
		  "AMDKFD_IOC_MAP_MEMORY_TO_GPU" },
	};
	u32 i;

	amdoss_check(AMDOSS_GPU_KFD_IOCTL_COUNT == 8,
		     "ioctl table: the driver decodes 8 AMDKFD_IOC_* commands");

	for (i = 0; i < AMDOSS_GPU_KFD_IOCTL_COUNT; i++) {
		const struct amdoss_gpu_kfd_ioctl *e =
			amdoss_gpu_kfd_ioctl_entry(i);

		amdoss_check(e != NULL && e->number == expected[i].number,
			     "ioctl table: entry number matches the table order");
		amdoss_check(e != NULL && e->uapi_name &&
			     strcmp(e->uapi_name, expected[i].name) == 0,
			     "ioctl table: entry names the UAPI command");
		/* The UAPI macro's _IOC nr is the number the table carries. */
		amdoss_check((u32)(expected[i].encoded & 0xffu) ==
			     expected[i].number,
			     "ioctl table: _IOC nr agrees with the table number");
		amdoss_check(amdoss_gpu_kfd_ioctl_implements(
			     (u32)expected[i].encoded) == 0,
			     "ioctl_implements: accepts the UAPI-encoded command");
	}

	/* Past the table there is no entry, and no command is decoded. */
	amdoss_check(amdoss_gpu_kfd_ioctl_entry(AMDOSS_GPU_KFD_IOCTL_COUNT) == NULL,
		     "ioctl table: index past the end -> NULL");

	/* A command this driver does not decode answers -ENOTTY, and so does a
	 * number that is not in the table at all. */
	amdoss_check(amdoss_gpu_kfd_ioctl_implements(
		     (u32)AMDKFD_IOC_SET_SCRATCH_BACKING_VA) == -ENOTTY,
		     "ioctl_implements: an undecoded command -> -ENOTTY");
	amdoss_check(amdoss_gpu_kfd_ioctl_implements(0x0000007fu) == -ENOTTY,
		     "ioctl_implements: an unknown number -> -ENOTTY");
}

/* AMDKFD_IOC_GET_PROCESS_APERTURES: reports the node windows from GMC state,
 * and refuses a device that never probed rather than inventing a window. */
static void test_get_process_apertures(void)
{
	struct amdoss_gpu_device adev;

	memset(&adev, 0, sizeof(adev));
	amdoss_check(amdoss_gpu_kfd_get_process_apertures(&adev) == -ENODEV,
		     "get_process_apertures: unprobed device -> -ENODEV");
	amdoss_check(amdoss_gpu_kfd_get_process_apertures(NULL) == -EINVAL,
		     "get_process_apertures: NULL adev -> -EINVAL");

	adev.kfd.initialized = true;
	adev.gmc.initialized = true;
	adev.gmc.vram_start = 0x10000000ull;
	adev.gmc.vram_end = 0x1fffffffull;
	adev.gmc.gart_start = 0x20000000ull;
	adev.gmc.gart_end = 0x2fffffffull;
	amdoss_check(amdoss_gpu_kfd_get_process_apertures(&adev) == 0,
		     "get_process_apertures: probed device -> 0");
	amdoss_check(adev.kfd.num_apertures == 2,
		     "get_process_apertures: reports the VRAM and GART windows");
	amdoss_check(adev.kfd.apertures[0].base == adev.gmc.vram_start &&
		     adev.kfd.apertures[0].limit == adev.gmc.vram_end,
		     "get_process_apertures: node 0 is the VRAM range");
	amdoss_check(adev.kfd.apertures[1].base == adev.gmc.gart_start &&
		     adev.kfd.apertures[1].limit == adev.gmc.gart_end,
		     "get_process_apertures: node 1 is the GART range");

	/* No GART window -> just the one node, still 0. */
	adev.gmc.gart_start = 0;
	adev.gmc.gart_end = 0;
	amdoss_check(amdoss_gpu_kfd_get_process_apertures(&adev) == 0 &&
		     adev.kfd.num_apertures == 1,
		     "get_process_apertures: no GART window -> one node");
}

/* AMDKFD_IOC_ACQUIRE_VM: node 0 is the one this device answers. */
static void test_acquire_vm(void)
{
	struct amdoss_gpu_kfd kfd;

	memset(&kfd, 0, sizeof(kfd));
	amdoss_check(amdoss_gpu_kfd_acquire_vm(&kfd, 0) == 0,
		     "acquire_vm: gpu_id 0 -> 0");
	amdoss_check(kfd.vm_acquired && kfd.vm_gpu_id == 0,
		     "acquire_vm: records the acquired node");
	amdoss_check(amdoss_gpu_kfd_acquire_vm(&kfd, 0) == 0,
		     "acquire_vm: repeat acquire is idempotent");
	amdoss_check(amdoss_gpu_kfd_acquire_vm(&kfd, 3) == -EINVAL,
		     "acquire_vm: a node this device is not -> -EINVAL");
	amdoss_check(amdoss_gpu_kfd_acquire_vm(NULL, 0) == -EINVAL,
		     "acquire_vm: NULL kfd -> -EINVAL");
}

/* AMDKFD_IOC_ALLOC/FREE/MAP_MEMORY_OF_GPU: a bump allocator keyed by handle,
 * and every refusal a defined errno rather than a fabricated result. */
static void test_gpu_memory(void)
{
	struct amdoss_gpu_kfd kfd;
	struct amdoss_gpu_gmc gmc;
	u64 va = 0;
	u32 handle = 0;

	memset(&kfd, 0, sizeof(kfd));
	memset(&gmc, 0, sizeof(gmc));

	/* Unprobed region: nothing to hand out. */
	amdoss_check(amdoss_gpu_kfd_alloc_memory_of_gpu(&kfd, &gmc, 4096, &va,
							&handle) == -ENODEV,
		     "alloc_memory_of_gpu: unprobed region -> -ENODEV");

	gmc.initialized = true;
	gmc.gart_start = 0x20000000ull;
	gmc.gart_end = 0x2000ffffull;	/* 64 KiB */

	amdoss_check(amdoss_gpu_kfd_alloc_memory_of_gpu(&kfd, &gmc, 0, &va,
							&handle) == -EINVAL,
		     "alloc_memory_of_gpu: size 0 -> -EINVAL");
	amdoss_check(amdoss_gpu_kfd_alloc_memory_of_gpu(&kfd, &gmc, 4095, &va,
							&handle) == -EINVAL,
		     "alloc_memory_of_gpu: unaligned size -> -EINVAL");
	amdoss_check(amdoss_gpu_kfd_alloc_memory_of_gpu(&kfd, &gmc, 0x20000, &va,
							&handle) == -ENOMEM,
		     "alloc_memory_of_gpu: larger than the region -> -ENOMEM");

	amdoss_check(amdoss_gpu_kfd_alloc_memory_of_gpu(&kfd, &gmc, 4096, &va,
							&handle) == 0,
		     "alloc_memory_of_gpu: first allocation -> 0");
	amdoss_check(va == gmc.gart_start && handle != 0,
		     "alloc_memory_of_gpu: hands out the region base and a handle");
	amdoss_check(kfd.mem_bytes == 4096 && kfd.num_allocs == 1,
		     "alloc_memory_of_gpu: records the allocation");

	/* The next allocation lands after the first, with a distinct handle. */
	{
		u64 va2 = 0;
		u32 handle2 = 0;

		amdoss_check(amdoss_gpu_kfd_alloc_memory_of_gpu(&kfd, &gmc, 4096,
								&va2, &handle2) == 0,
			     "alloc_memory_of_gpu: second allocation -> 0");
		amdoss_check(va2 == va + 4096 && handle2 != handle,
			     "alloc_memory_of_gpu: bump allocates and renumbers");
	}

	/* MAP and FREE address the allocation by handle. */
	amdoss_check(amdoss_gpu_kfd_map_memory_to_gpu(&kfd, handle) == 0,
		     "map_memory_to_gpu: a live handle -> 0");
	amdoss_check(kfd.mem_map_count == 1,
		     "map_memory_to_gpu: counts the mapped allocation");
	amdoss_check(amdoss_gpu_kfd_map_memory_to_gpu(&kfd, 0) == -EINVAL,
		     "map_memory_to_gpu: handle 0 -> -EINVAL");
	amdoss_check(amdoss_gpu_kfd_map_memory_to_gpu(&kfd, 0xdeadbeefu) == -ENOENT,
		     "map_memory_to_gpu: a handle never handed out -> -ENOENT");

	amdoss_check(amdoss_gpu_kfd_free_memory_of_gpu(&kfd, handle) == 0,
		     "free_memory_of_gpu: a live handle -> 0");
	amdoss_check(kfd.mem_bytes == 4096,
		     "free_memory_of_gpu: returns the bytes allocated");
	amdoss_check(amdoss_gpu_kfd_free_memory_of_gpu(&kfd, handle) == -ENOENT,
		     "free_memory_of_gpu: a second free of the same handle -> -ENOENT");
	amdoss_check(amdoss_gpu_kfd_free_memory_of_gpu(&kfd, 0) == -EINVAL,
		     "free_memory_of_gpu: handle 0 -> -EINVAL");

	/* SET_SCRATCH_BACKING_VA is decoded but not driven: it says so. */
	amdoss_check(amdoss_gpu_kfd_set_scratch_backing_va(&kfd, 0x1000, 0) ==
		     -EOPNOTSUPP,
		     "set_scratch_backing_va: decoded but unimplemented -> -EOPNOTSUPP");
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
	test_ioctl_command_table();
	test_get_process_apertures();
	test_acquire_vm();
	test_gpu_memory();

	return amdoss_summary();
}
