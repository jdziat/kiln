// SPDX-License-Identifier: MIT
/*
 * amdoss_gpu_gfx.c - GFX (GC) IP block of the amdoss GPU module.
 *
 * PLAN-driver.md Phase 3b: the first IP block on top of the Phase 3a PCI/BAR
 * bring-up.  It selects the GC instance the discovery table reported and keeps
 * the small amount of GFX state the later phases need.
 *
 * The file is hardware-independent and must stay that way: the same source is
 * compiled into the kernel module and, through CMakeLists.txt, into the host
 * library amdoss_gpu_logic against driver/amdoss_gpu/shim so its logic can be
 * unit-tested with tests/drv-gpu-*.  Anything that needs a real kernel API
 * belongs inside #ifdef AMDOSS_GPU_KERNEL_BUILD (nothing here does).
 */
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/types.h>

#include "amdoss_gpu.h"

/*
 * GC hardware-configuration registers, in dwords from the GC base index
 * (the mmXXX names in asic_reg/gc_10_1_0_offset.h, divided by four).  The same
 * pair upstream amdgpu reads to size the GFX block at bring-up.
 */
#define AMDOSS_GC_USER_RB_BACKEND_DISABLE	0x147f
#define AMDOSS_CC_GC_SHADER_ARRAY_CONFIG	0x100f

/**
 * amdoss_gpu_gfx_find - select the GC IP entry and copy it into @out.
 * @adev: device whose discovery table was decoded by Phase 3a
 * @out: GFX state to fill
 *
 * Takes the first GC entry of the discovery table, as upstream does (there is
 * normally one, instance 0).  @out->num_se/@out->num_rb are left 0: the Phase 3a decode does not
 * carry the GC hardware-configuration fields, so they are read from hardware
 * in amdoss_gpu_gfx_hw_init().  The HCID the table decoded is split into
 * @major (bits 23:16), @minor (bits 15:8) and @revision (bits 7:0).
 *
 * Return: 0 on success, -ENODEV when @adev or @out is NULL or the table has
 * no GC entry.
 */
int amdoss_gpu_gfx_find(struct amdoss_gpu_device *adev, struct amdoss_gpu_gfx *out)
{
	unsigned int i;

	if (!adev || !out)
		return -ENODEV;

	for (i = 0; i < adev->ip.num_ips; i++) {
		const struct amdoss_gpu_ip_entry *e = &adev->ip.ip[i];

		if (e->hw_id != AMDOSS_GC_HWID)
			continue;

		/* The table stores the HCID already split into its bytes. */
		out->gc_base = e->base_address[0];
		out->gc_hw_id = e->hw_id;
		out->gc_instance = e->instance;
		out->major = e->major;
		out->minor = e->minor;
		out->revision = e->revision;
		out->num_se = 0;
		out->num_rb = 0;
		return 0;
	}

	return -ENODEV;
}

/**
 * amdoss_gpu_gfx_grbm_busy - is the graphics block reported busy?
 * @grbm_status: value of the GRBM_STATUS register
 *
 * GRBM_STATUS bit 31 (GUI_ACTIVE) reads 1 while the graphics block has work.
 *
 * Return: true when the block is busy.
 */
bool amdoss_gpu_gfx_grbm_busy(u32 grbm_status)
{
	return (grbm_status & BIT(31)) != 0;
}

/**
 * amdoss_gpu_gfx_sw_init - software-init the GFX block.
 * @adev: device whose discovery table was decoded by Phase 3a
 *
 * Finds the GC entry and records the state that needs no hardware access: the
 * GC base and HCID, the ring size and the initialized flag.  On failure
 * nothing is marked initialized, so a later hw_init refuses the device.
 *
 * Return: 0 on success, the error of amdoss_gpu_gfx_find() otherwise.
 */
int amdoss_gpu_gfx_sw_init(struct amdoss_gpu_device *adev)
{
	struct amdoss_gpu_gfx *gfx;
	int ret;

	if (!adev)
		return -ENODEV;

	gfx = &adev->gfx;
	gfx->initialized = false;
	gfx->ring_size = 0;
	gfx->ring_gpu_addr = 0;

	ret = amdoss_gpu_gfx_find(adev, gfx);
	if (ret)
		return ret;

	gfx->ring_size = AMDOSS_GPU_GFX_RING_SIZE;
	gfx->initialized = true;
	return 0;
}

/**
 * amdoss_gpu_gfx_hw_init - read the GC hardware configuration.
 * @adev: device already software-initialized
 *
 * Read the two GC configuration registers that describe how the block was
 * fused: the raster back-ends disabled and the WGP harvest.  Decoding them
 * into num_se/num_rb is a follow-up; the reads themselves are the hardware
 * bring-up step, and the shipped shim answers 0 for both.
 *
 * Return: 0 on success, -ENODEV when the block was never software-initialized.
 */
int amdoss_gpu_gfx_hw_init(struct amdoss_gpu_device *adev)
{
	struct amdoss_gpu_gfx *gfx;

	if (!adev)
		return -ENODEV;

	gfx = &adev->gfx;
	if (!gfx->initialized)
		return -ENODEV;

	/*
	 * Read the two GC configuration registers that describe how the block
	 * was fused - the raster back-ends disabled and the WGP harvest.  Their
	 * decode is a Phase 3b follow-up; only the reads belong here, and the
	 * shipped shim answers 0 for both, so num_se/num_rb keep whatever the
	 * discovery decode recorded (0 when it carried no configuration).
	 */
	(void)amdoss_gpu_rreg_ip(adev, gfx->gc_base,
				 AMDOSS_GC_USER_RB_BACKEND_DISABLE);
	(void)amdoss_gpu_rreg_ip(adev, gfx->gc_base,
				 AMDOSS_CC_GC_SHADER_ARRAY_CONFIG);
	return 0;
}

/**
 * amdoss_gpu_gfx_hw_fini - drop the hardware-derived GFX state.
 * @adev: device to tear down
 */
void amdoss_gpu_gfx_hw_fini(struct amdoss_gpu_device *adev)
{
	if (!adev)
		return;

	adev->gfx.num_se = 0;
	adev->gfx.num_rb = 0;
	adev->gfx.initialized = false;
}

/**
 * amdoss_gpu_gfx_sw_fini - drop all GFX state.
 * @adev: device to tear down
 */
void amdoss_gpu_gfx_sw_fini(struct amdoss_gpu_device *adev)
{
	if (!adev)
		return;

	adev->gfx.gc_base = 0;
	adev->gfx.gc_hw_id = 0;
	adev->gfx.gc_instance = 0;
	adev->gfx.major = 0;
	adev->gfx.minor = 0;
	adev->gfx.revision = 0;
	adev->gfx.num_se = 0;
	adev->gfx.num_rb = 0;
	adev->gfx.ring_gpu_addr = 0;
	adev->gfx.ring_size = 0;
	adev->gfx.initialized = false;
}
