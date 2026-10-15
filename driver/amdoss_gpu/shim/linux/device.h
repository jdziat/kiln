/* SPDX-License-Identifier: MIT */
/* Host shim for <linux/device.h>: struct device already lives in the pci.h
 * shim; this pulls it in with the dev_* print helpers. */
#ifndef _SHIM_LINUX_DEVICE_H
#define _SHIM_LINUX_DEVICE_H
#include "linux/pci.h"
#include "linux/devprintk.h"
#endif
