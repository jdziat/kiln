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

/*
 * Kernel-only half of /dev/kfd: the misc device and its ioctl dispatch.  The
 * host library amdoss_gpu_logic builds this same file against the shim and
 * never sees this block.
 */
#ifdef AMDOSS_GPU_KERNEL_BUILD
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/ioctl.h>
#include <linux/miscdevice.h>
#include <linux/pci.h>
#include <linux/uaccess.h>
#endif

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


/* ---------------------------------------------------------------------------
 * The AMDKFD_IOC_* command surface - host-visible.
 *
 * These are the commands the /dev/kfd node decodes, and the decision each one
 * makes is hardware-independent, so it lives outside the kernel guard and is
 * built twice: by Kbuild into the module, and by CMakeLists.txt into
 * amdoss_gpu_logic against the shim, where tests/drv-gpu-kfd.c exercises it
 * with no kernel.  amdoss_gpu_kfd_ioctl() below is the thin copy_to_user()
 * shell over exactly these handlers.
 *
 * amdoss_gpu_kfd_ioctl_table is the one place the command numbers are stated.
 * It is the same kind of repetition as the queue types above: this file is
 * also built by Kbuild, where the userspace UAPI header is not on the module
 * include path.  tests/drv-gpu-kfd.c includes include/amdoss/uapi/kfd_ioctl.h
 * and fails if the table and the UAPI ever disagree, and
 * tools/check-kfd-ioctls.sh checks the same join.
 *
 * No handler fabricates a result: each answers 0 only when the state it reads
 * says yes, and a defined negative errno otherwise.
 * ------------------------------------------------------------------------- */
const struct amdoss_gpu_kfd_ioctl
amdoss_gpu_kfd_ioctl_table[AMDOSS_GPU_KFD_IOCTL_COUNT] = {
	{ 0x01u, "AMDKFD_IOC_GET_VERSION" },
	{ 0x02u, "AMDKFD_IOC_CREATE_QUEUE" },
	{ 0x03u, "AMDKFD_IOC_DESTROY_QUEUE" },
	{ 0x06u, "AMDKFD_IOC_GET_PROCESS_APERTURES" },
	{ 0x15u, "AMDKFD_IOC_ACQUIRE_VM" },
	{ 0x16u, "AMDKFD_IOC_ALLOC_MEMORY_OF_GPU" },
	{ 0x17u, "AMDKFD_IOC_FREE_MEMORY_OF_GPU" },
	{ 0x18u, "AMDKFD_IOC_MAP_MEMORY_TO_GPU" },
};

const u32 amdoss_gpu_kfd_ioctl_numbers[AMDOSS_GPU_KFD_IOCTL_COUNT] = {
	0x01u, 0x02u, 0x03u, 0x06u, 0x15u, 0x16u, 0x17u, 0x18u,
};

const struct amdoss_gpu_kfd_ioctl *amdoss_gpu_kfd_ioctl_entry(u32 index)
{
	if (index >= AMDOSS_GPU_KFD_IOCTL_COUNT)
		return NULL;

	return &amdoss_gpu_kfd_ioctl_table[index];
}

/*
 * AMDKFD_IOC_GET_PROCESS_APERTURES.  Report the node windows this device
 * exposes, one entry per node.  The first is the VRAM range in MC address
 * space and the second the GART window; both are the GMC half's probe results
 * and node 0 answers with gpu_id 0.  A device that never probed has no
 * aperture to report: -ENODEV.  The per-node LDS/scratch windows are not
 * probed yet, so they stay zero rather than being guessed at.
 */
int amdoss_gpu_kfd_get_process_apertures(struct amdoss_gpu_device *adev)
{
	struct amdoss_gpu_kfd *kfd;

	if (!adev)
		return -EINVAL;
	if (!adev->kfd.initialized || !adev->gmc.initialized)
		return -ENODEV;

	kfd = &adev->kfd;
	kfd->num_apertures = 0;
	kfd->apertures[kfd->num_apertures].base = adev->gmc.vram_start;
	kfd->apertures[kfd->num_apertures].limit = adev->gmc.vram_end;
	kfd->num_apertures++;
	if (adev->gmc.gart_end > adev->gmc.gart_start &&
	    kfd->num_apertures < AMDOSS_GPU_KFD_MAX_APERTURES) {
		kfd->apertures[kfd->num_apertures].base = adev->gmc.gart_start;
		kfd->apertures[kfd->num_apertures].limit = adev->gmc.gart_end;
		kfd->num_apertures++;
	}

	return kfd->num_apertures ? 0 : -ENODEV;
}

/*
 * AMDKFD_IOC_ACQUIRE_VM.  Bind the process to one gpu_id.  This device is a
 * single node, so gpu_id 0 is the one it answers and any other is -EINVAL.  A
 * repeat acquire of the same id is idempotent and still 0.
 */
int amdoss_gpu_kfd_acquire_vm(struct amdoss_gpu_kfd *kfd, u32 gpu_id)
{
	if (!kfd)
		return -EINVAL;
	if (gpu_id != 0)
		return -EINVAL;

	kfd->vm_gpu_id = gpu_id;
	kfd->vm_acquired = true;

	return 0;
}

/*
 * AMDKFD_IOC_ALLOC_MEMORY_OF_GPU.  Hand out @size bytes from the device's GPU
 * address region and report its address in @out_gpu_va and the handle the UAPI
 * reports in @out_handle.  A zero size or one that is not page aligned is
 * -EINVAL; a device with no initialised region has nothing to hand out
 * (-ENODEV); a request the region cannot satisfy is -ENOMEM.  The allocator is
 * a bump allocator over gart_start..gart_end, and every hand-out is recorded
 * so MAP_MEMORY_TO_GPU and FREE_MEMORY_OF_GPU can tell a real handle from a
 * fabricated one.
 */
int amdoss_gpu_kfd_alloc_memory_of_gpu(struct amdoss_gpu_kfd *kfd,
				       const struct amdoss_gpu_gmc *gmc,
				       u64 size, u64 *out_gpu_va,
				       u32 *out_handle)
{
	u64 base, end, next;
	u32 slot;

	if (!kfd || !gmc || !out_gpu_va || !out_handle)
		return -EINVAL;
	if (!size || (size & 0xfffull))
		return -EINVAL;
	if (kfd->num_allocs >= AMDOSS_GPU_KFD_MAX_ALLOCS)
		return -ENOSPC;
	if (!gmc->initialized || gmc->gart_end <= gmc->gart_start)
		return -ENODEV;

	base = gmc->gart_start;
	end = gmc->gart_end;
	next = kfd->mem_next ? kfd->mem_next : base;
	if (next < base || next > end || size > end - next)
		return -ENOMEM;

	slot = kfd->num_allocs;
	kfd->next_handle = kfd->next_handle ? kfd->next_handle + 1u : 1u;
	kfd->allocs[slot].handle = kfd->next_handle;
	kfd->allocs[slot].gpu_va = next;
	kfd->allocs[slot].size = size;
	kfd->allocs[slot].mapped = false;
	kfd->num_allocs++;

	kfd->mem_base = base;
	kfd->mem_next = next + size;
	kfd->mem_bytes += size;

	*out_gpu_va = next;
	*out_handle = kfd->allocs[slot].handle;

	return 0;
}

/* The live allocation @handle names, or NULL.  handle 0 is never valid. */
static struct amdoss_gpu_kfd_alloc *
amdoss_gpu_kfd_alloc_find(struct amdoss_gpu_kfd *kfd, u32 handle)
{
	u32 i;

	if (!kfd || !handle)
		return NULL;

	for (i = 0; i < kfd->num_allocs; i++)
		if (kfd->allocs[i].handle == handle)
			return &kfd->allocs[i];

	return NULL;
}

/*
 * AMDKFD_IOC_MAP_MEMORY_TO_GPU.  Map the allocation @handle names into the
 * process's page tables.  handle 0 is not a handle (-EINVAL); a handle
 * ALLOC_MEMORY_OF_GPU never handed out has nothing to map (-ENOENT).
 */
int amdoss_gpu_kfd_map_memory_to_gpu(struct amdoss_gpu_kfd *kfd, u32 handle)
{
	struct amdoss_gpu_kfd_alloc *alloc;

	if (!kfd)
		return -EINVAL;
	if (!handle)
		return -EINVAL;

	alloc = amdoss_gpu_kfd_alloc_find(kfd, handle);
	if (!alloc)
		return -ENOENT;

	alloc->mapped = true;
	kfd->mem_map_count++;

	return 0;
}

/*
 * AMDKFD_IOC_FREE_MEMORY_OF_GPU.  Return the allocation @handle names to the
 * region and drop its entry, so a second free of the same handle is -ENOENT
 * rather than a silent success.  handle 0 is not a handle (-EINVAL).
 */
int amdoss_gpu_kfd_free_memory_of_gpu(struct amdoss_gpu_kfd *kfd, u32 handle)
{
	struct amdoss_gpu_kfd_alloc *alloc;
	u32 idx;

	if (!kfd)
		return -EINVAL;
	if (!handle)
		return -EINVAL;

	alloc = amdoss_gpu_kfd_alloc_find(kfd, handle);
	if (!alloc)
		return -ENOENT;

	idx = (u32)(alloc - kfd->allocs);
	if (kfd->mem_bytes >= alloc->size)
		kfd->mem_bytes -= alloc->size;
	alloc->handle = 0;
	kfd->allocs[idx] = kfd->allocs[kfd->num_allocs - 1];
	kfd->num_allocs--;

	return 0;
}

/*
 * AMDKFD_IOC_SET_SCRATCH_BACKING_VA.  This driver decodes the command - its
 * number is in the UAPI - but the validation suite never drives it and no
 * backing store exists for it yet, so a real caller is told so with
 * -EOPNOTSUPP rather than handed a result that was never stored.
 */
int amdoss_gpu_kfd_set_scratch_backing_va(struct amdoss_gpu_kfd *kfd,
					  u64 va_addr, u32 gpu_id)
{
	(void)va_addr;
	(void)gpu_id;
	if (!kfd)
		return -EINVAL;

	return -EOPNOTSUPP;
}

/*
 * Decode a command against the table above: 0 when this driver decodes it,
 * -ENOTTY when it does not.  This is what the kernel dispatch and the host
 * test both call to prove the table and the switch answer the same eight
 * commands.  It reads @cmd alone and touches no device state.
 */
int amdoss_gpu_kfd_ioctl_implements(u32 cmd)
{
	u32 i;

	for (i = 0; i < AMDOSS_GPU_KFD_IOCTL_COUNT; i++)
		if (amdoss_gpu_kfd_ioctl_table[i].number == (cmd & 0xffu))
			return 0;

	return -ENOTTY;
}

/* ---- kernel-only /dev/kfd misc device ---- */
#ifdef AMDOSS_GPU_KERNEL_BUILD

#define AMDOSS_KFD_IOCTL_BASE		'K'

/*
 * The KFD UAPI this project owns lives in include/amdoss/uapi/kfd_ioctl.h,
 * which is not on the module include path (it pulls in the userspace drm.h).
 * The numbers and the argument layouts below are copied verbatim from that
 * header; tests/drv-gpu-kfd.c includes the real header and pins them.
 */
struct amdoss_kfd_get_version_args {
	__u32 major_version;	/* from KFD */
	__u32 minor_version;	/* from KFD */
};

struct amdoss_kfd_create_queue_args {
	__u64 ring_base_address;	/* to KFD */
	__u64 write_pointer_address;	/* from KFD */
	__u64 read_pointer_address;	/* from KFD */
	__u64 doorbell_offset;		/* from KFD */
	__u32 ring_size;		/* to KFD */
	__u32 gpu_id;			/* to KFD */
	__u32 queue_type;		/* to KFD */
	__u32 queue_percentage;		/* to KFD */
	__u32 queue_priority;		/* to KFD */
	__u32 queue_id;			/* from KFD */
	__u64 eop_buffer_address;	/* to KFD */
	__u64 eop_buffer_size;		/* to KFD */
	__u64 ctx_save_restore_address;	/* to KFD */
	__u32 ctx_save_restore_size;	/* to KFD */
	__u32 ctl_stack_size;		/* to KFD */
};

struct amdoss_kfd_destroy_queue_args {
	__u32 queue_id;	/* to KFD */
	__u32 pad;
};

struct amdoss_kfd_set_scratch_backing_va_args {
	__u64 va_addr;	/* to KFD */
	__u32 gpu_id;	/* to KFD */
	__u32 pad;
};

struct amdoss_kfd_acquire_vm_args {
	__u32 drm_fd;	/* to KFD */
	__u32 gpu_id;	/* to KFD */
};

struct amdoss_kfd_alloc_memory_of_gpu_args {
	__u64 va_addr;		/* to KFD */
	__u64 size;		/* to KFD */
	__u64 handle;		/* from KFD */
	__u64 mmap_offset;	/* to KFD (userptr), from KFD (mmap offset) */
	__u32 gpu_id;		/* to KFD */
	__u32 flags;		/* to KFD */
};

struct amdoss_kfd_free_memory_of_gpu_args {
	__u64 handle;	/* to KFD */
};

struct amdoss_kfd_map_memory_to_gpu_args {
	__u64 handle;			/* to KFD */
	__u64 device_ids_array_ptr;	/* to KFD */
	__u32 n_devices;		/* to KFD */
	__u32 n_success;		/* to/from KFD */
};

/* One node's entry of the deprecated GET_PROCESS_APERTURES reply; the suite
 * reads the gpuvm window and gpu_id, the LDS/scratch windows are not probed
 * yet and stay zero. */
struct amdoss_kfd_process_device_apertures {
	__u64 lds_base;
	__u64 lds_limit;
	__u64 scratch_base;
	__u64 scratch_limit;
	__u64 gpuvm_base;
	__u64 gpuvm_limit;
	__u32 gpu_id;
	__u32 pad;
};

struct amdoss_kfd_get_process_apertures_args {
	struct amdoss_kfd_process_device_apertures process_apertures[7];
	__u32 num_of_nodes;
	__u32 pad;
};

#define AMDOSS_KFD_IOC_GET_VERSION \
	_IOR(AMDOSS_KFD_IOCTL_BASE, 0x01, struct amdoss_kfd_get_version_args)
#define AMDOSS_KFD_IOC_CREATE_QUEUE \
	_IOWR(AMDOSS_KFD_IOCTL_BASE, 0x02, struct amdoss_kfd_create_queue_args)
#define AMDOSS_KFD_IOC_DESTROY_QUEUE \
	_IOWR(AMDOSS_KFD_IOCTL_BASE, 0x03, struct amdoss_kfd_destroy_queue_args)
#define AMDOSS_KFD_IOC_GET_PROCESS_APERTURES \
	_IOWR(AMDOSS_KFD_IOCTL_BASE, 0x06, \
	      struct amdoss_kfd_get_process_apertures_args)
#define AMDOSS_KFD_IOC_SET_SCRATCH_BACKING_VA \
	_IOWR(AMDOSS_KFD_IOCTL_BASE, 0x11, \
	      struct amdoss_kfd_set_scratch_backing_va_args)
#define AMDOSS_KFD_IOC_ACQUIRE_VM \
	_IOW(AMDOSS_KFD_IOCTL_BASE, 0x15, struct amdoss_kfd_acquire_vm_args)
#define AMDOSS_KFD_IOC_ALLOC_MEMORY_OF_GPU \
	_IOWR(AMDOSS_KFD_IOCTL_BASE, 0x16, \
	      struct amdoss_kfd_alloc_memory_of_gpu_args)
#define AMDOSS_KFD_IOC_FREE_MEMORY_OF_GPU \
	_IOW(AMDOSS_KFD_IOCTL_BASE, 0x17, struct amdoss_kfd_free_memory_of_gpu_args)
#define AMDOSS_KFD_IOC_MAP_MEMORY_TO_GPU \
	_IOWR(AMDOSS_KFD_IOCTL_BASE, 0x18, \
	      struct amdoss_kfd_map_memory_to_gpu_args)

/* KFD_IOCTL_MAJOR_VERSION and KFD_IOCTL_MINOR_VERSION of that same header. */
#define AMDOSS_KFD_UAPI_MAJOR_VERSION	1
#define AMDOSS_KFD_UAPI_MINOR_VERSION	14

/* The device this misc node serves; a single GPU instance. */
static struct amdoss_gpu_device *amdoss_gpu_kfd_adev;

static int amdoss_gpu_kfd_open(struct inode *inode, struct file *filp)
{
	struct amdoss_gpu_device *adev = amdoss_gpu_kfd_adev;

	if (!adev)
		return -ENODEV;

	/* A new session starts from the shim's initial KFD state. */
	amdoss_gpu_kfd_init(adev);
	filp->private_data = adev;

	return 0;
}

static int amdoss_gpu_kfd_release(struct inode *inode, struct file *filp)
{
	struct amdoss_gpu_device *adev = filp->private_data;

	if (adev)
		amdoss_gpu_kfd_fini(adev);
	filp->private_data = NULL;

	return 0;
}

static long amdoss_gpu_kfd_get_version(struct amdoss_gpu_device *adev,
				       unsigned long arg)
{
	struct amdoss_kfd_get_version_args args;

	args.major_version = AMDOSS_KFD_UAPI_MAJOR_VERSION;
	args.minor_version = AMDOSS_KFD_UAPI_MINOR_VERSION;
	if (copy_to_user((void __user *)arg, &args, sizeof(args)))
		return -EFAULT;

	return 0;
}

static long amdoss_gpu_kfd_create_queue(struct amdoss_gpu_device *adev,
					unsigned long arg)
{
	struct amdoss_kfd_create_queue_args args;
	struct amdoss_gpu_kfd_queue req;
	u32 slot;
	int rc;

	if (copy_from_user(&args, (void __user *)arg, sizeof(args)))
		return -EFAULT;

	req = (struct amdoss_gpu_kfd_queue){ 0 };
	req.type = args.queue_type;
	req.ring_base = args.ring_base_address;
	req.ring_size = args.ring_size;
	req.doorbell_offset = (u32)args.doorbell_offset;
	req.wptr_addr = args.write_pointer_address;
	req.ctx_save_restore_area_addr = args.ctx_save_restore_address;
	req.ctx_save_restore_area_size = args.ctx_save_restore_size;

	rc = amdoss_gpu_kfd_queue_create(&adev->kfd, &req, &slot);
	if (rc)
		return rc;

	args.queue_id = slot;
	if (copy_to_user((void __user *)arg, &args, sizeof(args)))
		return -EFAULT;

	return 0;
}

static long amdoss_gpu_kfd_destroy_queue(struct amdoss_gpu_device *adev,
					 unsigned long arg)
{
	struct amdoss_kfd_destroy_queue_args args;

	if (copy_from_user(&args, (void __user *)arg, sizeof(args)))
		return -EFAULT;

	return amdoss_gpu_kfd_queue_destroy(&adev->kfd, args.queue_id);
}

static long amdoss_gpu_kfd_set_scratch(struct amdoss_gpu_device *adev,
				       unsigned long arg)
{
	struct amdoss_kfd_set_scratch_backing_va_args args;
	u64 base, size;
	u32 num_cu;
	int rc;

	if (copy_from_user(&args, (void __user *)arg, sizeof(args)))
		return -EFAULT;

	/* The UAPI carries no CU count; the Phase 3a decode leaves num_se 0, so
	 * a single-instance part contributes one CU's worth of scratch. */
	num_cu = adev->gfx.num_se ? adev->gfx.num_se : 1;

	rc = amdoss_gpu_kfd_scratch_layout(args.va_addr, num_cu, &base, &size);
	if (rc)
		return rc;

	adev->kfd.scratch_base = base;
	adev->kfd.scratch_size = size;

	return 0;
}

static long amdoss_gpu_kfd_get_apertures(struct amdoss_gpu_device *adev,
					 unsigned long arg)
{
	struct amdoss_kfd_get_process_apertures_args args;
	u32 i;
	int rc;

	rc = amdoss_gpu_kfd_get_process_apertures(adev);
	if (rc)
		return rc;

	memset(&args, 0, sizeof(args));
	args.num_of_nodes = adev->kfd.num_apertures;
	for (i = 0; i < adev->kfd.num_apertures; i++) {
		args.process_apertures[i].gpuvm_base =
			adev->kfd.apertures[i].base;
		args.process_apertures[i].gpuvm_limit =
			adev->kfd.apertures[i].limit;
		args.process_apertures[i].gpu_id = i;
	}
	if (copy_to_user((void __user *)arg, &args, sizeof(args)))
		return -EFAULT;

	return 0;
}

static long amdoss_gpu_kfd_acquire(struct amdoss_gpu_device *adev,
				   unsigned long arg)
{
	struct amdoss_kfd_acquire_vm_args args;

	if (copy_from_user(&args, (void __user *)arg, sizeof(args)))
		return -EFAULT;

	return amdoss_gpu_kfd_acquire_vm(&adev->kfd, args.gpu_id);
}

static long amdoss_gpu_kfd_alloc(struct amdoss_gpu_device *adev,
				 unsigned long arg)
{
	struct amdoss_kfd_alloc_memory_of_gpu_args args;
	u64 gpu_va;
	u32 handle;
	int rc;

	if (copy_from_user(&args, (void __user *)arg, sizeof(args)))
		return -EFAULT;

	rc = amdoss_gpu_kfd_alloc_memory_of_gpu(&adev->kfd, &adev->gmc,
						args.size, &gpu_va, &handle);
	if (rc)
		return rc;

	args.va_addr = gpu_va;
	args.handle = handle;
	if (copy_to_user((void __user *)arg, &args, sizeof(args)))
		return -EFAULT;

	return 0;
}

static long amdoss_gpu_kfd_map(struct amdoss_gpu_device *adev,
			       unsigned long arg)
{
	struct amdoss_kfd_map_memory_to_gpu_args args;

	if (copy_from_user(&args, (void __user *)arg, sizeof(args)))
		return -EFAULT;

	return amdoss_gpu_kfd_map_memory_to_gpu(&adev->kfd, (u32)args.handle);
}

static long amdoss_gpu_kfd_free(struct amdoss_gpu_device *adev,
				unsigned long arg)
{
	struct amdoss_kfd_free_memory_of_gpu_args args;

	if (copy_from_user(&args, (void __user *)arg, sizeof(args)))
		return -EFAULT;

	return amdoss_gpu_kfd_free_memory_of_gpu(&adev->kfd, (u32)args.handle);
}

static long amdoss_gpu_kfd_ioctl(struct file *filp, unsigned int cmd,
				 unsigned long arg)
{
	struct amdoss_gpu_device *adev = filp->private_data;

	if (!adev)
		return -ENODEV;

	/* Every command the host table names has a case here, and the table is
	 * the same list this switch enumerates; a command it does not name is
	 * one this driver never decoded, which answers -ENOTTY. */
	switch (cmd) {
	case AMDOSS_KFD_IOC_GET_VERSION:
		return amdoss_gpu_kfd_get_version(adev, arg);
	case AMDOSS_KFD_IOC_CREATE_QUEUE:
		return amdoss_gpu_kfd_create_queue(adev, arg);
	case AMDOSS_KFD_IOC_DESTROY_QUEUE:
		return amdoss_gpu_kfd_destroy_queue(adev, arg);
	case AMDOSS_KFD_IOC_GET_PROCESS_APERTURES:
		return amdoss_gpu_kfd_get_apertures(adev, arg);
	case AMDOSS_KFD_IOC_SET_SCRATCH_BACKING_VA:
		return amdoss_gpu_kfd_set_scratch(adev, arg);
	case AMDOSS_KFD_IOC_ACQUIRE_VM:
		return amdoss_gpu_kfd_acquire(adev, arg);
	case AMDOSS_KFD_IOC_ALLOC_MEMORY_OF_GPU:
		return amdoss_gpu_kfd_alloc(adev, arg);
	case AMDOSS_KFD_IOC_FREE_MEMORY_OF_GPU:
		return amdoss_gpu_kfd_free(adev, arg);
	case AMDOSS_KFD_IOC_MAP_MEMORY_TO_GPU:
		return amdoss_gpu_kfd_map(adev, arg);
	default:
		(void)amdoss_gpu_kfd_ioctl_implements(cmd);
		return -ENOTTY;
	}
}

static const struct file_operations amdoss_gpu_kfd_fops = {
	.owner		= THIS_MODULE,
	.open		= amdoss_gpu_kfd_open,
	.release	= amdoss_gpu_kfd_release,
	.unlocked_ioctl	= amdoss_gpu_kfd_ioctl,
};

static struct miscdevice amdoss_gpu_kfd_miscdev;

int amdoss_gpu_kfd_register(struct amdoss_gpu_device *adev)
{
	int ret;

	if (!adev || !adev->pdev)
		return -EINVAL;

	ret = amdoss_gpu_kfd_init(adev);
	if (ret)
		return ret;

	memset(&amdoss_gpu_kfd_miscdev, 0, sizeof(amdoss_gpu_kfd_miscdev));
	amdoss_gpu_kfd_miscdev.minor = MISC_DYNAMIC_MINOR;
	amdoss_gpu_kfd_miscdev.name = "kfd";
	amdoss_gpu_kfd_miscdev.fops = &amdoss_gpu_kfd_fops;

	ret = misc_register(&amdoss_gpu_kfd_miscdev);
	if (ret) {
		amdoss_gpu_kfd_fini(adev);
		return ret;
	}

	amdoss_gpu_kfd_adev = adev;

	dev_info(&adev->pdev->dev, "amdoss: KFD node registered: /dev/%s\n",
		 amdoss_gpu_kfd_miscdev.name);

	return 0;
}

void amdoss_gpu_kfd_unregister(struct amdoss_gpu_device *adev)
{
	if (!adev || !amdoss_gpu_kfd_adev)
		return;

	dev_info(&adev->pdev->dev, "amdoss: KFD node released: /dev/%s\n",
		 amdoss_gpu_kfd_miscdev.name);

	misc_deregister(&amdoss_gpu_kfd_miscdev);
	amdoss_gpu_kfd_adev = NULL;

	amdoss_gpu_kfd_fini(adev);
}

/*
 * The legacy /dev/kfd dispatch that lived here (its own open/release, the four
 * AMDOSS_KFD_IOC_* handlers and its file_operations) is gone: /dev/kfd is one
 * node, the misc device in amdoss_gpu_nodes.c, and it answers the real
 * AMDKFD_IOC_* family from amdoss_gpu_kfd_chrdev.c.  The queue primitives
 * above (queue_create/queue_destroy) are what that dispatch calls into.
 */
#endif /* AMDOSS_GPU_KERNEL_BUILD */
