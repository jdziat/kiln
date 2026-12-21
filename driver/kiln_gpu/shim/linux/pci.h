/* SPDX-License-Identifier: MIT */
/* Host shim for <linux/pci.h>: only the device identity the logic reads. */
#ifndef _SHIM_LINUX_PCI_H
#define _SHIM_LINUX_PCI_H
#include "linux/types.h"
#include "linux/errno.h"   /* the kernel's pci.h pulls errno in; so do we */
struct device { const char *name; int id; };
struct pci_dev {
	struct device dev;
	u16 vendor;
	u16 device;
	u8  revision;
	u32 subsys_vendor;
	u32 subsys_device;
};
#endif
