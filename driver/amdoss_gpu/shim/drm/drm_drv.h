/* SPDX-License-Identifier: MIT */
/* Host shim for <drm/drm_drv.h>: the drm_driver description the render node
 * fills in, the drm_device a registration hands back, and the four device
 * lifecycle calls amdoss_gpu_nodes.c makes.  The calls are recording stand-ins
 * in shim/amdoss_nodes_stub.c; nothing here touches hardware. */
#ifndef _SHIM_DRM_DRM_DRV_H
#define _SHIM_DRM_DRM_DRV_H
#include "linux/types.h"
#include "linux/err.h"
#include "linux/fs.h"

struct device;

/* Driver feature bits the node sets: DRIVER_GEM is required by the kernel's
 * drm_dev_alloc() check, DRIVER_RENDER makes drm_dev_register() allocate a
 * render minor. */
#define DRIVER_GEM	0x0001
#define DRIVER_RENDER	0x0008

struct drm_device {
	/* Kernel-only: what amdoss_gpu_nodes.c hands to the ioctl handlers. */
	void		*dev_private;
	const char	*driver_name;
	unsigned long	dev_index;
	int		registered;
};

struct drm_driver {
	u32					driver_features;
	const char				*name;
	const char				*desc;
	int					major;
	int					minor;
	int					patchlevel;
	const struct drm_ioctl_desc		*ioctls;
	int					num_ioctls;
	const struct file_operations		*fops;
};

struct drm_device *drm_dev_alloc(const struct drm_driver *driver,
				 struct device *parent);
int  drm_dev_register(struct drm_device *dev, unsigned long flags);
void drm_dev_unregister(struct drm_device *dev);
void drm_dev_put(struct drm_device *dev);
#endif
