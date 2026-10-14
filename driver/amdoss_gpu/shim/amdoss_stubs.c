/* SPDX-License-Identifier: MIT */
/* amdoss_stubs.c - host stand-ins for the hardware paths the logic library is
 * linked against but never executes: the register and VRAM accessors live in
 * amdoss_gpu_drv.c, which is kernel-only.  A test that needs real behaviour
 * defines its own version (the linker takes the strong symbol). */
#include "linux/types.h"
#include "linux/errno.h"
#include "linux/pci.h"
#include "amdoss_gpu.h"

__attribute__((weak)) u32 amdoss_gpu_rreg(struct amdoss_gpu_device *adev, u32 reg)
{ (void)adev; (void)reg; return 0; }
__attribute__((weak)) void amdoss_gpu_wreg(struct amdoss_gpu_device *adev, u32 reg, u32 value)
{ (void)adev; (void)reg; (void)value; }
__attribute__((weak)) u32 amdoss_gpu_rreg_ip(struct amdoss_gpu_device *adev, u32 base, u32 reg)
{ (void)adev; (void)base; (void)reg; return 0; }
__attribute__((weak)) void amdoss_gpu_wreg_ip(struct amdoss_gpu_device *adev, u32 base, u32 reg, u32 v)
{ (void)adev; (void)base; (void)reg; (void)v; }
__attribute__((weak)) u32 amdoss_gpu_rreg_nbio(struct amdoss_gpu_device *adev, u32 reg)
{ (void)adev; (void)reg; return 0; }
__attribute__((weak)) int amdoss_gpu_vram_read(struct amdoss_gpu_device *adev, u64 o, void *d, size_t l)
{ (void)adev; (void)o; (void)d; (void)l; return -ENODEV; }
__attribute__((weak)) int amdoss_gpu_vram_write(struct amdoss_gpu_device *adev, u64 o, const void *s, size_t l)
{ (void)adev; (void)o; (void)s; (void)l; return -ENODEV; }
