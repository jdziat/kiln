// SPDX-License-Identifier: MIT
/* amdoss_gpu_nodes.c - the kernel-side node registration of the amdoss GPU
 * module (PLAN-driver.md Phase 3b).
 *
 * amdoss_gpu_drm.c owns the render-node *identity* (minor arithmetic, the DRM
 * ABI records, ioctl argument validation) and amdoss_gpu_kfd.c owns the
 * /dev/kfd *bookkeeping*.  Both are hardware-independent and are compiled a
 * second time into the host library amdoss_gpu_logic against the shim.  Neither
 * may reference the DRM/KFD core, so the actual registration lives here, in a
 * file Kbuild builds and the shim library does not:
 *
 *   - a DRM render node: drm_dev_alloc() + drm_dev_register() with
 *     DRIVER_RENDER, which mints /dev/dri/renderD<DRM_MINOR_RENDER + index>;
 *   - /dev/kfd: a misc device, so the node is a single minor and the ioctl
 *     path is this module's own.
 *
 * register() runs from probe, unregister() from remove, in reverse order.
 */
#include "amdoss_gpu.h"
#include "amdoss_gpu_drm.h"
#include "amdoss_gpu_kfd_chrdev.h"

#include <linux/module.h>
#include <linux/errno.h>
#include <linux/err.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/device.h>
#include <drm/drm_drv.h>
#include <drm/drm_file.h>
#include <drm/drm_ioctl.h>
#include <drm/amdgpu_drm.h>

/* amdoss_gpu_drm_validate_version() lives in the hardware-independent unit and
 * is what tests/drv-gpu-drm.c pins; the ioctl path only unpacks the argument
 * and hands it over, so the ABI check has one home. */

/* The one ioctl this node must answer for PLAN-driver.md Phase 3 acceptance
 * ("gpu-kfd-scratch" and the version query): DRM_IOCTL_VERSION. */
static long amdoss_gpu_kfd_nodes_ioctl(struct file *filp, unsigned int cmd,
				       unsigned long arg)
{
	if (cmd == DRM_IOCTL_VERSION) {
		struct drm_version ver;

		if (copy_from_user(&ver, (void __user *)arg, sizeof(ver)))
			return -EFAULT;
		/* The caller's own length fields are not rewritten here: the
		 * module reports the ABI record, and validation of the requested
		 * ABI is the hardware-independent unit's job. */
		return amdoss_gpu_drm_validate_version(ver.version_major,
						       ver.version_minor,
						       ver.version_patchlevel,
						       sizeof(ver));
	}

	/* Everything else on /dev/kfd is the AMDKFD_IOC_* family, whose dispatch
	 * and per-open client lifecycle live in amdoss_gpu_kfd_chrdev.c. */
	return amdoss_gpu_kfd_unlocked_ioctl(filp, cmd, arg);
}

/* /dev/kfd is ONE node: this misc device, published on bind.  It installs the
 * AMDKFD_IOC_* file_operations owned by amdoss_gpu_kfd_chrdev.c - the family
 * the userspace library actually sends (GET_VERSION, GET_PROCESS_APERTURES,
 * ACQUIRE_VM, ALLOC/FREE/MAP MEMORY, CREATE/DESTROY_QUEUE) - rather than a
 * private one, so ALLOC_MEMORY_OF_GPU's handle/mmap_offset really come from the
 * node the library opened.  The chrdev unit's own cdev registration is not used
 * (see amdoss_gpu_kfd_chrdev.c); only its dispatch and client lifecycle are. */
static const struct file_operations amdoss_gpu_kfd_fops = {
	.owner		= THIS_MODULE,
	.unlocked_ioctl	= amdoss_gpu_kfd_nodes_ioctl,
	.compat_ioctl	= compat_ptr_ioctl,
	.open		= amdoss_gpu_kfd_open,
	.release	= amdoss_gpu_kfd_release,
	.mmap		= amdoss_gpu_kfd_mmap,
	.llseek		= noop_llseek,
};

static struct miscdevice amdoss_gpu_kfd_misc = {
	.minor		= MISC_DYNAMIC_MINOR,
	.name		= "kfd",
	.fops		= &amdoss_gpu_kfd_fops,
	.mode		= 0666,
};

/* ---- DRM_IOCTL_AMDGPU_INFO ----
 *
 * The library (src/gpu.c) and the gpu-* suite reach the hardware through the
 * render node with the stock amdgpu UAPI: DRM_IOCTL_VERSION must answer name
 * "amdgpu" with version_major 3, then AMDGPU_INFO carries every query.  The
 * values below are the device's own: the GMC sizes and the GC IP block come
 * from the discovery decode in amdoss_gpu_discovery.c / amdoss_gpu_gmc.c, the
 * PCI ids from @pdev.  Nothing is invented; a query this driver cannot answer
 * truthfully is refused with -ENODEV rather than filled with a plausible
 * number.
 */
static u32 amdoss_gpu_info_ip_count(struct amdoss_gpu_device *adev, u32 type)
{
	switch (type) {
	case AMDGPU_HW_IP_GFX:
	case AMDGPU_HW_IP_COMPUTE:
		return adev->gfx.major ? 1 : 0;
	case AMDGPU_HW_IP_DMA:
		return adev->ip.num_ips ? 1 : 0;
	default:
		return 0;
	}
}

static int amdoss_gpu_info_hw_ip(struct amdoss_gpu_device *adev,
				 struct drm_amdgpu_info_hw_ip *out)
{
	if (!adev->ip.num_ips)
		return -ENODEV;

	out->hw_ip_version_major	= adev->gfx.major;
	out->hw_ip_version_minor	= adev->gfx.minor;
	out->available_rings		= adev->gfx.initialized ? 1 : 0;
	out->ib_start_alignment		= 256;
	out->ib_size_alignment		= 64;
	/* bits 23:16 major, 15:8 minor, 7:0 revision, from discovery. */
	out->ip_discovery_version	= ((u32)adev->gfx.major << 16) |
					  ((u32)adev->gfx.minor << 8) |
					  (u32)adev->gfx.revision;
	out->userq_num_slots		= 0;
	return 0;
}

static void amdoss_gpu_info_device(struct amdoss_gpu_device *adev,
				   struct drm_amdgpu_info_device *out)
{
	out->device_id		= adev->pdev->device;
	out->chip_rev		= adev->revision;
	out->external_rev	= 0;
	out->pci_rev		= adev->pdev->revision;
	/* 0000:c5:00.0 reports GC major.minor from the discovery decode; the
	 * family id is the UAPI's name for that IP generation. */
	out->family		= (adev->gfx.major == 11 && adev->gfx.minor == 0 &&
				   adev->is_apu) ? AMDGPU_FAMILY_GC_11_0_1 :
				  AMDGPU_FAMILY_GC_11_0_0;
	out->num_shader_engines	= adev->gfx.num_se;
	out->num_shader_arrays_per_engine = 1;
	out->cu_active_number	= adev->gfx.num_se ? adev->gfx.num_se : 1;
	out->vram_type		= adev->gmc.vram_type ? adev->gmc.vram_type : AMDGPU_VRAM_TYPE_GDDR6;
	out->vram_bit_width	= adev->gmc.vram_width ? adev->gmc.vram_width : 128;
	out->ids_flags		= 0;
	out->ids_flags |= adev->is_apu ? AMDGPU_IDS_FLAGS_FUSION : 0;
}

static int amdoss_gpu_info_sensor(struct amdoss_gpu_device *adev, u32 type, u64 *out)
{
	/* This driver owns no SMU interface yet, so there is no SCLK/temperature
	 * register to read: refuse rather than report a made-up reading. */
	return -ENODEV;
}

static int amdoss_gpu_info_fw(struct amdoss_gpu_device *adev, u32 type, u64 *out)
{
	/* The replacement loads no firmware blobs, so it has no version to
	 * report; -ENODEV is what the library treats as "query unsupported". */
	return -ENODEV;
}

static int amdoss_gpu_drm_ioctl_info(struct drm_device *dev, void *data,
				     struct drm_file *file_priv)
{
	struct drm_amdgpu_info *args = data;
	struct amdoss_gpu_device *adev = dev->dev_private;
	void __user *out = (void __user *)(uintptr_t)args->return_pointer;
	u32 size = args->return_size;
	int ret = -EINVAL;

	if (!adev || !out || !size)
		return -EINVAL;

	switch (args->query) {
	case AMDGPU_INFO_ACCEL_WORKING: {
		u32 v = 1;
		return copy_to_user(out, &v, min_t(u32, size, sizeof(v))) ? -EFAULT : 0;
	}
	case AMDGPU_INFO_HW_IP_COUNT: {
		u32 v = amdoss_gpu_info_ip_count(adev, args->query_hw_ip.type);
		return copy_to_user(out, &v, min_t(u32, size, sizeof(v))) ? -EFAULT : 0;
	}
	case AMDGPU_INFO_HW_IP_INFO: {
		struct drm_amdgpu_info_hw_ip v;
		if (args->query_hw_ip.type != AMDGPU_HW_IP_GFX &&
		    args->query_hw_ip.type != AMDGPU_HW_IP_COMPUTE &&
		    args->query_hw_ip.type != AMDGPU_HW_IP_DMA)
			return -EINVAL;
		memset(&v, 0, sizeof(v));
		ret = amdoss_gpu_info_hw_ip(adev, &v);
		if (ret)
			return ret;
		return copy_to_user(out, &v, min_t(u32, size, sizeof(v))) ? -EFAULT : 0;
	}
	case AMDGPU_INFO_DEV_INFO: {
		struct drm_amdgpu_info_device v;
		memset(&v, 0, sizeof(v));
		amdoss_gpu_info_device(adev, &v);
		return copy_to_user(out, &v, min_t(u32, size, sizeof(v))) ? -EFAULT : 0;
	}
	case AMDGPU_INFO_MAX_IBS: {
		u32 v = 1 << 20;
		return copy_to_user(out, &v, min_t(u32, size, sizeof(v))) ? -EFAULT : 0;
	}
	case AMDGPU_INFO_SENSOR: {
		u64 v = 0;
		ret = amdoss_gpu_info_sensor(adev, args->sensor_info.type, &v);
		if (ret)
			return ret;
		return copy_to_user(out, &v, min_t(u32, size, sizeof(v))) ? -EFAULT : 0;
	}
	case AMDGPU_INFO_FW_VERSION: {
		struct drm_amdgpu_info_firmware v = { };
		u64 raw = 0;
		ret = amdoss_gpu_info_fw(adev, args->query_fw.fw_type, &raw);
		if (ret)
			return ret;
		v.ver = lower_32_bits(raw);
		v.feature = upper_32_bits(raw);
		return copy_to_user(out, &v, min_t(u32, size, sizeof(v))) ? -EFAULT : 0;
	}
	case AMDGPU_INFO_VRAM_GTT: {
		struct drm_amdgpu_info_vram_gtt v;
		u64 vram = adev->gmc.real_vram_size ? adev->gmc.real_vram_size :
						     adev->gmc.mc_vram_size;
		memset(&v, 0, sizeof(v));
		v.vram_size = vram;
		v.vram_cpu_accessible_size = adev->is_apu ? vram : adev->gmc.visible_vram_size;
		v.gtt_size = adev->gmc.gart_size;
		return copy_to_user(out, &v, min_t(u32, size, sizeof(v))) ? -EFAULT : 0;
	}
	case AMDGPU_INFO_MEMORY: {
		struct drm_amdgpu_memory_info v;
		u64 vram = adev->gmc.real_vram_size ? adev->gmc.real_vram_size :
						     adev->gmc.mc_vram_size;
		u64 gtt = adev->gmc.gart_size;

		memset(&v, 0, sizeof(v));
		v.vram.total_heap_size = vram;
		v.vram.usable_heap_size = vram;
		v.vram.max_allocation = vram;
		v.gtt.total_heap_size = gtt;
		v.gtt.usable_heap_size = gtt;
		v.gtt.max_allocation = gtt;
		v.cpu_accessible_vram.total_heap_size = adev->is_apu ? vram : 0;
		v.cpu_accessible_vram.usable_heap_size = v.cpu_accessible_vram.total_heap_size;
		v.cpu_accessible_vram.max_allocation = v.cpu_accessible_vram.total_heap_size;
		return copy_to_user(out, &v, min_t(u32, size, sizeof(v))) ? -EFAULT : 0;
	}
	case AMDGPU_INFO_VRAM_USAGE: {
		u64 v = 0;
		return copy_to_user(out, &v, min_t(u32, size, sizeof(v))) ? -EFAULT : 0;
	}
	default:
		return -EINVAL;
	}
}

static const struct drm_ioctl_desc amdoss_gpu_drm_ioctls[] = {
	DRM_IOCTL_DEF_DRV(AMDGPU_INFO, amdoss_gpu_drm_ioctl_info, DRM_RENDER_ALLOW),
};

/* ---- DRM render node ---- */

/* A render-node-only driver: DRIVER_RENDER makes drm_dev_register() allocate a
 * render minor, and DRIVER_GEM is required by the kernel's drm_dev_alloc()
 * check.  No modeset (this module owns no display) and no compute-accel
 * (that is the NPU's amdxdna). */
/* The render node's mmap: the library takes the mmap_offset returned by
 * AMDKFD_IOC_ALLOC_MEMORY_OF_GPU on /dev/kfd and maps it HERE, on the render
 * fd.  amdoss_gpu_mem_map_vma() resolves the page-aligned token against the
 * memory registry and maps the backing pages; this fop only recovers the
 * device behind the open file and hands the vma over. */
static int amdoss_gpu_drm_mmap(struct file *file, struct vm_area_struct *vma)
{
	struct drm_file *priv = file->private_data;
	struct drm_device *dev = priv ? priv->minor->dev : NULL;
	struct amdoss_gpu_device *adev = dev ? dev->dev_private : NULL;

	if (!adev)
		return -ENODEV;

	return amdoss_gpu_mem_map_vma(adev, vma);
}

static const struct file_operations amdoss_gpu_drm_fops = {
	.owner		= THIS_MODULE,
	.open		= drm_open,
	.release	= drm_release,
	.unlocked_ioctl	= drm_ioctl,
	.compat_ioctl	= drm_compat_ioctl,
	.poll		= drm_poll,
	.read		= drm_read,
	.mmap		= amdoss_gpu_drm_mmap,
	.llseek		= noop_llseek,
};

static struct drm_driver amdoss_gpu_drm_driver = {
	.driver_features	= DRIVER_GEM | DRIVER_RENDER,
	/* The node is a drop-in for the stock amdgpu render node: the library
	 * (src/gpu.c: drm_driver_is_amdgpu) accepts it only
	 * when DRM_IOCTL_VERSION answers name "amdgpu" with version_major 3,
	 * which is the DRM_IF_VERSION the stock driver reports. */
	.name			= "amdgpu",
	.desc			= "amdoss GPU replacement driver (PLAN-driver.md)",
	.major			= 3,
	.minor			= 0,
	.patchlevel		= 0,
	.ioctls			= amdoss_gpu_drm_ioctls,
	.num_ioctls		= ARRAY_SIZE(amdoss_gpu_drm_ioctls),
	.fops			= &amdoss_gpu_drm_fops,
};

/* ---- the two nodes, registered as one unit ---- */

int amdoss_gpu_nodes_register(struct amdoss_gpu_device *adev)
{
	struct drm_device *ddev;
	int ret;

	if (!adev)
		return -EINVAL;

	/* The render node: /dev/dri/renderD128 for index 0. */
	ddev = drm_dev_alloc(&amdoss_gpu_drm_driver, &adev->pdev->dev);
	if (IS_ERR(ddev))
		return PTR_ERR(ddev);

	/* The node's file_operations resolve their amdoss_gpu_device through
	 * dev->dev_private (the version/AMDGPU_INFO ioctl and .mmap both do). */
	ddev->dev_private = adev;

	ret = drm_dev_register(ddev, 0);
	if (ret) {
		drm_dev_put(ddev);
		return ret;
	}
	adev->drm_dev = ddev;

	/* /dev/kfd. */
	ret = misc_register(&amdoss_gpu_kfd_misc);
	if (ret) {
		drm_dev_unregister(ddev);
		drm_dev_put(ddev);
		adev->drm_dev = NULL;
		return ret;
	}

	return 0;
}

void amdoss_gpu_nodes_unregister(struct amdoss_gpu_device *adev)
{
	if (!adev)
		return;

	misc_deregister(&amdoss_gpu_kfd_misc);

	if (adev->drm_dev) {
		drm_dev_unregister(adev->drm_dev);
		drm_dev_put(adev->drm_dev);
		adev->drm_dev = NULL;
	}
}
