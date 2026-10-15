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

#include <linux/module.h>
#include <linux/errno.h>
#include <linux/err.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/device.h>
#include <drm/drm_drv.h>
#include <drm/drm_file.h>
#include <drm/drm_ioctl.h>

/* amdoss_gpu_drm_validate_version() lives in the hardware-independent unit and
 * is what tests/drv-gpu-drm.c pins; the ioctl path only unpacks the argument
 * and hands it over, so the ABI check has one home. */
static int amdoss_gpu_kfd_open(struct inode *inode, struct file *filp)
{
	return 0;
}

static int amdoss_gpu_kfd_release(struct inode *inode, struct file *filp)
{
	return 0;
}

/* The one ioctl this node must answer for PLAN-driver.md Phase 3 acceptance
 * ("gpu-kfd-scratch" and the version query): DRM_IOCTL_VERSION. */
static long amdoss_gpu_kfd_ioctl(struct file *filp, unsigned int cmd,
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

	return -ENOTTY;
}

static const struct file_operations amdoss_gpu_kfd_fops = {
	.owner		= THIS_MODULE,
	.unlocked_ioctl	= amdoss_gpu_kfd_ioctl,
	.compat_ioctl	= drm_compat_ioctl,
	.open		= amdoss_gpu_kfd_open,
	.release	= amdoss_gpu_kfd_release,
	.llseek		= noop_llseek,
};

static struct miscdevice amdoss_gpu_kfd_misc = {
	.minor		= MISC_DYNAMIC_MINOR,
	.name		= "kfd",
	.fops		= &amdoss_gpu_kfd_fops,
	.mode		= 0666,
};

/* ---- DRM render node ---- */

/* A render-node-only driver: DRIVER_RENDER makes drm_dev_register() allocate a
 * render minor, and DRIVER_GEM is required by the kernel's drm_dev_alloc()
 * check.  No modeset (this module owns no display) and no compute-accel
 * (that is the NPU's amdxdna). */
static const struct file_operations amdoss_gpu_drm_fops = {
	.owner		= THIS_MODULE,
	.open		= drm_open,
	.release	= drm_release,
	.unlocked_ioctl	= drm_ioctl,
	.compat_ioctl	= drm_compat_ioctl,
	.poll		= drm_poll,
	.read		= drm_read,
	.llseek		= noop_llseek,
};

static struct drm_driver amdoss_gpu_drm_driver = {
	.driver_features	= DRIVER_GEM | DRIVER_RENDER,
	.name			= "amdoss_gpu",
	.desc			= "amdoss GPU replacement driver (PLAN-driver.md)",
	.major			= AMDOSS_GPU_DRM_ABI_MAJOR,
	.minor			= AMDOSS_GPU_DRM_ABI_MINOR,
	.patchlevel		= AMDOSS_GPU_DRM_ABI_PATCHLEVEL,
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
