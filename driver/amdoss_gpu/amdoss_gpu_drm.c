// SPDX-License-Identifier: MIT
/* amdoss_gpu_drm.c - the DRM render-node identity and ABI of the amdoss GPU
 * module (PLAN-driver.md Phase 3b).
 *
 * A DRM render node is /dev/dri/renderD<minor>, and the minor is
 * DRM_MINOR_RENDER + index with DRM_MINOR_RENDER == 128 upstream
 * (include/drm/drm_file.h).  Index 0 is therefore renderD128.  The identity
 * arithmetic and the ioctl argument validation below are plain functions of
 * their arguments: this file compiles into the host library amdoss_gpu_logic
 * against driver/amdoss_gpu/shim and is unit-tested without hardware, and it
 * compiles a second time into the kernel module by Kbuild.
 *
 * The real drm_dev_alloc()/file_operations registration is kernel-only and is
 * deliberately not part of this hardware-independent translation unit; any
 * such glue belongs inside #ifdef AMDOSS_GPU_KERNEL_BUILD, which only Kbuild
 * defines (see driver/amdoss_gpu/Kbuild).
 */
#include "amdoss_gpu_drm.h"

#include <linux/errno.h>
#include <linux/string.h>
#include <linux/types.h>

/*
 * Kernel-only half of the render node: the standard DRM character device and
 * the drm_driver that makes the DRM core allocate /dev/dri/renderD<128+index>.
 * The host library amdoss_gpu_logic builds this same file against the shim and
 * never sees this block.
 */
#ifdef AMDOSS_GPU_KERNEL_BUILD
#include <linux/device.h>
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/pci.h>
#include <drm/drm_device.h>
#include <drm/drm_drv.h>
#include <drm/drm_file.h>
#include <drm/drm_gem.h>
#include <drm/drm_ioctl.h>
#endif

/* The one render-node state this module owns.  amdoss_gpu_device carries only
 * the pointer (adev->drm); nothing outside this file dereferences it. */
static struct amdoss_gpu_drm amdoss_gpu_drm_state;

/* ---- ioctl command decoding (no _IOC dependence: identical on any host) ----
 * Linux encodes an ioctl as dir<<30 | size<<16 | type<<8 | nr. */
#define AMDOSS_DRM_IOC_NR(cmd)		((u32)(cmd) & 0xffU)
#define AMDOSS_DRM_IOC_TYPE(cmd)	(((u32)(cmd) >> 8) & 0xffU)
#define AMDOSS_DRM_IOC_SIZE(cmd)	(((u32)(cmd) >> 16) & 0x3fffU)

/* DRM core ioctls occupy the low half of the nr byte; driver ioctls run from
 * DRM_COMMAND_BASE (0x40) up to DRM_COMMAND_END (0xA0).  Both a driver ioctl
 * with no registered handler and a core nr past the table are -EINVAL, exactly
 * as drm_ioctl()'s err_i1 path answers. */
#define AMDOSS_GPU_DRM_CORE_IOCTL_COUNT	AMDOSS_GPU_DRM_CORE_IOCTL_BASE

u32 amdoss_gpu_drm_render_minor(int index)
{
	return (u32)(AMDOSS_GPU_DRM_RENDER_MINOR_BASE + index);
}

int amdoss_gpu_drm_validate_ioctl(u32 cmd, u32 arg_size)
{
	u32 nr, encoded;

	/* A command that is not even addressed to the DRM type is ENOTTY: the
	 * DRM layer never sees it. */
	if (AMDOSS_DRM_IOC_TYPE(cmd) != (u32)AMDOSS_GPU_DRM_IOCTL_BASE)
		return -ENOTTY;

	nr = AMDOSS_DRM_IOC_NR(cmd);
	if (nr >= AMDOSS_GPU_DRM_CORE_IOCTL_BASE &&
	    nr < AMDOSS_GPU_DRM_COMMAND_END) {
		/* Driver ioctl: this module registers no driver ioctls yet, so
		 * an index that resolves to nothing is EINVAL (err_i1). */
		return -EINVAL;
	}
	if (nr >= AMDOSS_GPU_DRM_CORE_IOCTL_COUNT)
		return -EINVAL;

	/* Size check: an argument of zero length, one past the page the DRM
	 * layer is willing to lock, or one that disagrees with the size the
	 * command itself encodes is EINVAL. */
	if (arg_size == 0 || arg_size > AMDOSS_GPU_DRM_IOCTL_MAX_ARG)
		return -EINVAL;

	encoded = AMDOSS_DRM_IOC_SIZE(cmd);
	if (encoded != arg_size)
		return -EINVAL;

	return 0;
}

int amdoss_gpu_drm_validate_version(u32 major, u32 minor, u32 patchlevel,
				    u32 arg_size)
{
	/* DRM_IOCTL_VERSION argues with a struct drm_version and nothing
	 * else. */
	if (arg_size != AMDOSS_GPU_DRM_VERSION_ARG_SIZE)
		return -EINVAL;

	/* drm_set_version() answers EINVAL for a major the driver does not
	 * speak; minor/patchlevel are informational and accepted. */
	if (major != AMDOSS_GPU_DRM_ABI_MAJOR)
		return -EINVAL;

	(void)minor;
	(void)patchlevel;
	return 0;
}

/* "renderD" + the decimal minor, written without a formatter so the same code
 * runs under the shim and the kernel. */
static void amdoss_gpu_drm_name(char *dst, u32 minor)
{
	static const char prefix[] = "renderD";
	u32 i, n = 0, digits = 0, tmp = minor;

	do {
		digits++;
		tmp /= 10;
	} while (tmp);

	for (i = 0; i < sizeof(prefix) - 1; i++)
		dst[n++] = prefix[i];
	for (i = digits; i > 0; i--) {
		u32 div = 1, d;

		for (d = 1; d < i; d++)
			div *= 10;
		dst[n++] = (char)('0' + (minor / div) % 10);
	}
	dst[n] = '\0';
}

int amdoss_gpu_drm_init(struct amdoss_gpu_device *adev)
{
	struct amdoss_gpu_drm *drm = &amdoss_gpu_drm_state;
	u32 minor;

	/* The module has no device to hang a render node on. */
	if (!adev)
		return -ENOMEM;

	/* A single GPU instance: render node index 0 => renderD128. */
	minor = amdoss_gpu_drm_render_minor(0);

	drm->initialized = true;
	drm->minor = minor;
	drm->abi_major = AMDOSS_GPU_DRM_ABI_MAJOR;
	drm->abi_minor = AMDOSS_GPU_DRM_ABI_MINOR;
	drm->abi_patchlevel = AMDOSS_GPU_DRM_ABI_PATCHLEVEL;
	amdoss_gpu_drm_name(drm->name, minor);

	adev->drm = drm;
	adev->render_minor = minor;

	return 0;
}

void amdoss_gpu_drm_fini(struct amdoss_gpu_device *adev)
{
	if (!adev)
		return;

	/* Safe on an already-fini device. */
	adev->drm = NULL;
	adev->render_minor = 0;
	amdoss_gpu_drm_state = (struct amdoss_gpu_drm){ 0 };
}

/* ---- kernel-only render-node registration ---- */
#ifdef AMDOSS_GPU_KERNEL_BUILD

/*
 * The identity this module publishes, in one place.  The DRM core allocates
 * render minors out of the render range: DRM_MINOR_RENDER is 2, so its ida
 * range is [64*2, 64*2+63] = [AMDOSS_GPU_DRM_RENDER_MINOR_BASE, 191], and the
 * module speaks ABI AMDOSS_GPU_DRM_ABI_MAJOR.MINOR.PATCHLEVEL.  The array has
 * external linkage so a checker can read these values back out of
 * amdoss_gpu.ko without hardware, and the drm_driver is filled from it so the
 * advertised version cannot drift from it.
 */
const u32 amdoss_gpu_drm_identity[4] = {
	AMDOSS_GPU_DRM_RENDER_MINOR_BASE,
	AMDOSS_GPU_DRM_ABI_MAJOR,
	AMDOSS_GPU_DRM_ABI_MINOR,
	AMDOSS_GPU_DRM_ABI_PATCHLEVEL,
};

/* The DRM device drm_dev_alloc() handed us; a single GPU instance, like
 * amdoss_gpu_drm_state. */
static struct drm_device *amdoss_gpu_drm_ddev;

/*
 * The render node is a plain DRM character device: drm_ioctl() answers
 * DRM_IOCTL_VERSION from the drm_driver version fields and rejects every
 * ioctl this driver does not implement, exactly as the shim-side validator
 * (amdoss_gpu_drm_validate_ioctl) models.
 */
static const struct file_operations amdoss_gpu_drm_fops = {
	.owner		= THIS_MODULE,
	.open		= drm_open,
	.release	= drm_release,
	.read		= drm_read,
	.poll		= drm_poll,
	.unlocked_ioctl	= drm_ioctl,
	.compat_ioctl	= drm_compat_ioctl,
	.mmap		= drm_gem_mmap,
	.llseek		= noop_llseek,
};

static struct drm_driver amdoss_gpu_drm_driver = {
	.driver_features	= DRIVER_RENDER,
	.fops			= &amdoss_gpu_drm_fops,
	.name			= "amdoss",
	.desc			= "AMD OSS GPU render node",
	/* major/minor/patchlevel are set from amdoss_gpu_drm_identity[] in
	 * amdoss_gpu_drm_register(), so the ABI has exactly one source. */
};

/*
 * Replace the minor amdoss_gpu_drm_init() predicted with the one the DRM core
 * actually allocated.  The core is authoritative: it owns the render range and
 * it is the core that names the node renderD<index> and creates the devtmpfs
 * entry.  AMDOSS_GPU_DRM_RENDER_MINOR_BASE names only the base of that range,
 * so on a clean system with a single GPU instance the two agree at 128 -- and
 * if a stale node pushed the core's index higher, the field a test reads
 * carries the core's number, not the prediction.
 */
static void amdoss_gpu_drm_adopt_core_minor(struct amdoss_gpu_device *adev,
					    struct drm_device *ddev)
{
	u32 index;

	if (ddev->render)
		index = (u32)ddev->render->index;
	else
		index = AMDOSS_GPU_DRM_RENDER_MINOR_BASE;

	adev->render_minor = index;
	if (adev->drm) {
		adev->drm->minor = index;
		amdoss_gpu_drm_name(adev->drm->name, index);
	}
}

int amdoss_gpu_drm_register(struct amdoss_gpu_device *adev)
{
	struct drm_device *ddev;
	int ret;

	if (!adev || !adev->pdev)
		return -EINVAL;
	if (amdoss_gpu_drm_ddev)
		return -EBUSY;

	/* Publish the shim-visible identity first, so a failure below leaves
	 * no half-written state behind. */
	ret = amdoss_gpu_drm_init(adev);
	if (ret)
		return ret;

	amdoss_gpu_drm_driver.major = amdoss_gpu_drm_identity[1];
	amdoss_gpu_drm_driver.minor = amdoss_gpu_drm_identity[2];
	amdoss_gpu_drm_driver.patchlevel = amdoss_gpu_drm_identity[3];

	ddev = drm_dev_alloc(&amdoss_gpu_drm_driver, &adev->pdev->dev);
	if (IS_ERR(ddev)) {
		ret = PTR_ERR(ddev);
		amdoss_gpu_drm_fini(adev);
		return ret;
	}

	/* drm_dev_register() allocates the render minor and creates the node. */
	ret = drm_dev_register(ddev, 0);
	if (ret) {
		drm_dev_put(ddev);
		amdoss_gpu_drm_fini(adev);
		return ret;
	}

	amdoss_gpu_drm_ddev = ddev;
	amdoss_gpu_drm_adopt_core_minor(adev, ddev);

	dev_info(&adev->pdev->dev, "amdoss: DRM node registered: /dev/dri/%s\n",
		 adev->drm->name);

	return 0;
}

void amdoss_gpu_drm_unregister(struct amdoss_gpu_device *adev)
{
	if (!adev || !amdoss_gpu_drm_ddev)
		return;

	dev_info(&adev->pdev->dev, "amdoss: DRM node released: /dev/dri/%s\n",
		 adev->drm ? adev->drm->name : "renderD?");

	drm_dev_unregister(amdoss_gpu_drm_ddev);
	drm_dev_put(amdoss_gpu_drm_ddev);
	amdoss_gpu_drm_ddev = NULL;

	amdoss_gpu_drm_fini(adev);
}

#endif /* AMDOSS_GPU_KERNEL_BUILD */
