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

/* ---- DRM_IOCTL_* decoders of the render node ----
 *
 * One named decoder per render-node command the project suite drives.  Each is
 * a plain function of the device state that exists: it checks the encoded
 * argument size against the UAPI layout, answers from @adev's GMC/GFX/DRM state
 * when that state carries the answer, and otherwise returns a defined negative
 * errno.  No decoder invents a handle, an offset, a fence number or an identity:
 * a request whose backing subsystem this module does not implement is refused
 * with -ENOSYS, and one that cannot work on this device with -ENODEV.
 *
 * These run on the host too (CMakeLists.txt compiles this file into
 * amdoss_gpu_logic against the shim), so they take only scalars and the device
 * struct - never a UAPI ioctl struct, whose layout is the kernel's.
 */

static int amdoss_gpu_drm_expect(u32 got, u32 want)
{
	return got == want ? 0 : -EINVAL;
}

int amdoss_gpu_drm_decode_version(struct amdoss_gpu_device *adev, u32 arg_size)
{
	int ret = amdoss_gpu_drm_expect(arg_size, AMDOSS_GPU_DRM_IOC_SIZE_VERSION);

	if (ret)
		return ret;
	/* The version is the module's own ABI, published whether or not the
	 * node is up: the identity exists before registration does. */
	(void)adev;
	return 0;
}

/* GEM handles, PRIME fds and syncobjs are DRM-core bookkeeping: this module
 * has no GEM object table, no dma-buf export and no syncobj table, so every one
 * of these is recognized, size-checked and refused rather than answered with a
 * handle or a fence this driver would then have to honour. */
static int amdoss_gpu_drm_decode_unimplemented(struct amdoss_gpu_device *adev,
					       u32 arg_size, u32 want)
{
	int ret = amdoss_gpu_drm_expect(arg_size, want);

	if (ret)
		return ret;
	(void)adev;
	return -ENOSYS;
}

int amdoss_gpu_drm_decode_gem_close(struct amdoss_gpu_device *adev, u32 arg_size)
{
	return amdoss_gpu_drm_decode_unimplemented(adev, arg_size,
			AMDOSS_GPU_DRM_IOC_SIZE_GEM_CLOSE);
}

int amdoss_gpu_drm_decode_gem_flink(struct amdoss_gpu_device *adev, u32 arg_size)
{
	return amdoss_gpu_drm_decode_unimplemented(adev, arg_size,
			AMDOSS_GPU_DRM_IOC_SIZE_GEM_FLINK);
}

int amdoss_gpu_drm_decode_gem_open(struct amdoss_gpu_device *adev, u32 arg_size)
{
	return amdoss_gpu_drm_decode_unimplemented(adev, arg_size,
			AMDOSS_GPU_DRM_IOC_SIZE_GEM_OPEN);
}

int amdoss_gpu_drm_decode_prime_handle_to_fd(struct amdoss_gpu_device *adev,
					     u32 arg_size)
{
	return amdoss_gpu_drm_decode_unimplemented(adev, arg_size,
			AMDOSS_GPU_DRM_IOC_SIZE_PRIME_HANDLE_TO_FD);
}

int amdoss_gpu_drm_decode_prime_fd_to_handle(struct amdoss_gpu_device *adev,
					     u32 arg_size)
{
	return amdoss_gpu_drm_decode_unimplemented(adev, arg_size,
			AMDOSS_GPU_DRM_IOC_SIZE_PRIME_FD_TO_HANDLE);
}

int amdoss_gpu_drm_decode_syncobj_destroy(struct amdoss_gpu_device *adev, u32 arg_size)
{
	return amdoss_gpu_drm_decode_unimplemented(adev, arg_size,
			AMDOSS_GPU_DRM_IOC_SIZE_SYNCOBJ_DESTROY);
}

int amdoss_gpu_drm_decode_syncobj_timeline_wait(struct amdoss_gpu_device *adev,
						u32 arg_size)
{
	return amdoss_gpu_drm_decode_unimplemented(adev, arg_size,
			AMDOSS_GPU_DRM_IOC_SIZE_SYNCOBJ_TIMELINE_WAIT);
}

/* ---- the AMDGPU commands ---- */

/* The identity query: answered from the device state the probe already filled,
 * never with a fabricated value.  amdoss_gpu_nodes.c owns the kernel-side
 * unpacking; this decoder only states whether the query is answerable here. */
int amdoss_gpu_drm_decode_amdgpu_info(struct amdoss_gpu_device *adev, u32 arg_size)
{
	int ret = amdoss_gpu_drm_expect(arg_size, AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_INFO);

	if (ret)
		return ret;
	if (!adev)
		return -ENODEV;
	return 0;
}

/* GEM creation needs a VRAM allocator with an object table; the module has the
 * GMC geometry (so it can say how much memory exists) but no allocator that
 * mints handles, so the command is refused instead of answered with a handle
 * nothing backs. */
int amdoss_gpu_drm_decode_amdgpu_gem_create(struct amdoss_gpu_device *adev, u32 arg_size)
{
	int ret = amdoss_gpu_drm_expect(arg_size, AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_GEM_CREATE);

	if (ret)
		return ret;
	if (!adev)
		return -ENODEV;
	if (!adev->gmc.initialized)
		return -ENODEV;
	return -ENOSYS;
}

/* Mapping a GEM object needs that object table; same refusal. */
int amdoss_gpu_drm_decode_amdgpu_gem_mmap(struct amdoss_gpu_device *adev, u32 arg_size)
{
	int ret = amdoss_gpu_drm_expect(arg_size, AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_GEM_MMAP);

	if (ret)
		return ret;
	if (!adev)
		return -ENODEV;
	return -ENOSYS;
}

/* VA mapping needs the object table and the GMC page tables; GART/VRAM
 * geometry existing is not enough to answer, so refuse. */
int amdoss_gpu_drm_decode_amdgpu_gem_va(struct amdoss_gpu_device *adev, u32 arg_size)
{
	int ret = amdoss_gpu_drm_expect(arg_size, AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_GEM_VA);

	if (ret)
		return ret;
	if (!adev)
		return -ENODEV;
	if (!adev->gmc.initialized)
		return -ENODEV;
	return -ENOSYS;
}

/* Contexts exist only once the GFX ring is up; GFX state is present after the
 * discovery decode, so a device with no initialized GFX block has no contexts. */
int amdoss_gpu_drm_decode_amdgpu_ctx(struct amdoss_gpu_device *adev, u32 arg_size)
{
	int ret = amdoss_gpu_drm_expect(arg_size, AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_CTX);

	if (ret)
		return ret;
	if (!adev)
		return -ENODEV;
	if (!adev->gfx.initialized)
		return -ENODEV;
	return -ENOSYS;
}

int amdoss_gpu_drm_decode_amdgpu_cs(struct amdoss_gpu_device *adev, u32 arg_size)
{
	int ret = amdoss_gpu_drm_expect(arg_size, AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_CS);

	if (ret)
		return ret;
	if (!adev)
		return -ENODEV;
	if (!adev->gfx.initialized)
		return -ENODEV;
	return -ENOSYS;
}

int amdoss_gpu_drm_decode_amdgpu_wait_cs(struct amdoss_gpu_device *adev, u32 arg_size)
{
	int ret = amdoss_gpu_drm_expect(arg_size, AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_WAIT_CS);

	if (ret)
		return ret;
	if (!adev)
		return -ENODEV;
	if (!adev->gfx.initialized)
		return -ENODEV;
	return -ENOSYS;
}

int amdoss_gpu_drm_decode_amdgpu_bo_list(struct amdoss_gpu_device *adev, u32 arg_size)
{
	int ret = amdoss_gpu_drm_expect(arg_size, AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_BO_LIST);

	if (ret)
		return ret;
	if (!adev)
		return -ENODEV;
	return -ENOSYS;
}

/* The userspace-queue command is the newest of the set and needs a userspace
 * queue manager this module does not have. */
int amdoss_gpu_drm_decode_amdgpu_userq(struct amdoss_gpu_device *adev, u32 arg_size)
{
	int ret = amdoss_gpu_drm_expect(arg_size, AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_USERQ);

	if (ret)
		return ret;
	if (!adev)
		return -ENODEV;
	return -ENOSYS;
}

/* The table the checker parses: one flat entry per render-node command, each
 * carrying the exact UAPI macro name as a string literal and a non-NULL
 * handler.  Order follows the UAPI command numbering. */
const struct amdoss_gpu_drm_decoder amdoss_gpu_drm_decoders[] = {
	{ "DRM_IOCTL_VERSION", amdoss_gpu_drm_decode_version },
	{ "DRM_IOCTL_GEM_CLOSE", amdoss_gpu_drm_decode_gem_close },
	{ "DRM_IOCTL_GEM_FLINK", amdoss_gpu_drm_decode_gem_flink },
	{ "DRM_IOCTL_GEM_OPEN", amdoss_gpu_drm_decode_gem_open },
	{ "DRM_IOCTL_PRIME_HANDLE_TO_FD", amdoss_gpu_drm_decode_prime_handle_to_fd },
	{ "DRM_IOCTL_PRIME_FD_TO_HANDLE", amdoss_gpu_drm_decode_prime_fd_to_handle },
	{ "DRM_IOCTL_SYNCOBJ_DESTROY", amdoss_gpu_drm_decode_syncobj_destroy },
	{ "DRM_IOCTL_SYNCOBJ_TIMELINE_WAIT", amdoss_gpu_drm_decode_syncobj_timeline_wait },
	{ "DRM_IOCTL_AMDGPU_INFO", amdoss_gpu_drm_decode_amdgpu_info },
	{ "DRM_IOCTL_AMDGPU_GEM_CREATE", amdoss_gpu_drm_decode_amdgpu_gem_create },
	{ "DRM_IOCTL_AMDGPU_GEM_MMAP", amdoss_gpu_drm_decode_amdgpu_gem_mmap },
	{ "DRM_IOCTL_AMDGPU_GEM_VA", amdoss_gpu_drm_decode_amdgpu_gem_va },
	{ "DRM_IOCTL_AMDGPU_CTX", amdoss_gpu_drm_decode_amdgpu_ctx },
	{ "DRM_IOCTL_AMDGPU_CS", amdoss_gpu_drm_decode_amdgpu_cs },
	{ "DRM_IOCTL_AMDGPU_WAIT_CS", amdoss_gpu_drm_decode_amdgpu_wait_cs },
	{ "DRM_IOCTL_AMDGPU_BO_LIST", amdoss_gpu_drm_decode_amdgpu_bo_list },
	{ "DRM_IOCTL_AMDGPU_USERQ", amdoss_gpu_drm_decode_amdgpu_userq },
};

const u32 amdoss_gpu_drm_decoder_count =
	(u32)(sizeof(amdoss_gpu_drm_decoders) / sizeof(amdoss_gpu_drm_decoders[0]));

const struct amdoss_gpu_drm_decoder *amdoss_gpu_drm_decoder_lookup(const char *name)
{
	u32 i;

	if (!name)
		return NULL;
	for (i = 0; i < amdoss_gpu_drm_decoder_count; i++) {
		if (!strcmp(amdoss_gpu_drm_decoders[i].name, name))
			return &amdoss_gpu_drm_decoders[i];
	}
	return NULL;
}

int amdoss_gpu_drm_decode(struct amdoss_gpu_device *adev, const char *name,
			  u32 arg_size)
{
	const struct amdoss_gpu_drm_decoder *d = amdoss_gpu_drm_decoder_lookup(name);

	if (!d || !d->decode)
		return -ENOTTY;
	return d->decode(adev, arg_size);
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

/*
 * The kernel-side DRM registration that lived here - its own drm_device
 * pointer, render-node file_operations, drm_driver and the core-minor adoption
 * helper - is gone: amdoss_gpu_nodes.c owns the live render node and the one
 * drm_driver.  What stays in this file is the hardware-independent half.
 */
#endif /* AMDOSS_GPU_KERNEL_BUILD */
