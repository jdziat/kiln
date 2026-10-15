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

#define AMDOSS_KFD_IOC_GET_VERSION \
	_IOR(AMDOSS_KFD_IOCTL_BASE, 0x01, struct amdoss_kfd_get_version_args)
#define AMDOSS_KFD_IOC_CREATE_QUEUE \
	_IOWR(AMDOSS_KFD_IOCTL_BASE, 0x02, struct amdoss_kfd_create_queue_args)
#define AMDOSS_KFD_IOC_DESTROY_QUEUE \
	_IOWR(AMDOSS_KFD_IOCTL_BASE, 0x03, struct amdoss_kfd_destroy_queue_args)
#define AMDOSS_KFD_IOC_SET_SCRATCH_BACKING_VA \
	_IOWR(AMDOSS_KFD_IOCTL_BASE, 0x11, \
	      struct amdoss_kfd_set_scratch_backing_va_args)

/* KFD_IOCTL_MAJOR_VERSION and KFD_IOCTL_MINOR_VERSION of that same header. */
#define AMDOSS_KFD_UAPI_MAJOR_VERSION	1
#define AMDOSS_KFD_UAPI_MINOR_VERSION	14

/*
 * The numbers the dispatch below accepts, named so a checker can read them
 * back out of amdoss_gpu.ko and compare them with include/amdoss/uapi/kfd_ioctl.h.
 */
const u32 amdoss_gpu_kfd_ioctl_numbers[4] = {
	AMDOSS_KFD_IOC_GET_VERSION,
	AMDOSS_KFD_IOC_CREATE_QUEUE,
	AMDOSS_KFD_IOC_DESTROY_QUEUE,
	AMDOSS_KFD_IOC_SET_SCRATCH_BACKING_VA,
};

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

static long amdoss_gpu_kfd_ioctl(struct file *filp, unsigned int cmd,
				 unsigned long arg)
{
	struct amdoss_gpu_device *adev = filp->private_data;

	if (!adev)
		return -ENODEV;

	switch (cmd) {
	case AMDOSS_KFD_IOC_GET_VERSION:
		return amdoss_gpu_kfd_get_version(adev, arg);
	case AMDOSS_KFD_IOC_CREATE_QUEUE:
		return amdoss_gpu_kfd_create_queue(adev, arg);
	case AMDOSS_KFD_IOC_DESTROY_QUEUE:
		return amdoss_gpu_kfd_destroy_queue(adev, arg);
	case AMDOSS_KFD_IOC_SET_SCRATCH_BACKING_VA:
		return amdoss_gpu_kfd_set_scratch(adev, arg);
	default:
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

#endif /* AMDOSS_GPU_KERNEL_BUILD */
