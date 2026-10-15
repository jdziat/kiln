/* SPDX-License-Identifier: MIT */
/* Host shim for <drm/drm_ioctl.h>: the ioctl-table record the render node
 * declares, and the flag bits DRM_IOCTL_DEF_DRV() carries.  The command number
 * itself comes from the project's UAPI header (drm/drm.h + drm/amdgpu_drm.h),
 * so the test and the module agree on the ABI. */
#ifndef _SHIM_DRM_DRM_IOCTL_H
#define _SHIM_DRM_DRM_IOCTL_H
#include "linux/types.h"
#include "drm/drm_drv.h"

struct drm_file;

enum drm_ioctl_flags {
	DRM_ROOT_ONLY	= 0x01,
	DRM_AUTH	= 0x02,
	DRM_MASTER	= 0x04,
	DRM_RENDER_ALLOW = 0x08,
};

struct drm_ioctl_desc {
	unsigned int	cmd;
	unsigned int	flags;
	int		(*func)(struct drm_device *dev, void *data,
				struct drm_file *file_priv);
	const char	*name;
};

/* One entry per driver-private ioctl, in the same form the kernel's macro
 * builds: the command number, the handler and the permission flags. */
#define DRM_IOCTL_DEF_DRV(ioctl, _func, _flags)			\
	{							\
		.cmd	= DRM_IOCTL_##ioctl,			\
		.flags	= (_flags),				\
		.func	= _func,				\
		.name	= #ioctl,				\
	}
#endif
