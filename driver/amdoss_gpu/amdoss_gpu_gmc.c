// SPDX-License-Identifier: MIT
/*
 * amdoss_gpu_gmc.c - GMC (graphics memory controller) and VRAM bring-up.
 *
 * Mirrors the ordering and the address math of upstream
 * drivers/gpu/drm/amd/amdgpu/gmc_v11_0.c and amdgpu_gmc.c for the parts
 * bring-up needs:
 *
 *   mc_init   -> VRAM size, aperture, visible size, GART size
 *   vram/gart -> place VRAM at the framebuffer base and GART below the hole
 *   gart_init -> page-table arithmetic
 *
 * The memory size comes from the discovery tables (UMC instance count) with
 * the NBIO memory-size register as the authoritative total, exactly as
 * gmc_v11_0_mc_init uses nbio_v7_9_get_memsize().
 */
#include <linux/kernel.h>
#include <linux/errno.h>
#include <linux/sizes.h>
#include <linux/io.h>

#include "amdoss_gpu.h"

/**
 * amdoss_gpu_gmc_size_from_memsize - convert the NBIO memory-size register.
 * @memsize_reg: value of RCC_CONFIG_MEMSIZE
 *
 * The register reports VRAM in MiB.  Returns the size in bytes, or 0 when the
 * register is not populated (which the caller must treat as "not in VRAM").
 */
u64 amdoss_gpu_gmc_size_from_memsize(u32 memsize_reg)
{
	if (!memsize_reg || memsize_reg == U32_MAX)
		return 0;
	return (u64)memsize_reg << AMDOSS_MEMSIZE_UNIT_SHIFT;
}

/**
 * amdoss_gpu_gmc_vram_location - place the VRAM range in MC address space.
 * @gmc: GMC state, with mc_vram_size/real_vram_size/visible_vram_size filled
 * @base: framebuffer base read from MMHUB (register << 24)
 *
 * Sets vram_start/vram_end, the framebuffer range, and clamps the visible
 * window to the usable VRAM, exactly as amdgpu_gmc_vram_location does.
 */
void amdoss_gpu_gmc_vram_location(struct amdoss_gpu_gmc *gmc, u64 base)
{
	gmc->vram_start = base;
	gmc->vram_end = gmc->vram_start + gmc->mc_vram_size - 1;

	if (gmc->real_vram_size < gmc->visible_vram_size)
		gmc->visible_vram_size = gmc->real_vram_size;

	gmc->fb_start = gmc->vram_start;
	gmc->fb_end = gmc->vram_end;
}

/**
 * amdoss_gpu_gmc_gart_location - place the GART (GTT) window.
 * @gmc: GMC state with fb_start/fb_end/mc_mask/gart_size filled
 *
 * Picks the high placement below the GMC hole and 4 GiB-aligns the start, as
 * amdgpu_gmc_gart_location does for AMDGPU_GART_PLACEMENT_HIGH.  mc_mask is
 * the highest MC address the memory controller can reach, which bounds the
 * window from above.
 */
void amdoss_gpu_gmc_gart_location(struct amdoss_gpu_gmc *gmc)
{
	u64 four_gb = SZ_4G;
	u64 max_mc_address = min_t(u64, gmc->mc_mask,
				   AMDOSS_GMC_HOLE_START - 1);
	u64 size_bf = gmc->fb_start;
	u64 size_af = max_mc_address + 1 - ALIGN(gmc->fb_end + 1, four_gb);
	u64 room = max_t(u64, size_bf, size_af);

	if (gmc->gart_size > room)
		gmc->gart_size = room;

	gmc->gart_start = max_mc_address - gmc->gart_size + 1;
	gmc->gart_start &= ~(four_gb - 1);
	gmc->gart_end = gmc->gart_start + gmc->gart_size - 1;
}

/**
 * amdoss_gpu_gmc_size_from_discovery - VRAM total derived from the discovery data.
 * @adev: device whose IP-discovery tables have been decoded
 * @out_size: receives the VRAM total in bytes
 * @out_umc: receives the number of UMC instances (VRAM backing channels)
 *
 * The discovery tables identify the IP blocks and their register bases; the
 * UMC instance count in them is how upstream derives VRAM width and channel
 * count (amdgpu_discovery.c counts UMC_HWID entries into gmc.num_umc).  The
 * total size itself is the NBIO memory-size register, which is the only
 * authoritative source of the *amount* of VRAM: no discovery table carries a
 * byte total.  Sizing therefore needs both, and both come through the
 * discovery-decoded register bases.
 *
 * Returns 0 when a size was derived, -ENODEV when the discovery tables named
 * no UMC instance (the device is not backed by VRAM).
 */
int amdoss_gpu_gmc_size_from_discovery(struct amdoss_gpu_device *adev,
				       u64 *out_size, u32 *out_umc)
{
	u64 size = amdoss_gpu_gmc_size_from_memsize(adev->memsize_reg);

	if (!size || !adev->ip.num_umc)
		return -ENODEV;
	*out_size = size;
	*out_umc = adev->ip.num_umc;
	return 0;
}

static u64 amdoss_gpu_gmc_read_fb_base(struct amdoss_gpu_device *adev)
{
	u32 reg;

	reg = amdoss_gpu_rreg_ip(adev, adev->ip.mmhub_base,
				 AMDOSS_REG_MMMC_VM_FB_LOCATION_BASE);
	return (u64)(reg & AMDOSS_FB_LOCATION_MASK) << AMDOSS_FB_LOCATION_SHIFT;
}

static u64 amdoss_gpu_gmc_read_mc_fb_offset(struct amdoss_gpu_device *adev)
{
	u32 reg;

	reg = amdoss_gpu_rreg_ip(adev, adev->ip.mmhub_base,
				 AMDOSS_REG_MMMC_VM_FB_OFFSET);
	return (u64)reg << AMDOSS_FB_LOCATION_SHIFT;
}

/**
 * amdoss_gpu_gmc_sw_init - software bring-up of GMC: mc_init then gart_init.
 * @adev: device with BARs mapped and IP discovery parsed
 *
 * Order (gmc_v11_0_sw_init):
 *   1. mc_vram_size from the NBIO memory-size register
 *   2. aperture base/size from BAR0, visible size clamped to real VRAM
 *   3. GART size (default 512 MiB)
 *   4. VRAM and GART placement in MC address space
 *   5. GART page arithmetic
 *
 * Returns 0, or a negative errno.  -ENODEV when the device reports no VRAM.
 */
int amdoss_gpu_gmc_sw_init(struct amdoss_gpu_device *adev)
{
	struct amdoss_gpu_gmc *gmc = &adev->gmc;
	u64 fb_base;
	int ret;

	if (!adev->ip.mmhub_base)
		return -ENODEV;

	ret = amdoss_gpu_gmc_size_from_discovery(adev, &gmc->mc_vram_size,
						 &gmc->num_umc);
	if (ret)
		return ret;
	gmc->real_vram_size = gmc->mc_vram_size;

	gmc->aper_base = adev->aper_base;
	gmc->aper_size = adev->aper_size;

	gmc->gart_size = AMDOSS_GMC_DEFAULT_GART_SIZE;

	/* The MC reaches 48 bits here. */
	gmc->mc_mask = (1ULL << 48) - 1;
	fb_base = amdoss_gpu_gmc_read_fb_base(adev);

	/*
	 * On an APU the aperture is the memory-controller framebuffer offset
	 * and the whole of real VRAM, exactly as gmc_v11_0_mc_init does: the
	 * BAR0 window is not the aperture on an integrated GPU, the MC offset
	 * is.  On a discrete device the BAR0 geometry above stands.
	 */
	if (adev->is_apu) {
		u64 fb_offset = amdoss_gpu_gmc_read_mc_fb_offset(adev);

		gmc->aper_base = fb_offset;
		gmc->aper_size = gmc->real_vram_size;
		gmc->visible_vram_size = gmc->aper_size;
	} else {
		gmc->visible_vram_size = gmc->aper_size;
	}
	if (gmc->visible_vram_size > gmc->real_vram_size)
		gmc->visible_vram_size = gmc->real_vram_size;

	amdoss_gpu_gmc_vram_location(gmc, fb_base);
	amdoss_gpu_gmc_gart_location(gmc);

	gmc->gart_num_pages = gmc->gart_size / AMDOSS_GMC_PAGE_SIZE;
	gmc->gart_table_size = (u64)gmc->gart_num_pages * 8;
	gmc->initialized = true;

	dev_info(&adev->pdev->dev,
		 "amdoss GMC: VRAM %lluM at 0x%016llX-0x%016llX, visible %lluM, GART %lluM at 0x%016llX, %u UMC\n",
		 gmc->mc_vram_size >> 20, gmc->vram_start, gmc->vram_end,
		 gmc->visible_vram_size >> 20, gmc->gart_size >> 20,
		 gmc->gart_start, gmc->num_umc);
	return 0;
}

/**
 * amdoss_gpu_gmc_sw_fini - release GMC software state.
 * @adev: device whose GMC was initialised
 */
void amdoss_gpu_gmc_sw_fini(struct amdoss_gpu_device *adev)
{
	memset(&adev->gmc, 0, sizeof(adev->gmc));
}

/**
 * amdoss_gpu_gmc_hw_init - enable framebuffer access on the memory controller.
 * @adev: device with GMC software state
 *
 * Enables the BIF framebuffer read/write paths (the NBIO BIF_FB_EN register,
 * as nbio_v7_9_mc_access_enable does) and programs the framebuffer location
 * the memory controller uses for VRAM.  This reaches hardware and therefore
 * runs only inside probe, which this project gates on the display decision.
 */
int amdoss_gpu_gmc_hw_init(struct amdoss_gpu_device *adev)
{
	struct amdoss_gpu_gmc *gmc = &adev->gmc;
	u32 base, top;

	if (!gmc->initialized)
		return -EINVAL;

	/* VRAM location as the MC sees it: register[23:0] = addr >> 24. */
	base = lower_32_bits(gmc->vram_start >> AMDOSS_FB_LOCATION_SHIFT);
	top = lower_32_bits(gmc->vram_end >> AMDOSS_FB_LOCATION_SHIFT);
	base &= AMDOSS_FB_LOCATION_MASK;
	top &= AMDOSS_FB_LOCATION_MASK;

	amdoss_gpu_wreg_ip(adev, adev->ip.mmhub_base,
			   AMDOSS_REG_MMMC_VM_FB_LOCATION_BASE, base);
	amdoss_gpu_wreg_ip(adev, adev->ip.mmhub_base,
			   AMDOSS_REG_MMMC_VM_FB_LOCATION_TOP, top);

	/* FB_READ_EN | FB_WRITE_EN (BIF_FB_EN is base-index 2) */
	amdoss_gpu_wreg_ip(adev, amdoss_gpu_nbio_seg2_base(&adev->ip),
			   AMDOSS_REG_BIF_FB_EN, 0x3);

	dev_info(&adev->pdev->dev,
		 "amdoss GMC: framebuffer access enabled (base 0x%08x top 0x%08x)\n",
		 base, top);
	return 0;
}

/**
 * amdoss_gpu_gmc_hw_fini - disable framebuffer access.
 * @adev: device whose GMC hardware was initialised
 */
void amdoss_gpu_gmc_hw_fini(struct amdoss_gpu_device *adev)
{
	if (!adev->rmmio || !amdoss_gpu_nbio_seg2_base(&adev->ip))
		return;
	amdoss_gpu_wreg_ip(adev, amdoss_gpu_nbio_seg2_base(&adev->ip),
			   AMDOSS_REG_BIF_FB_EN, 0);
}
