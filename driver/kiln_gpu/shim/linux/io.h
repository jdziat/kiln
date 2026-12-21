/* SPDX-License-Identifier: MIT */
/* Host shim for <linux/io.h>: the memory-mapped accessors backed by plain host
 * memory, so a test can point a mapping at a real buffer. */
#ifndef _SHIM_LINUX_IO_H
#define _SHIM_LINUX_IO_H
#include <string.h>
#include "linux/types.h"
#define memcpy_fromio(d, s, n) memcpy((d), (void *)(s), (n))
#define memcpy_toio(d, s, n)   memcpy((void *)(d), (s), (n))
static inline u32 readl(const volatile void *p) { return *(const volatile u32 *)p; }
static inline void writel(u32 v, volatile void *p) { *(volatile u32 *)p = v; }
static inline u64 readq(const volatile void *p) { return *(const volatile u64 *)p; }
static inline void writeq(u64 v, volatile void *p) { *(volatile u64 *)p = v; }
#endif
