/* SPDX-License-Identifier: MIT */
/* Host shim for <linux/bitops.h>: the field helpers the IP tables use. */
#ifndef _SHIM_LINUX_BITOPS_H
#define _SHIM_LINUX_BITOPS_H
#include "linux/kernel.h"
#define __bf_shf(x) (__builtin_ffsll((unsigned long long)(x)) - 1)
#define FIELD_GET(mask, reg) (((reg) & (mask)) >> __bf_shf(mask))
#define FIELD_PREP(mask, val) (((val) << __bf_shf(mask)) & (mask))
#endif
