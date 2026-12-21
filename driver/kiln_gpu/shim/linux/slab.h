/* SPDX-License-Identifier: MIT */
/* Host shim for <linux/slab.h>. */
#ifndef _SHIM_LINUX_SLAB_H
#define _SHIM_LINUX_SLAB_H
#include <stdlib.h>
#include <string.h>
#include <stdlib.h>
#include "linux/errno.h"
#define GFP_KERNEL 0
#define GFP_ATOMIC 0
static inline void *kzalloc(size_t s, int f) { (void)f; return calloc(1, s); }
static inline void *kmalloc(size_t s, int f) { (void)f; return malloc(s); }
static inline void *kcalloc(size_t n, size_t s, int f) { (void)f; return calloc(n, s); }
static inline void kfree(const void *p) { free((void *)p); }
#endif
