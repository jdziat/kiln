/* SPDX-License-Identifier: MIT */
/* Host shim for <linux/miscdevice.h>: the misc-device record the /dev/kfd
 * registration fills in, plus the two calls that register it.  The calls
 * themselves are the recording stand-ins in shim/amdoss_nodes_stub.c. */
#ifndef _SHIM_LINUX_MISCDEVICE_H
#define _SHIM_LINUX_MISCDEVICE_H
#include "linux/fs.h"
#include "linux/device.h"

#define MISC_DYNAMIC_MINOR	255

struct miscdevice {
	int				minor;
	const char			*name;
	const struct file_operations	*fops;
	unsigned int			mode;
	struct device			*parent;
	void				*this_device;
};

int misc_register(struct miscdevice *misc);
void misc_deregister(struct miscdevice *misc);
#endif
