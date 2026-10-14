// SPDX-License-Identifier: MIT
/*
 * amdoss_gpu_mem.c - BAR / VRAM / GART address maths for the amdoss GPU
 * module (PLAN-driver.md Phase 3b).
 *
 * Everything here is hardware-independent arithmetic: each function is a pure
 * function of its arguments and of plain fields of struct amdoss_gpu_device,
 * so the same source compiles into the kernel module and into the host library
 * amdoss_gpu_logic that the drv-gpu-address unit test links against.  It
 * touches no register, takes no lock and opens no file.
 *
 * The BAR0 aperture maps GPU (MC) addresses [aper_base, aper_base+aper_size)
 * onto bytes [0, aper_size) of the BAR0 mapping, so the GPU address to use for
 * a window at a given BAR offset - and the offset to use for a GPU address -
 * are the same subtraction seen from the two ends.
 */
#include "amdoss_gpu.h"
#include "linux/kernel.h"
#include "linux/errno.h"

/**
 * amdoss_gpu_bar_offset - byte offset of a GPU address inside the BAR0 aperture.
 * @gpu_addr: GPU (MC) address to place
 * @aper_base: base of the BAR0 aperture in GPU (MC) address space
 * @aper_size: size of the aperture in bytes
 *
 * Returns the offset of @gpu_addr from @aper_base when the address lies inside
 * the half-open aperture [aper_base, aper_base+aper_size), and U64_MAX when it
 * does not.  An empty aperture (aper_size == 0) contains no address at all, so
 * it returns U64_MAX too - a zero size must never make every address "inside".
 * Care has to be taken with the comparison order: @gpu_addr < @aper_base is
 * rejected before subtracting, so an address below the aperture cannot wrap to
 * a large offset that looks in-range.
 */
u64 amdoss_gpu_bar_offset(u64 gpu_addr, u64 aper_base, u64 aper_size)
{
	if (!aper_size)
		return U64_MAX;
	if (gpu_addr < aper_base)
		return U64_MAX;
	if (gpu_addr - aper_base >= aper_size)
		return U64_MAX;
	return gpu_addr - aper_base;
}

/**
 * amdoss_gpu_reg_offset - byte offset of a dword register in the MMIO mapping.
 * @ip_base_dwords: register base of the IP instance, in dwords
 * @reg_dwords: dword offset of the register relative to that base
 *
 * The MMIO mapping is byte-addressed while the discovery table and the
 * register headers speak in dwords, so the byte offset is the sum of the two
 * dword offsets shifted left by two.  The sum is taken in 64 bits so a base
 * near the top of the 32-bit register space cannot overflow.
 */
u64 amdoss_gpu_reg_offset(u64 ip_base_dwords, u32 reg_dwords)
{
	return (ip_base_dwords + (u64)reg_dwords) * 4;
}

/*
 * amdoss_gpu_vram_mc_base - GPU (MC) address of VRAM byte offset 0.
 * @adev: device whose GMC state is used
 *
 * Phase 3a fills gmc.vram_start from the MMHUB framebuffer-location register,
 * which is where VRAM actually begins in MC address space; the BAR0 aperture
 * lands wherever the firmware placed it.  When vram_start is still unset (0,
 * e.g. before gmc_sw_init or on a platform that reports none) the aperture
 * base is the only anchor available, and the VRAM offset is then resolved
 * relative to it.
 */
static u64 amdoss_gpu_vram_mc_base(const struct amdoss_gpu_device *adev)
{
	return adev->gmc.vram_start ? adev->gmc.vram_start : adev->aper_base;
}

/**
 * amdoss_gpu_gfx_ring_gpu_addr - GPU address of a GFX ring from its VRAM offset.
 * @adev: device whose aperture and GMC state are used
 * @ring_vram_offset: byte offset of the ring within VRAM
 * @out_gpu_addr: where the resolved GPU (MC) address is written
 *
 * A ring is described by where it sits in VRAM; the hardware needs the MC
 * address, which is the VRAM base in MC space plus the offset.  The result
 * must still fall inside the BAR0 aperture, because that is the only window
 * the driver can reach a ring through - and a ring outside it is a caller
 * mistake, not a value to hand to the engine.  Returns 0 on success, -EINVAL
 * when @out_gpu_addr is NULL, @adev is NULL, or the resolved address is
 * outside [aper_base, aper_base+aper_size).
 */
int amdoss_gpu_gfx_ring_gpu_addr(struct amdoss_gpu_device *adev,
				 u64 ring_vram_offset, u64 *out_gpu_addr)
{
	u64 gpu_addr;

	if (!adev || !out_gpu_addr)
		return -EINVAL;

	gpu_addr = amdoss_gpu_vram_mc_base(adev) + ring_vram_offset;
	if (amdoss_gpu_bar_offset(gpu_addr, adev->aper_base, adev->aper_size) == U64_MAX)
		return -EINVAL;

	*out_gpu_addr = gpu_addr;
	return 0;
}
