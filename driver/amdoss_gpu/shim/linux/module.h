/* SPDX-License-Identifier: MIT */
/* Host shim for <linux/module.h>: the declaration macros only. */
#ifndef _SHIM_LINUX_MODULE_H
#define _SHIM_LINUX_MODULE_H
#include "linux/kernel.h"
#define MODULE_LICENSE(x)
#define MODULE_AUTHOR(x)
#define MODULE_DESCRIPTION(x)
#define MODULE_VERSION(x)
#define MODULE_DEVICE_TABLE(t, n)
#define MODULE_SOFTDEP(x)
#define EXPORT_SYMBOL(x)
#endif
