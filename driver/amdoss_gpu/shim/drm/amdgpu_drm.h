/* SPDX-License-Identifier: MIT */
/* Host shim for <drm/amdgpu_drm.h>: the frozen amdgpu UAPI the node speaks.
 *
 * The definitions are the project's vendored UAPI copy (include/amdoss/uapi/
 * amdgpu_drm.h) - the same header the userspace library and tests include - so
 * the module-side and test-side ABI cannot drift.
 *
 * One adjustment: the vendored copy predates the running kernel
 * (7.0.0-38-generic) and amdoss_gpu_nodes.c writes the trailing
 * `userq_num_slots` field the kernel added to struct drm_amdgpu_info_hw_ip.  A
 * C struct cannot be extended after the fact, so the vendored tag is renamed
 * out of the way for the host build and the struct is declared here exactly as
 * the kernel declares it (see
 * /lib/modules/$(uname -r)/build/include/uapi/drm/amdgpu_drm.h).  The vendored
 * file itself is left untouched. */
#ifndef _SHIM_DRM_AMDGPU_DRM_H
#define _SHIM_DRM_AMDGPU_DRM_H

#define drm_amdgpu_info_hw_ip amdoss_vendored_drm_amdgpu_info_hw_ip
#include "../../../../include/amdoss/uapi/amdgpu_drm.h"
#undef drm_amdgpu_info_hw_ip

/* Kernel layout, including the field the vendored copy lacks. */
struct drm_amdgpu_info_hw_ip {
	__u32  hw_ip_version_major;
	__u32  hw_ip_version_minor;
	__u64  capabilities_flags;
	__u32  ib_start_alignment;
	__u32  ib_size_alignment;
	__u32  available_rings;
	__u32  ip_discovery_version;
	/* Userq available slots */
	__u32  userq_num_slots;
};
#endif
