/* SPDX-License-Identifier: MIT */
/* Host shim for <drm/drm_file.h>: the per-open file handle type, the fops
 * helpers the render-/dev/kfd node tables name, and the two pools the DRM
 * device carries.  Definitions live in shim/amdoss_nodes_stub.c. */
#ifndef _SHIM_DRM_DRM_FILE_H
#define _SHIM_DRM_DRM_FILE_H
#include "linux/fs.h"

struct drm_file {
	int _shim_unused;
};

int  drm_open(struct inode *inode, struct file *filp);
int  drm_release(struct inode *inode, struct file *filp);
long drm_ioctl(struct file *filp, unsigned int cmd, unsigned long arg);
long drm_compat_ioctl(struct file *filp, unsigned int cmd, unsigned long arg);
unsigned int drm_poll(struct file *filp, void *wait);
long drm_read(struct file *filp, char *buf, size_t count, loff_t *offset);
loff_t noop_llseek(struct file *filp, loff_t offset, int whence);
#endif
