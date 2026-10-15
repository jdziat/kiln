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


/* ---- DRM_IOCTL_* decoders of the amdoss render node ----
 *
 * One named decoder per render-node DRM_IOCTL_* the project suite drives
 * (tests/, tools/, src/).  A decoder answers from device state that exists, or
 * with a defined negative errno when the request needs a subsystem this module
 * does not implement; it never fabricates a handle, offset, fence or identity.
 *
 * The sizes below are the encoded _IOC_SIZE of each command, read from the
 * project UAPI (include/amdoss/uapi/drm.h, include/amdoss/uapi/amdgpu_drm.h),
 * not re-typed from the kernel: a layout change there moves these.
 */
#define AMDOSS_GPU_DRM_IOC_SIZE_VERSION			64U /* struct drm_version */
#define AMDOSS_GPU_DRM_IOC_SIZE_GEM_CLOSE		8U  /* struct drm_gem_close */
#define AMDOSS_GPU_DRM_IOC_SIZE_GEM_FLINK		8U  /* struct drm_gem_flink */
#define AMDOSS_GPU_DRM_IOC_SIZE_GEM_OPEN		16U /* struct drm_gem_open */
#define AMDOSS_GPU_DRM_IOC_SIZE_PRIME_HANDLE_TO_FD	12U /* struct drm_prime_handle */
#define AMDOSS_GPU_DRM_IOC_SIZE_PRIME_FD_TO_HANDLE	12U /* struct drm_prime_handle */
#define AMDOSS_GPU_DRM_IOC_SIZE_SYNCOBJ_DESTROY	8U  /* struct drm_syncobj_destroy */
#define AMDOSS_GPU_DRM_IOC_SIZE_SYNCOBJ_TIMELINE_WAIT	48U /* struct drm_syncobj_timeline_wait */
#define AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_INFO		32U /* struct drm_amdgpu_info */
#define AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_GEM_CREATE	32U /* union drm_amdgpu_gem_create */
#define AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_GEM_MMAP	8U  /* union drm_amdgpu_gem_mmap */
#define AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_GEM_VA		64U /* struct drm_amdgpu_gem_va */
#define AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_CTX		16U /* union drm_amdgpu_ctx */
#define AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_CS		24U /* union drm_amdgpu_cs */
#define AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_WAIT_CS		32U /* union drm_amdgpu_wait_cs */
#define AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_BO_LIST		24U /* union drm_amdgpu_bo_list */
#define AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_USERQ		72U /* union drm_amdgpu_userq */

/* How many render-node commands carry a decoder.  tools/check-drv-gpu-drm-ioctls.sh
 * re-measures the command set from the tree and compares it against the table
 * apiece, so this is a compile-time sanity constant, not the proof. */
#define AMDOSS_GPU_DRM_DECODER_COUNT			17U

struct amdoss_gpu_device;

/* A decoder returns 0 when the request is answerable from this device's state,
 * or a defined negative errno: -EINVAL for an argument size that disagrees with
 * the command, -ENODEV when the render node is not registered, -ENOSYS when the
 * command is recognized but the subsystem it drives is absent. */
typedef int (*amdoss_gpu_drm_decoder_fn)(struct amdoss_gpu_device *adev,
					 u32 arg_size);

struct amdoss_gpu_drm_decoder {
	const char			*name;	/* the UAPI DRM_IOCTL_* name */
	amdoss_gpu_drm_decoder_fn	decode;
};

/* The one table every render-node command is looked up in.  Its entries carry
 * the exact UAPI macro name as a string literal, which is what
 * tools/check-drv-gpu-drm-ioctls.sh parses. */
extern const struct amdoss_gpu_drm_decoder amdoss_gpu_drm_decoders[];
extern const u32 amdoss_gpu_drm_decoder_count;

/* One decoder per render-node DRM_IOCTL_*. */
int amdoss_gpu_drm_decode_version(struct amdoss_gpu_device *adev, u32 arg_size);
int amdoss_gpu_drm_decode_gem_close(struct amdoss_gpu_device *adev, u32 arg_size);
int amdoss_gpu_drm_decode_gem_flink(struct amdoss_gpu_device *adev, u32 arg_size);
int amdoss_gpu_drm_decode_gem_open(struct amdoss_gpu_device *adev, u32 arg_size);
int amdoss_gpu_drm_decode_prime_handle_to_fd(struct amdoss_gpu_device *adev, u32 arg_size);
int amdoss_gpu_drm_decode_prime_fd_to_handle(struct amdoss_gpu_device *adev, u32 arg_size);
int amdoss_gpu_drm_decode_syncobj_destroy(struct amdoss_gpu_device *adev, u32 arg_size);
int amdoss_gpu_drm_decode_syncobj_timeline_wait(struct amdoss_gpu_device *adev, u32 arg_size);
int amdoss_gpu_drm_decode_amdgpu_info(struct amdoss_gpu_device *adev, u32 arg_size);
int amdoss_gpu_drm_decode_amdgpu_gem_create(struct amdoss_gpu_device *adev, u32 arg_size);
int amdoss_gpu_drm_decode_amdgpu_gem_mmap(struct amdoss_gpu_device *adev, u32 arg_size);
int amdoss_gpu_drm_decode_amdgpu_gem_va(struct amdoss_gpu_device *adev, u32 arg_size);
int amdoss_gpu_drm_decode_amdgpu_ctx(struct amdoss_gpu_device *adev, u32 arg_size);
int amdoss_gpu_drm_decode_amdgpu_cs(struct amdoss_gpu_device *adev, u32 arg_size);
int amdoss_gpu_drm_decode_amdgpu_wait_cs(struct amdoss_gpu_device *adev, u32 arg_size);
int amdoss_gpu_drm_decode_amdgpu_bo_list(struct amdoss_gpu_device *adev, u32 arg_size);
int amdoss_gpu_drm_decode_amdgpu_userq(struct amdoss_gpu_device *adev, u32 arg_size);

/* Look one up by its UAPI name, or NULL when this node does not decode it. */
const struct amdoss_gpu_drm_decoder *amdoss_gpu_drm_decoder_lookup(const char *name);

/* Dispatch a named command: -ENOTTY when no decoder claims @name. */
int amdoss_gpu_drm_decode(struct amdoss_gpu_device *adev, const char *name,
			  u32 arg_size);

#endif /* _AMDOSS_GPU_DRM_H */
