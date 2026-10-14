/* SPDX-License-Identifier: MIT */
/* amdoss_gpu_drm.h - the DRM render-node state and ABI for the amdoss GPU
 * module (PLAN-driver.md Phase 3b).
 *
 * amdoss_gpu.h forward-declares struct amdoss_gpu_drm and the three entry
 * points amdoss_gpu_drm_render_minor()/init()/fini(); their definition lives
 * here, together with the pure ABI-validation helpers the drv-gpu-drm unit
 * test exercises.  Everything in this header is hardware-free: the render-node
 * identity and the ioctl argument checks are plain functions of their
 * arguments, which is why they can run without a GPU or a kernel.
 */
#ifndef _AMDOSS_GPU_DRM_H
#define _AMDOSS_GPU_DRM_H

#include "amdoss_gpu.h"

/* Upstream DRM numbers a render node as DRM_MINOR_RENDER + index, where
 * DRM_MINOR_RENDER is 128 (include/drm/drm_file.h: DRM_MINOR_PRIMARY = 0,
 * DRM_MINOR_CONTROL = 1, DRM_MINOR_RENDER = 2, with a 64-minor window per
 * type).  Index 0 is therefore the first render node, /dev/dri/renderD128. */
#define AMDOSS_GPU_DRM_RENDER_MINOR_BASE	128

/* The DRM ABI this module reports through DRM_IOCTL_VERSION: the struct
 * drm_version field ordering and size are what include/amdoss/uapi/drm.h
 * declares.  The uapi publishes no numeric version macros (KFD does; DRM
 * reports its version through the ioctl), so the module records the ABI as
 * major 1 / minor 0 and the test pins both the recorded values and the uapi
 * layout they travel in. */
#define AMDOSS_GPU_DRM_ABI_MAJOR		1
#define AMDOSS_GPU_DRM_ABI_MINOR		0
#define AMDOSS_GPU_DRM_ABI_PATCHLEVEL		0

/* sizeof(struct drm_version) as include/amdoss/uapi/drm.h declares it (three
 * ints, a pad, then three (size_t, pointer) pairs => 64 bytes on LP64). */
#define AMDOSS_GPU_DRM_VERSION_ARG_SIZE		64

/* The longest render-node name is "renderD" + a 10-digit minor. */
#define AMDOSS_GPU_DRM_NAME_LEN			32

/* DRM_IOCTL_BASE ('d'): the ioctl type every core DRM ioctl carries. */
#define AMDOSS_GPU_DRM_IOCTL_BASE		'd'

/* The core DRM ioctl space runs [0, DRM_COMMAND_BASE); driver ioctls run
 * [DRM_COMMAND_BASE, DRM_COMMAND_END) = [0x40, 0xA0).  Anything else is not a
 * DRM ioctl at all. */
#define AMDOSS_GPU_DRM_CORE_IOCTL_BASE		0x40
#define AMDOSS_GPU_DRM_COMMAND_END		0xA0

/* No sane DRM ioctl argument is larger than this (upstream locks arg pages
 * before it ever dispatches). */
#define AMDOSS_GPU_DRM_IOCTL_MAX_ARG		4096U

/* Per-device render-node state; amdoss_gpu_device only carries a pointer to it
 * and only amdoss_gpu_drm.c dereferences it. */
struct amdoss_gpu_drm {
	bool	initialized;
	u32	minor;			/* renderD<minor> */
	char	name[AMDOSS_GPU_DRM_NAME_LEN];
	u32	abi_major;
	u32	abi_minor;
	u32	abi_patchlevel;
};

/* ---- the three frozen entry points (declared in amdoss_gpu.h) ---- */
u32 amdoss_gpu_drm_render_minor(int index);
int amdoss_gpu_drm_init(struct amdoss_gpu_device *adev);
void amdoss_gpu_drm_fini(struct amdoss_gpu_device *adev);

/* ---- pure ABI-validation helpers ---- */

/* Validate a DRM ioctl call against the core ioctl space and the argument
 * size the caller passes for @cmd.  Mirrors drm_ioctl(): -ENOTTY for a
 * command whose type is not 'd', -EINVAL for a zero/oversized argument or a
 * size that disagrees with the command's own encoded _IOC_SIZE. */
int amdoss_gpu_drm_validate_ioctl(u32 cmd, u32 arg_size);

/* Validate a DRM_IOCTL_VERSION request: the argument must be exactly a
 * struct drm_version, and the requested ABI major must be the one this module
 * speaks.  Returns 0, -EINVAL. */
int amdoss_gpu_drm_validate_version(u32 major, u32 minor, u32 patchlevel,
				    u32 arg_size);

#endif /* _AMDOSS_GPU_DRM_H */
