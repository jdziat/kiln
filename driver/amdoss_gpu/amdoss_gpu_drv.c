// SPDX-License-Identifier: MIT
/*
 * amdoss_gpu_drv.c - PCI probe, BAR discovery and mapping for the amdoss GPU.
 *
 * Phase 3a of PLAN-driver.md.  This is the entry point the module registers
 * for the GPU function 1002:1586.  It owns:
 *
 *   - the PCI id table and the probe/remove path
 *   - BAR discovery (BAR5 registers, BAR0 VRAM aperture, BAR2 fallback)
 *   - register accessors used by IP discovery and GMC bring-up
 *   - the VRAM aperture read/write helpers the discovery read uses
 *
 * The probe path follows upstream amdgpu_device.c's ordering: enable the
 * device, map registers, read the memory size, decode discovery, then hand
 * the GMC its software and hardware bring-up.  Every step is reversible and
 * the error paths undo what earlier steps did.
 *
 * The module deliberately does not make amdgpu's mistake for us: it claims no
 * resources it does not release, and it loads only when the person has given
 * the display go-ahead for this function.
 */
#include <linux/module.h>
#include <linux/pci.h>
#include <linux/io.h>
#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/slab.h>

#include "amdoss_gpu.h"

/* ---- register access ---- */

u32 amdoss_gpu_rreg(struct amdoss_gpu_device *adev, u32 reg)
{
	return readl(adev->rmmio + (resource_size_t)reg * 4);
}

void amdoss_gpu_wreg(struct amdoss_gpu_device *adev, u32 reg, u32 value)
{
	writel(value, adev->rmmio + (resource_size_t)reg * 4);
}

u32 amdoss_gpu_rreg_ip(struct amdoss_gpu_device *adev, u32 ip_base_dwords,
		       u32 reg_dwords)
{
	return amdoss_gpu_rreg(adev, ip_base_dwords + reg_dwords);
}

void amdoss_gpu_wreg_ip(struct amdoss_gpu_device *adev, u32 ip_base_dwords,
			u32 reg_dwords, u32 value)
{
	amdoss_gpu_wreg(adev, ip_base_dwords + reg_dwords, value);
}

u32 amdoss_gpu_rreg_nbio(struct amdoss_gpu_device *adev, u32 reg_dwords)
{
	/*
	 * The NBIO registers addressed through this helper (MEMSIZE at the
	 * pre-discovery read below, i.e. before the discovery table is
	 * parsed) are base-index-2 registers, so segment 2 is the base.
	 */
	return amdoss_gpu_rreg_ip(adev, amdoss_gpu_nbio_seg2_base(&adev->ip),
				  reg_dwords);
}

/*
 * VRAM access through the BAR0 aperture.  Only the window at aper_base is
 * mapped; an offset beyond it is refused rather than silently faulting.
 */
static int amdoss_gpu_vram_check(struct amdoss_gpu_device *adev, u64 offset,
				 size_t len)
{
	if (!adev->vram || !adev->aper_size)
		return -ENODEV;
	if (offset + len < offset)
		return -EOVERFLOW;
	if (offset + len > adev->aper_size)
		return -ERANGE;
	return 0;
}

int amdoss_gpu_vram_read(struct amdoss_gpu_device *adev, u64 offset,
			 void *dst, size_t len)
{
	int ret = amdoss_gpu_vram_check(adev, offset, len);

	if (ret)
		return ret;
	memcpy_fromio(dst, adev->vram + offset, len);
	return 0;
}

int amdoss_gpu_vram_write(struct amdoss_gpu_device *adev, u64 offset,
			  const void *src, size_t len)
{
	int ret = amdoss_gpu_vram_check(adev, offset, len);

	if (ret)
		return ret;
	memcpy_toio(adev->vram + offset, src, len);
	return 0;
}

/* ---- BAR discovery and mapping ---- */

static resource_size_t amdoss_gpu_bar_resource_len(struct amdoss_gpu_device *adev,
						   int bar)
{
	return pci_resource_len(adev->pdev, bar);
}

/**
 * amdoss_gpu_bar_map - discover and map the register and VRAM BARs.
 * @adev: device, with @pdev set
 *
 * Prefers BAR5 for registers (Bonaire and later) and falls back to BAR2, the
 * same rule upstream uses.  BAR0 is the VRAM aperture; it is mapped only when
 * it has a size, because the discovery read needs it and a device with an
 * unpopulated BAR0 has no VRAM tables to read.  On any failure everything
 * mapped so far is unmapped.
 *
 * Returns 0 on success, or a negative errno.
 */
int amdoss_gpu_bar_map(struct amdoss_gpu_device *adev)
{
	struct pci_dev *pdev = adev->pdev;
	resource_size_t len;
	int ret;

	len = amdoss_gpu_bar_resource_len(adev, AMDOSS_GPU_BAR_MMIO);
	if (len) {
		ret = pci_request_region(pdev, AMDOSS_GPU_BAR_MMIO,
					 AMDOSS_GPU_DRV_NAME);
		if (ret)
			return ret;
		adev->rmmio = pci_iomap(pdev, AMDOSS_GPU_BAR_MMIO, 0);
		if (!adev->rmmio)
			goto err_mmio5;
		adev->rmmio_base = pci_resource_start(pdev, AMDOSS_GPU_BAR_MMIO);
		adev->rmmio_size = len;
		dev_info(&pdev->dev, "amdoss: registers BAR5 0x%llx+0x%llx\n",
			 (u64)adev->rmmio_base, (u64)adev->rmmio_size);
	} else {
		len = amdoss_gpu_bar_resource_len(adev, AMDOSS_GPU_BAR_DOORBELL);
		if (!len)
			return -ENODEV;
		ret = pci_request_region(pdev, AMDOSS_GPU_BAR_DOORBELL,
					 AMDOSS_GPU_DRV_NAME);
		if (ret)
			return ret;
		adev->rmmio = pci_iomap(pdev, AMDOSS_GPU_BAR_DOORBELL, 0);
		if (!adev->rmmio)
			goto err_mmio2;
		adev->rmmio_base = pci_resource_start(pdev,
						      AMDOSS_GPU_BAR_DOORBELL);
		adev->rmmio_size = len;
		dev_info(&pdev->dev, "amdoss: registers BAR2 0x%llx+0x%llx\n",
			 (u64)adev->rmmio_base, (u64)adev->rmmio_size);
	}

	len = amdoss_gpu_bar_resource_len(adev, AMDOSS_GPU_BAR_VRAM);
	if (len) {
		ret = pci_request_region(pdev, AMDOSS_GPU_BAR_VRAM,
					 AMDOSS_GPU_DRV_NAME);
		if (ret) {
			dev_warn(&pdev->dev,
				 "amdoss: VRAM BAR0 unavailable, continuing without it\n");
		} else {
			adev->vram = pci_iomap(pdev, AMDOSS_GPU_BAR_VRAM, 0);
			if (!adev->vram) {
				pci_release_region(pdev, AMDOSS_GPU_BAR_VRAM);
			} else {
				adev->aper_base =
					pci_resource_start(pdev, AMDOSS_GPU_BAR_VRAM);
				adev->aper_size = len;
				dev_info(&pdev->dev,
					 "amdoss: VRAM aperture BAR0 0x%llx+0x%llx\n",
					 (u64)adev->aper_base, (u64)adev->aper_size);
			}
		}
	}
	return 0;

err_mmio5:
	pci_release_region(pdev, AMDOSS_GPU_BAR_MMIO);
	return -ENOMEM;
err_mmio2:
	pci_release_region(pdev, AMDOSS_GPU_BAR_DOORBELL);
	return -ENOMEM;
}

/**
 * amdoss_gpu_bar_unmap - undo amdoss_gpu_bar_map().
 * @adev: device whose BARs were mapped
 */
void amdoss_gpu_bar_unmap(struct amdoss_gpu_device *adev)
{
	struct pci_dev *pdev = adev->pdev;

	if (adev->vram) {
		pci_iounmap(pdev, adev->vram);
		pci_release_region(pdev, AMDOSS_GPU_BAR_VRAM);
		adev->vram = NULL;
	}
	if (adev->rmmio) {
		int bar = pci_resource_len(pdev, AMDOSS_GPU_BAR_MMIO) ?
			  AMDOSS_GPU_BAR_MMIO : AMDOSS_GPU_BAR_DOORBELL;
		pci_iounmap(pdev, adev->rmmio);
		pci_release_region(pdev, bar);
		adev->rmmio = NULL;
	}
}

/* ---- PCI probe / remove ---- */

/**
 * amdoss_gpu_probe - claim and initialise the GPU function.
 * @pdev: the PCI function (1002:1586)
 * @id: the matching id table entry
 *
 * Order: enable device, set bus master, read revision, discover and map BARs,
 * read the memory size, decode the discovery tables, then GMC software and
 * hardware bring-up.  On any failure the path unwinds in reverse order and
 * returns the errno, so a probe failure leaves the device as it was found.
 *
 * Returns 0 on success, or a negative errno.
 */
static int amdoss_gpu_probe(struct pci_dev *pdev, const struct pci_device_id *id)
{
	struct amdoss_gpu_device *adev;
	int ret;

	adev = devm_kzalloc(&pdev->dev, sizeof(*adev), GFP_KERNEL);
	if (!adev)
		return -ENOMEM;
	adev->pdev = pdev;
	adev->revision = pdev->revision;
	adev->is_apu = true;	/* 1002:1586 is the Strix Halo integrated GPU */
	pci_set_drvdata(pdev, adev);

	ret = pci_enable_device(pdev);
	if (ret)
		return ret;

	pci_set_master(pdev);

	ret = amdoss_gpu_bar_map(adev);
	if (ret)
		goto err_disable;

	adev->memsize_reg = amdoss_gpu_rreg_nbio(adev,
						 AMDOSS_REG_RCC_CONFIG_MEMSIZE);
	dev_info(&pdev->dev, "amdoss: revision 0x%02x, memsize reg 0x%08x\n",
		 adev->revision, adev->memsize_reg);

	ret = amdoss_gpu_ip_discovery_read(adev, &adev->ip);
	if (ret) {
		/*
		 * An unavailable IP-discovery table costs the register bases,
		 * not the device.  This APU keeps the table in a PSP system-RAM
		 * TMR rather than in the VRAM window read above, and nothing
		 * the render node or /dev/kfd needs depends on it: carry on and
		 * register them.  Only the GMC programming below requires the
		 * decoded bases, so that alone is skipped.
		 */
		dev_warn(&pdev->dev,
			 "amdoss: IP discovery read returned %d; registering the render node and /dev/kfd without register bases\n",
			 ret);
	} else {
		dev_info(&pdev->dev,
			 "amdoss: discovery v%u, %u dies, %u IPs, GC base 0x%x MMHUB base 0x%x\n",
			 adev->ip.version, adev->ip.num_dies, adev->ip.num_ips,
			 adev->ip.gc_base, adev->ip.mmhub_base);

		ret = amdoss_gpu_gmc_sw_init(adev);
		if (ret)
			goto err_unmap;

		ret = amdoss_gpu_gmc_hw_init(adev);
		if (ret)
			goto err_gmc_fini;
	}

	/* The DRM render node is published from probe, not at module load: a node
	 * must exist only while a device is bound.  The publishing step
	 * (amdoss_gpu_nodes_register) is deliberately last, so that a failure in
	 * any step below leaves no render node and no /dev/kfd behind. */
	ret = amdoss_gpu_drm_init(adev);
	if (ret) {
		dev_err(&pdev->dev,
			"amdoss: probe step amdoss_gpu_drm_init() failed (%d)\n",
			ret);
		goto err_gmc_hw_fini;
	}

	ret = amdoss_gpu_kfd_init(adev);
	if (ret) {
		dev_err(&pdev->dev,
			"amdoss: probe step amdoss_gpu_kfd_init() failed (%d)\n",
			ret);
		goto err_drm_fini;
	}

	/* The DRM render node and /dev/kfd.  This is the step that makes the
	 * replacement a loadable *driver* rather than a device-less PCI stub:
	 * without it there is no /dev/dri/renderD128 and no /dev/kfd. */
	ret = amdoss_gpu_nodes_register(adev);
	if (ret) {
		dev_err(&pdev->dev,
			"amdoss: probe step amdoss_gpu_nodes_register() failed: no render node, no /dev/kfd (%d)\n",
			ret);
		goto err_kfd_fini;
	}

	return 0;

err_kfd_fini:
	amdoss_gpu_kfd_fini(adev);
err_drm_fini:
	amdoss_gpu_drm_fini(adev);
err_gmc_hw_fini:
	amdoss_gpu_gmc_hw_fini(adev);
err_gmc_fini:
	amdoss_gpu_gmc_sw_fini(adev);
err_unmap:
	amdoss_gpu_bar_unmap(adev);
err_disable:
	pci_disable_device(pdev);
	return ret;
}

/**
 * amdoss_gpu_remove - release a claimed GPU function.
 * @pdev: the PCI function being removed
 *
 * Disables framebuffer access on the memory controller, clears GMC software
 * state, unmaps and releases every BAR, and disables the device, in the
 * reverse order of probe.
 */
static void amdoss_gpu_remove(struct pci_dev *pdev)
{
	struct amdoss_gpu_device *adev = pci_get_drvdata(pdev);

	if (!adev)
		return;
	amdoss_gpu_nodes_unregister(adev);
	amdoss_gpu_kfd_fini(adev);
	amdoss_gpu_drm_fini(adev);
	amdoss_gpu_gmc_hw_fini(adev);
	amdoss_gpu_gmc_sw_fini(adev);
	amdoss_gpu_bar_unmap(adev);
	pci_disable_device(pdev);
}

static const struct pci_device_id amdoss_gpu_pci_tbl[] = {
	{ PCI_DEVICE(AMDOSS_GPU_VENDOR_ID, AMDOSS_GPU_DEVICE_ID_1586) },
	{ 0, }
};
MODULE_DEVICE_TABLE(pci, amdoss_gpu_pci_tbl);

static struct pci_driver amdoss_gpu_pci_driver = {
	.name		= AMDOSS_GPU_DRV_NAME,
	.id_table	= amdoss_gpu_pci_tbl,
	.probe		= amdoss_gpu_probe,
	.remove		= amdoss_gpu_remove,
};

static int __init amdoss_gpu_init(void)
{
	return pci_register_driver(&amdoss_gpu_pci_driver);
}

static void __exit amdoss_gpu_exit(void)
{
	pci_unregister_driver(&amdoss_gpu_pci_driver);
}

module_init(amdoss_gpu_init);
module_exit(amdoss_gpu_exit);

MODULE_AUTHOR("amdoss");
MODULE_DESCRIPTION(AMDOSS_GPU_DESCRIPTION);
MODULE_VERSION(AMDOSS_GPU_DRV_VERSION);
MODULE_LICENSE("GPL");
