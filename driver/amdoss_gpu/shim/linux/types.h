/* SPDX-License-Identifier: MIT */
/* Host shim: the small slice of <linux/types.h> the amdoss GPU logic uses, so
 * hardware-independent code can be compiled and unit-tested without a kernel.
 * See driver/amdoss_gpu/shim/README.md for the supported surface. */
#ifndef _SHIM_LINUX_TYPES_H
#define _SHIM_LINUX_TYPES_H
#include <stdint.h>
#include <stddef.h>
typedef uint8_t u8;   typedef uint16_t u16;
typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8;    typedef int16_t s16;
typedef int32_t s32;  typedef int64_t s64;
typedef uint16_t __le16; typedef uint32_t __le32; typedef uint64_t __le64;
typedef uint16_t __be16; typedef uint32_t __be32; typedef uint64_t __be64;
typedef uint64_t resource_size_t;
typedef uint64_t dma_addr_t;
typedef uint64_t phys_addr_t;
#ifndef __iomem
#define __iomem
#endif
#define __user
#define __force
#define __packed __attribute__((packed))
typedef unsigned int bool;
#define true 1
#define false 0
#endif
