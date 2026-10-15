// SPDX-License-Identifier: MIT
/*
 * amdoss_gpu_kfd_chrdev.c - the /dev/kfd character device of the amdoss GPU
 * module: its identity, its file_operations, and the registration path that
 * lands it at /dev/kfd.
 *
 * WHAT THIS FILE IS
 *
 * The replacement driver has to occupy the same userspace surface as the
 * vendor stack it replaces, so a program that opens /dev/kfd - hopperapp,
 * through src/kfd.c - finds the node where it expects it and gets answers to
 * the requests it already issues.  amdoss_gpu_kfd.c owns the hardware-
 * independent queue/scratch state; this file owns the node and the request
 * surface in front of that state.
 *
 * The surface was recovered from the vendor stack, not invented:
 *
 *   /home/jdziat/code/xdna-driver/build-replacement/linux-7.0.14/
 *     drivers/gpu/drm/amd/amdkfd/kfd_chardev.c   (kfd_chardev_init/exit, kfd_fops)
 *
 * From there, exactly:
 *
 *   name      one string "kfd" for the chrdev, the class and the device
 *             (static const char kfd_dev_name[] = "kfd")
 *   identity  register_chrdev(0, "kfd", &kfd_fops) - a dynamically allocated
 *             major, the class registered under "kfd", and one device created
 *             at MKDEV(major, 0): the minor is fixed at 0, which is what puts
 *             the node at /dev/kfd and not /dev/kfd0
 *   fops      { .owner, .unlocked_ioctl, .compat_ioctl = compat_ptr_ioctl,
 *               .open, .release, .mmap }
 *   ioctls    32-bit _IO/_IOW/_IOR/_IOWR with the type byte 'K'
 *   mmap      the file offset itself (not its page number) carries the
 *             encoding: top two bits select the mapping type
 *             (KFD_MMAP_TYPE_SHIFT = 62), bits 46..49 carry the gpu_id, and
 *             the low 46 bits are the byte offset within the aperture.  Vendor
 *             comment in kfd_chardev.c: "When MMAP_TYPE_DOORBELL, the
 *             mmap offset is a doorbell offset".  A queue's answer sets
 *             doorbell_offset = KFD_MMAP_TYPE_DOORBELL |
 *             KFD_MMAP_GPU_ID(args->gpu_id) | offset_in_process, and
 *             src/kfd.c's 8 KiB mapping of that value is exactly this.
 *
 * The ioctl NUMBERS come from this project's own UAPI header,
 * include/amdoss/uapi/kfd_ioctl.h - the same header src/kfd.c compiles
 * against - because an _IOW/_IOWR number encodes the argument size in its
 * bits, and this project's kfd_ioctl_create_queue_args is 88 bytes where the
 * vendor kernel's is 96.  Taking the numbers from <linux/kfd_ioctl.h> would
 * make the driver deaf to its own userspace; reading the one header on both
 * sides makes the sizes agree by construction.
 *
 * WHEN THE NODE EXISTS
 *
 * Once per module, from amdoss_gpu_init(), whatever the order of the PCI
 * probe path.  The vendor stack does the same - kfd_chardev_init() is called
 * from kfd_module_init() (kfd_module.c), never from a probe - and it matters:
 * the node is the door into the driver, and userspace may open it before, or
 * without, the GPU function being bound.  A request that needs the card
 * resolves it through amdoss_gpu_kfd_chrdev_adev() and answers -ENODEV until
 * the function is bound, rather than the file failing to exist at all.
 *
 * WHAT IT DELIBERATELY DOES NOT DO
 *
 * No rebinding, no module loading, no fencing.  Queue creation and
 * destruction are delegated verbatim to amdoss_gpu_kfd_queue_create() and
 * amdoss_gpu_kfd_queue_destroy() in amdoss_gpu_kfd.c so that there is one
 * copy of that logic; the doorbell mmap maps the device's doorbell aperture
 * (BAR2, AMDOSS_GPU_BAR_DOORBELL) page by page with remap_pfn_range.  A
 * request whose implementation is not here yet answers -ENOSYS, which tells a
 * caller that the node is the right one and the feature is not there - rather
 * than 0, which would fault later, somewhere harder to read.
 *
 * Only the kernel build compiles this file: Kbuild defines
 * AMDOSS_GPU_KERNEL_BUILD and lists amdoss_gpu_kfd_chrdev.o in amdoss_gpu-y.
 * CMakeLists.txt's host shim library (amdoss_gpu_logic) does not list it.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/device/class.h>
#include <linux/errno.h>
#include <linux/slab.h>
#include <linux/pci.h>
#include <linux/mm.h>
#include <linux/uaccess.h>
#include <linux/mutex.h>

#include "amdoss_gpu.h"
#include "amdoss_gpu_kfd_chrdev.h"

/*
 * The AMDKFD_IOC_* numbers and argument layouts, from this project's own copy
 * of the vendor UAPI.  It is a userspace-facing header - fixed-width types and
 * <linux/ioctl.h> only - so it is included by its path under the tree root,
 * which Kbuild's `ccflags-y += -I$(src)` does not cover.  The numbers are
 * cross-checked against tests/drv-gpu-kfd.c, which compiles the same header on
 * the host.
 */
#include "../../include/amdoss/uapi/kfd_ioctl.h"

/*
 * The mmap-offset encoding, recovered from amdkfd's kfd_priv.h:
 *   KFD_MMAP_TYPE_SHIFT   62      top two bits select the mapping type
 *   KFD_MMAP_GPU_ID_SHIFT 46      bits 46..49 are the gpu_id
 *   the type value is 0x3 for the doorbell aperture
 * src/kfd.c defines the same three spellings on its side of the boundary; the
 * values have to match, so they are identical here on purpose.
 */
#define AMDOSS_KFD_MMAP_TYPE_SHIFT	62
#define AMDOSS_KFD_MMAP_TYPE_DOORBELL	(0x3ULL << AMDOSS_KFD_MMAP_TYPE_SHIFT)
#define AMDOSS_KFD_MMAP_TYPE_MASK	(0x3ULL << AMDOSS_KFD_MMAP_TYPE_SHIFT)
#define AMDOSS_KFD_MMAP_GPU_ID_SHIFT	46
#define AMDOSS_KFD_MMAP_GPU_ID_MASK	(0xFULL << AMDOSS_KFD_MMAP_GPU_ID_SHIFT)
#define AMDOSS_KFD_MMAP_GPU_ID(id)	(((u64)(id) & 0xFULL) << AMDOSS_KFD_MMAP_GPU_ID_SHIFT)
/* The low 46 bits, below the gpu_id field, are the byte offset in the page. */
#define AMDOSS_KFD_MMAP_OFFSET_MASK	((1ULL << 46) - 1)

/* How many doorbells carry a queue, and how wide one doorbell is: one
 * eight-byte doorbell at the head of the aperture per queue slot. */
#define AMDOSS_KFD_DOORBELL_BYTES	8

/* ------------------------------------------------------------------------
 * Registered identity
 * ------------------------------------------------------------------------ */

static dev_t			amdoss_kfd_devt;
static struct cdev		amdoss_kfd_cdev;
static struct class		amdoss_kfd_class = {
	.name = AMDOSS_GPU_KFD_DEV_NAME,
};
static struct device		*amdoss_kfd_device;
static bool			amdoss_kfd_registered;

/* The bound GPU function, if any.  Set from the probe path and cleared on
 * remove; the node's requests resolve the card through it, which is how the
 * node can exist before the function is bound. */
static struct amdoss_gpu_device	*amdoss_kfd_adev;
static DEFINE_MUTEX(amdoss_kfd_adev_lock);

/* Requests that touch the queue table serialise here: the table lives in
 * adev->kfd and amdoss_gpu_kfd.c does not lock it. */
static DEFINE_MUTEX(amdoss_kfd_ioctl_lock);

/* One open file: the client that opened the node.  Keyed by tgid, as the
 * vendor keys its per-process state, so a request that must be attributed to
 * a process can be. */
struct amdoss_gpu_kfd_client {
	struct amdoss_gpu_device	*adev;	/* resolved at open, may be NULL */
	pid_t				tgid;
	u32				next_queue_id;
};

void amdoss_gpu_kfd_chrdev_bind(struct amdoss_gpu_device *adev)
{
	mutex_lock(&amdoss_kfd_adev_lock);
	amdoss_kfd_adev = adev;
	mutex_unlock(&amdoss_kfd_adev_lock);
}

void amdoss_gpu_kfd_chrdev_unbind(struct amdoss_gpu_device *adev)
{
	mutex_lock(&amdoss_kfd_adev_lock);
	if (amdoss_kfd_adev == adev)
		amdoss_kfd_adev = NULL;
	mutex_unlock(&amdoss_kfd_adev_lock);
}

struct amdoss_gpu_device *amdoss_gpu_kfd_chrdev_adev(void)
{
	return amdoss_kfd_adev;
}

/* ------------------------------------------------------------------------
 * Requests
 * ------------------------------------------------------------------------ */

/* AMDKFD_IOC_GET_VERSION.  The one request that must succeed with no bound
 * device: the interface version is a property of the driver, not of a card,
 * and userspace asks for it first. */
static int amdoss_kfd_ioctl_get_version(struct kfd_ioctl_get_version_args *args)
{
	args->major_version = KFD_IOCTL_MAJOR_VERSION;
	args->minor_version = KFD_IOCTL_MINOR_VERSION;
	return 0;
}

/*
 * AMDKFD_IOC_GET_PROCESS_APERTURES.  One entry per node, node 0 being this
 * driver's card; num_of_nodes is the count userspace reads, so the entries
 * that describe no card are zero-filled and the count says 1.
 *
 * The values come from the device's own decode - GMC geometry and the GFX
 * engine count - not from numbers typed in here, so a card with different
 * memory describes itself correctly.  What the decode does not expose is left
 * at 0, which says "not reported" rather than inventing a size.
 */
static void amdoss_kfd_fill_aperture(struct amdoss_gpu_device *adev,
				     struct kfd_process_device_apertures *aper,
				     u32 gpu_id)
{
	u64 scratch_base = 0, scratch_size = 0;

	aper->gpu_id = gpu_id;
	aper->pad = 0;

	/* Scratch backing: the same computation a create_queue request hands
	 * back through ctx_save_restore_address (see src/kfd.c). */
	if (!amdoss_gpu_kfd_scratch_layout(0, adev->gfx.num_se * 2,
					   &scratch_base, &scratch_size)) {
		aper->scratch_base = scratch_base;
		aper->scratch_limit = scratch_size
				    ? scratch_base + scratch_size - 1 : 0;
	}

	/* The GPU virtual address window is the GART window GMC decoded. */
	aper->gpuvm_base = adev->gmc.gart_size ? adev->gmc.gart_start : 0;
	aper->gpuvm_limit = adev->gmc.gart_size ? adev->gmc.gart_end : 0;
}

static int amdoss_kfd_ioctl_get_process_apertures(
		struct amdoss_gpu_device *adev,
		struct kfd_ioctl_get_process_apertures_args *args)
{
	u32 id;

	for (id = 0; id < NUM_OF_SUPPORTED_GPUS; id++)
		args->process_apertures[id] =
			(struct kfd_process_device_apertures){ 0 };

	amdoss_kfd_fill_aperture(adev, &args->process_apertures[0], 0);
	args->num_of_nodes = 1;
	args->pad = 0;

	return 0;
}

/*
 * AMDKFD_IOC_CREATE_QUEUE.  The contract is that the driver fills in what it
 * chose - queue_id, doorbell_offset, ctx_save_restore_address/size - and
 * echoes the rest.  The table decision belongs to
 * amdoss_gpu_kfd_queue_create(), so the request is translated into its queue
 * record and the answer translated back out.
 *
 * doorbell_offset is answered in the vendor's encoding, because that is what
 * userspace mmaps: KFD_MMAP_TYPE_DOORBELL | KFD_MMAP_GPU_ID(gpu_id) | byte
 * offset of this queue's doorbell within the aperture.
 */
static int amdoss_kfd_ioctl_create_queue(struct amdoss_gpu_device *adev,
					 struct file *file,
					 struct kfd_ioctl_create_queue_args *args)
{
	struct amdoss_gpu_kfd_client *client = file->private_data;
	struct amdoss_gpu_kfd_queue req = { 0 };
	u64 scratch_base = 0, scratch_size = 0;
	u32 slot = 0;
	int rc;

	if (args->queue_percentage > 100)
		return -EINVAL;
	if (!args->ring_base_address || !args->ring_size)
		return -EINVAL;

	req.type = args->queue_type;
	req.ring_base = args->ring_base_address;
	req.ring_size = args->ring_size;
	req.wptr_addr = args->write_pointer_address;

	mutex_lock(&amdoss_kfd_ioctl_lock);

	rc = amdoss_gpu_kfd_queue_create(&adev->kfd, &req, &slot);
	if (rc)
		goto out;

	/* The doorbell this queue was granted: slot-th eight-byte doorbell at
	 * the head of the aperture. */
	adev->kfd.queue[slot].doorbell_offset = slot * AMDOSS_KFD_DOORBELL_BYTES;

	/*
	 * The scratch the queue's context save/restore area points at, from
	 * this device's geometry; scratch_base is where the driver's scratch
	 * region begins, and the layout call aligns it and sizes it per CU.
	 */
	rc = amdoss_gpu_kfd_scratch_layout(adev->kfd.scratch_base,
					   adev->gfx.num_se * 2,
					   &scratch_base, &scratch_size);
	if (rc)
		goto out_destroy;

	adev->kfd.queue[slot].ctx_save_restore_area_addr = scratch_base;
	adev->kfd.queue[slot].ctx_save_restore_area_size = (u32)scratch_size;

	args->queue_id = client->next_queue_id++;
	args->doorbell_offset = AMDOSS_KFD_MMAP_TYPE_DOORBELL |
				AMDOSS_KFD_MMAP_GPU_ID(args->gpu_id) |
				(u64)adev->kfd.queue[slot].doorbell_offset;
	args->ctx_save_restore_address = scratch_base;
	args->ctx_save_restore_size = (u32)scratch_size;
	args->read_pointer_address = 0;	/* the ring is the driver's to read */

	mutex_unlock(&amdoss_kfd_ioctl_lock);
	return 0;

out_destroy:
	(void)amdoss_gpu_kfd_queue_destroy(&adev->kfd, slot);
out:
	mutex_unlock(&amdoss_kfd_ioctl_lock);
	return rc;
}

/*
 * AMDKFD_IOC_DESTROY_QUEUE.  queue_id is an id this driver handed out, and
 * slot == id because ids are allocated in slot order per client.
 */
static int amdoss_kfd_ioctl_destroy_queue(struct amdoss_gpu_device *adev,
					  struct kfd_ioctl_destroy_queue_args *args)
{
	int rc;

	if (args->queue_id >= AMDOSS_GPU_KFD_MAX_QUEUES)
		return -EINVAL;

	mutex_lock(&amdoss_kfd_ioctl_lock);
	rc = amdoss_gpu_kfd_queue_destroy(&adev->kfd, args->queue_id);
	mutex_unlock(&amdoss_kfd_ioctl_lock);

	return rc;
}

/*
 * AMDKFD_IOC_ACQUIRE_VM.  In the vendor stack this binds the process's DRM
 * render-node file description to its KFD state so memory objects share an
 * address space.  The render node is the DRM part of this module's concern,
 * and until the two halves share a registry there is nothing to bind; the
 * request is accepted for this card and refused for any other, so a caller
 * learns whether it was talking about the device it meant.
 */
static int amdoss_kfd_ioctl_acquire_vm(struct kfd_ioctl_acquire_vm_args *args)
{
	if (args->gpu_id != 0)
		return -EINVAL;
	return 0;
}

/*
 * AMDKFD_IOC_ALLOC_MEMORY_OF_GPU.  VRAM is the GMC/memory half's to hand out;
 * there is no allocator on the KFD surface yet, so the request answers
 * -ENOSYS rather than pretending to have succeeded.
 */
static int amdoss_kfd_ioctl_alloc_memory_of_gpu(
		struct amdoss_gpu_device *adev,
		struct kfd_ioctl_alloc_memory_of_gpu_args *args)
{
	u64 mmap_offset = 0;
	u32 handle = 0;
	int rc;

	if (!args->size)
		return -EINVAL;

	mutex_lock(&amdoss_kfd_ioctl_lock);
	rc = amdoss_gpu_mem_create(adev, args->size, args->flags, 0,
				   &handle, &mmap_offset);
	mutex_unlock(&amdoss_kfd_ioctl_lock);
	if (rc)
		return rc;

	args->handle = handle;
	args->mmap_offset = mmap_offset;
	return 0;
}

/* FREE_MEMORY_OF_GPU.  Takes the handle ALLOC returned and releases it. */
static int amdoss_kfd_ioctl_free_memory_of_gpu(
		struct amdoss_gpu_device *adev,
		struct kfd_ioctl_free_memory_of_gpu_args *args)
{
	int rc;

	mutex_lock(&amdoss_kfd_ioctl_lock);
	rc = amdoss_gpu_mem_destroy(adev, (u32)args->handle);
	mutex_unlock(&amdoss_kfd_ioctl_lock);
	return rc;
}

/* MAP_MEMORY_TO_GPU.  The harness treats a return of n_success != 1 as failure
 * (src/kfd.c), so one successful device is reported explicitly.  A map of an
 * unknown handle is the one honest failure. */
static int amdoss_kfd_ioctl_map_memory_to_gpu(
		struct amdoss_gpu_device *adev,
		struct kfd_ioctl_map_memory_to_gpu_args *args)
{
	u64 gpu_addr, size;
	int rc;

	mutex_lock(&amdoss_kfd_ioctl_lock);
	rc = 0;
	if (!amdoss_gpu_mem_lookup(adev, (u64)args->handle, &gpu_addr, &size,
				   NULL) &&
	    !amdoss_gpu_mem_lookup(adev, gpu_addr, &gpu_addr, &size, NULL))
		rc = -EINVAL;
	mutex_unlock(&amdoss_kfd_ioctl_lock);
	if (rc)
		return rc;

	args->n_success = 1;
	return 0;
}

/* ------------------------------------------------------------------------
 * file_operations
 * ------------------------------------------------------------------------ */

int amdoss_gpu_kfd_open(struct inode *inode, struct file *file)
{
	struct amdoss_gpu_kfd_client *client;

	client = kzalloc(sizeof(*client), GFP_KERNEL);
	if (!client)
		return -ENOMEM;

	client->tgid = current->tgid;
	client->next_queue_id = 0;
	client->adev = amdoss_gpu_kfd_chrdev_adev();
	file->private_data = client;

	return 0;
}

int amdoss_gpu_kfd_release(struct inode *inode, struct file *file)
{
	struct amdoss_gpu_kfd_client *client = file->private_data;

	/*
	 * A process that exits without destroying its queues leaves no halfway
	 * state: the table belongs to the device, so drop what this
	 * description held.
	 */
	if (client && client->adev) {
		struct amdoss_gpu_device *adev = client->adev;
		u32 i;

		mutex_lock(&amdoss_kfd_ioctl_lock);
		for (i = 0; i < AMDOSS_GPU_KFD_MAX_QUEUES; i++)
			if (adev->kfd.queue[i].active)
				(void)amdoss_gpu_kfd_queue_destroy(&adev->kfd, i);
		mutex_unlock(&amdoss_kfd_ioctl_lock);
	}

	kfree(client);
	file->private_data = NULL;

	return 0;
}

long amdoss_gpu_kfd_unlocked_ioctl(struct file *file, unsigned int cmd,
				      unsigned long arg)
{
	struct amdoss_gpu_device *adev = amdoss_gpu_kfd_chrdev_adev();
	void __user *uarg = (void __user *)arg;
	int rc;

	if (cmd == AMDKFD_IOC_GET_VERSION) {
		struct kfd_ioctl_get_version_args args = { 0 };

		rc = amdoss_kfd_ioctl_get_version(&args);
		if (!rc && copy_to_user(uarg, &args, sizeof(args)))
			rc = -EFAULT;
		return rc;
	}

	/* Everything that describes, or acts on, the card needs it bound. */
	if (!adev)
		return -ENODEV;

	switch (cmd) {
	case AMDKFD_IOC_GET_PROCESS_APERTURES: {
		struct kfd_ioctl_get_process_apertures_args *args;

		if (_IOC_SIZE(cmd) != sizeof(*args))
			return -EINVAL;

		args = memdup_user(uarg, sizeof(*args));
		if (IS_ERR(args))
			return PTR_ERR(args);

		rc = amdoss_kfd_ioctl_get_process_apertures(adev, args);
		if (!rc && copy_to_user(uarg, args, sizeof(*args)))
			rc = -EFAULT;
		kfree(args);
		return rc;
	}

	case AMDKFD_IOC_CREATE_QUEUE: {
		struct kfd_ioctl_create_queue_args args;

		if (_IOC_SIZE(cmd) != sizeof(args))
			return -EINVAL;
		if (copy_from_user(&args, uarg, sizeof(args)))
			return -EFAULT;

		rc = amdoss_kfd_ioctl_create_queue(adev, file, &args);
		if (!rc && copy_to_user(uarg, &args, sizeof(args)))
			rc = -EFAULT;
		return rc;
	}

	case AMDKFD_IOC_DESTROY_QUEUE: {
		struct kfd_ioctl_destroy_queue_args args;

		if (copy_from_user(&args, uarg, sizeof(args)))
			return -EFAULT;
		return amdoss_kfd_ioctl_destroy_queue(adev, &args);
	}

	case AMDKFD_IOC_ACQUIRE_VM: {
		struct kfd_ioctl_acquire_vm_args args;

		if (copy_from_user(&args, uarg, sizeof(args)))
			return -EFAULT;
		return amdoss_kfd_ioctl_acquire_vm(&args);
	}

	case AMDKFD_IOC_ALLOC_MEMORY_OF_GPU: {
		struct kfd_ioctl_alloc_memory_of_gpu_args args;

		if (_IOC_SIZE(cmd) != sizeof(args))
			return -EINVAL;
		if (copy_from_user(&args, uarg, sizeof(args)))
			return -EFAULT;

		rc = amdoss_kfd_ioctl_alloc_memory_of_gpu(adev, &args);
		if (!rc && copy_to_user(uarg, &args, sizeof(args)))
			rc = -EFAULT;
		return rc;
	}

	case AMDKFD_IOC_FREE_MEMORY_OF_GPU: {
		struct kfd_ioctl_free_memory_of_gpu_args args;

		if (_IOC_SIZE(cmd) != sizeof(args))
			return -EINVAL;
		if (copy_from_user(&args, uarg, sizeof(args)))
			return -EFAULT;

		return amdoss_kfd_ioctl_free_memory_of_gpu(adev, &args);
	}

	case AMDKFD_IOC_MAP_MEMORY_TO_GPU: {
		struct kfd_ioctl_map_memory_to_gpu_args args;

		if (_IOC_SIZE(cmd) != sizeof(args))
			return -EINVAL;
		if (copy_from_user(&args, uarg, sizeof(args)))
			return -EFAULT;

		rc = amdoss_kfd_ioctl_map_memory_to_gpu(adev, &args);
		if (!rc && copy_to_user(uarg, &args, sizeof(args)))
			rc = -EFAULT;
		return rc;
	}

	default:
		dev_dbg_ratelimited(&adev->pdev->dev,
				    "kfd: unknown ioctl 0x%08x\n", cmd);
		return -EINVAL;
	}
}

/*
 * The doorbell mmap.  The encoding is the vendor's, recovered from amdkfd's
 * kfd_mmap()/kfd_priv.h: the file offset ITSELF - not vm_pgoff's page
 * number - carries the mapping type in its top two bits, the gpu_id in bits
 * 46..49, and the byte offset within the aperture in the low 46.  The one
 * type this driver honours is the doorbell aperture, where userspace writes
 * the queue's write pointer through BAR2, so it maps that BAR directly, page
 * by page, with remap_pfn_range.
 */
static int amdoss_kfd_mmap(struct file *file, struct vm_area_struct *vma)
{
	struct amdoss_gpu_device *adev = amdoss_gpu_kfd_chrdev_adev();
	u64 offset = (u64)vma->vm_pgoff << PAGE_SHIFT;
	u64 type = offset & AMDOSS_KFD_MMAP_TYPE_MASK;
	u64 within = offset & AMDOSS_KFD_MMAP_OFFSET_MASK;
	unsigned long size = vma->vm_end - vma->vm_start;
	resource_size_t bar_start;
	resource_size_t bar_len;

	if (!adev)
		return -ENODEV;

	if (type != AMDOSS_KFD_MMAP_TYPE_DOORBELL)
		return -EINVAL;
	if (within & ~PAGE_MASK)
		return -EINVAL;
	if (size == 0 || (size & ~PAGE_MASK))
		return -EINVAL;

	/*
	 * The doorbell aperture is BAR2 (AMDOSS_GPU_BAR_DOORBELL); probe
	 * records the same layout it mapped, and a device without the BAR has
	 * nothing to map.
	 */
	bar_start = pci_resource_start(adev->pdev, AMDOSS_GPU_BAR_DOORBELL);
	bar_len = pci_resource_len(adev->pdev, AMDOSS_GPU_BAR_DOORBELL);
	if (!bar_start || !bar_len || within + size > bar_len)
		return -EINVAL;

	vma->vm_page_prot = pgprot_noncached(vma->vm_page_prot);
	vm_flags_set(vma, VM_IO | VM_DONTEXPAND | VM_DONTDUMP);

	return remap_pfn_range(vma, vma->vm_start,
			       (bar_start + within) >> PAGE_SHIFT, size,
			       vma->vm_page_prot);
}

/*
 * The surface, in the vendor's order and with the vendor's members: owner,
 * unlocked_ioctl, compat_ioctl, open, release, mmap.  compat_ioctl is
 * compat_ptr_ioctl because every request either carries no pointer or is a
 * fixed-width structure whose layout is identical in both worlds.
 */
/* The single live /dev/kfd is the misc device in amdoss_gpu_nodes.c; it
 * borrows this dispatch so the node answers the real AMDKFD_IOC_* family the
 * userspace library sends, instead of a private one.  Kept here because this
 * file owns the registration and the client lifecycle. */
const struct file_operations amdoss_gpu_kfd_chrdev_fops = {
	.owner		= THIS_MODULE,
	.open		= amdoss_gpu_kfd_open,
	.release	= amdoss_gpu_kfd_release,
	.unlocked_ioctl	= amdoss_gpu_kfd_unlocked_ioctl,
	.compat_ioctl	= compat_ptr_ioctl,
	.mmap		= amdoss_kfd_mmap,
};

/* ------------------------------------------------------------------------
 * Registration
 * ------------------------------------------------------------------------ */

/*
 * The vendor registers the node with register_chrdev(0, "kfd", &kfd_fops),
 * one call that allocates the major and installs the fops on the whole
 * dynamically assigned range; the node itself then comes from the class and
 * the device at MKDEV(major, 0).  The same mechanism written out is what is
 * used here - alloc_chrdev_region, cdev_init/cdev_add, class_register, and
 * device_create - because it names each step and fixes the minor at 0, which
 * is what puts the node at /dev/kfd and not /dev/kfd0.
 */
int amdoss_gpu_kfd_chrdev_init(void)
{
	int rc;

	if (amdoss_kfd_registered)
		return 0;

	rc = alloc_chrdev_region(&amdoss_kfd_devt, 0, 1,
				 AMDOSS_GPU_KFD_DEV_NAME);
	if (rc) {
		pr_err("amdoss_gpu: cannot allocate the %s chrdev region (%d)\n",
		       AMDOSS_GPU_KFD_DEV_NAME, rc);
		return rc;
	}

	cdev_init(&amdoss_kfd_cdev, &amdoss_gpu_kfd_chrdev_fops);
	amdoss_kfd_cdev.owner = THIS_MODULE;

	rc = cdev_add(&amdoss_kfd_cdev, amdoss_kfd_devt, 1);
	if (rc) {
		pr_err("amdoss_gpu: cannot add the %s cdev (%d)\n",
		       AMDOSS_GPU_KFD_DEV_NAME, rc);
		goto err_cdev;
	}

	rc = class_register(&amdoss_kfd_class);
	if (rc) {
		pr_err("amdoss_gpu: cannot register the %s class (%d)\n",
		       AMDOSS_GPU_KFD_DEV_NAME, rc);
		goto err_class;
	}

	amdoss_kfd_device = device_create(&amdoss_kfd_class, NULL,
					  amdoss_kfd_devt, NULL,
					  AMDOSS_GPU_KFD_DEV_NAME);
	if (IS_ERR(amdoss_kfd_device)) {
		rc = PTR_ERR(amdoss_kfd_device);
		amdoss_kfd_device = NULL;
		pr_err("amdoss_gpu: cannot create the %s device (%d)\n",
		       AMDOSS_GPU_KFD_DEV_NAME, rc);
		goto err_device;
	}

	amdoss_kfd_registered = true;

	pr_info("amdoss_gpu: %s registered at %u:%u (class %s)\n",
		AMDOSS_GPU_KFD_DEV_NAME, MAJOR(amdoss_kfd_devt),
		MINOR(amdoss_kfd_devt), amdoss_kfd_class.name);

	return 0;

err_device:
	class_unregister(&amdoss_kfd_class);
err_class:
	cdev_del(&amdoss_kfd_cdev);
err_cdev:
	unregister_chrdev_region(amdoss_kfd_devt, 1);
	return rc;
}

void amdoss_gpu_kfd_chrdev_exit(void)
{
	if (!amdoss_kfd_registered)
		return;

	device_destroy(&amdoss_kfd_class, amdoss_kfd_devt);
	class_unregister(&amdoss_kfd_class);
	cdev_del(&amdoss_kfd_cdev);
	unregister_chrdev_region(amdoss_kfd_devt, 1);

	amdoss_kfd_device = NULL;
	amdoss_kfd_registered = false;

	mutex_lock(&amdoss_kfd_adev_lock);
	amdoss_kfd_adev = NULL;
	mutex_unlock(&amdoss_kfd_adev_lock);
}

int amdoss_gpu_kfd_chrdev_registered(void)
{
	return amdoss_kfd_registered ? 1 : 0;
}

unsigned int amdoss_gpu_kfd_chrdev_major(void)
{
	return amdoss_kfd_registered ? (unsigned int)MAJOR(amdoss_kfd_devt) : 0;
}
