/* SPDX-License-Identifier: MIT */
/* Host shim for <linux/kernel.h>: endian conversion (identity on the
 * little-endian host this project targets), array/bounds helpers and min/max. */
#ifndef _SHIM_LINUX_KERNEL_H
#define _SHIM_LINUX_KERNEL_H
#include "linux/types.h"
#include "linux/devprintk.h"
#include "linux/errno.h"
#define le16_to_cpu(x) ((u16)(x))
#define le32_to_cpu(x) ((u32)(x))
#define le64_to_cpu(x) ((u64)(x))
#define cpu_to_le16(x) ((u16)(x))
#define cpu_to_le32(x) ((u32)(x))
#define cpu_to_le64(x) ((u64)(x))
#define U8_MAX  0xffU
#define U16_MAX 0xffffU
#define U32_MAX 0xffffffffU
#define U64_MAX 0xffffffffffffffffULL
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
#define min_t(type, x, y) ({ type __a = (x), __b = (y); __a < __b ? __a : __b; })
#define max_t(type, x, y) ({ type __a = (x), __b = (y); __a > __b ? __a : __b; })
#define min(x, y) min_t(unsigned long long, (x), (y))
#define max(x, y) max_t(unsigned long long, (x), (y))
#define clamp_t(type, v, lo, hi) min_t(type, max_t(type, (v), (lo)), (hi))
#define BIT(n) (1ULL << (n))
#define GENMASK(h, l) (((~0ULL) << (l)) & (~0ULL >> (63 - (h))))
#define PAGE_SIZE 4096UL
#define PAGE_SHIFT 12
#define lower_32_bits(x) ((u32)(x))
#define upper_32_bits(x) ((u32)((u64)(x) >> 32))
#define ALIGN(x, a) (((x) + (a) - 1) & ~((a) - 1))
#define ALIGN_DOWN(x, a) ((x) & ~((a) - 1))
#define DIV_ROUND_UP(n, d) (((n) + (d) - 1) / (d))
#define round_up(x, y) ALIGN(x, y)
#define round_down(x, y) ALIGN_DOWN(x, y)
#define __init
#define __exit
#define __must_check
#define likely(x) (x)
#define unlikely(x) (x)
#define WARN_ON(c) (!!(c))
#define BUG_ON(c) do { if (c) { fprintf(stderr, "BUG_ON %s\n", #c); abort(); } } while (0)
#endif
