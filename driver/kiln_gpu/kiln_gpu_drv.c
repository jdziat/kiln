// SPDX-License-Identifier: MIT
/*
 * kiln_gpu_drv.c - PCI probe, BAR discovery and mapping for the kiln GPU.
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

#include "kiln_gpu.h"
#include "kiln_gpu_kfd_chrdev.h"

/* ---- register access ---- */

u32 kiln_gpu_rreg(struct kiln_gpu_device *adev, u32 reg)
{
	return readl(adev->rmmio + (resource_size_t)reg * 4);
}

void kiln_gpu_wreg(struct kiln_gpu_device *adev, u32 reg, u32 value)
{
	writel(value, adev->rmmio + (resource_size_t)reg * 4);
}

u32 kiln_gpu_rreg_ip(struct kiln_gpu_device *adev, u32 ip_base_dwords,
		       u32 reg_dwords)
{
	return kiln_gpu_rreg(adev, ip_base_dwords + reg_dwords);
}

void kiln_gpu_wreg_ip(struct kiln_gpu_device *adev, u32 ip_base_dwords,
			u32 reg_dwords, u32 value)
{
	kiln_gpu_wreg(adev, ip_base_dwords + reg_dwords, value);
}

u32 kiln_gpu_rreg_nbio(struct kiln_gpu_device *adev, u32 reg_dwords)
{
	/*
	 * The NBIO registers addressed through this helper (MEMSIZE at the
	 * pre-discovery read below, i.e. before the discovery table is
	 * parsed) are base-index-2 registers, so segment 2 is the base.
	 */
	return kiln_gpu_rreg_ip(adev, kiln_gpu_nbio_seg2_base(&adev->ip),
				  reg_dwords);
}

/*
 * VRAM access through the BAR0 aperture.  Only the window at aper_base is
 * mapped; an offset beyond it is refused rather than silently faulting.
 */
static int kiln_gpu_vram_check(struct kiln_gpu_device *adev, u64 offset,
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

int kiln_gpu_vram_read(struct kiln_gpu_device *adev, u64 offset,
			 void *dst, size_t len)
{
	int ret = kiln_gpu_vram_check(adev, offset, len);

	if (ret)
		return ret;
	memcpy_fromio(dst, adev->vram + offset, len);
	return 0;
}

int kiln_gpu_vram_write(struct kiln_gpu_device *adev, u64 offset,
			  const void *src, size_t len)
{
	int ret = kiln_gpu_vram_check(adev, offset, len);

	if (ret)
		return ret;
	memcpy_toio(adev->vram + offset, src, len);
	return 0;
}

/* ---- BAR discovery and mapping ---- */

static resource_size_t kiln_gpu_bar_resource_len(struct kiln_gpu_device *adev,
						   int bar)
{
	return pci_resource_len(adev->pdev, bar);
}

/**
 * kiln_gpu_bar_map - discover and map the register and VRAM BARs.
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
int kiln_gpu_bar_map(struct kiln_gpu_device *adev)
{
	struct pci_dev *pdev = adev->pdev;
	resource_size_t len;
	int ret;

	len = kiln_gpu_bar_resource_len(adev, KILN_GPU_BAR_MMIO);
	if (len) {
		ret = pci_request_region(pdev, KILN_GPU_BAR_MMIO,
					 KILN_GPU_DRV_NAME);
		if (ret)
			return ret;
		adev->rmmio = pci_iomap(pdev, KILN_GPU_BAR_MMIO, 0);
		if (!adev->rmmio)
			goto err_mmio5;
		adev->rmmio_base = pci_resource_start(pdev, KILN_GPU_BAR_MMIO);
		adev->rmmio_size = len;
		dev_info(&pdev->dev, "kiln: registers BAR5 0x%llx+0x%llx\n",
			 (u64)adev->rmmio_base, (u64)adev->rmmio_size);
	} else {
		len = kiln_gpu_bar_resource_len(adev, KILN_GPU_BAR_DOORBELL);
		if (!len)
			return -ENODEV;
		ret = pci_request_region(pdev, KILN_GPU_BAR_DOORBELL,
					 KILN_GPU_DRV_NAME);
		if (ret)
			return ret;
		adev->rmmio = pci_iomap(pdev, KILN_GPU_BAR_DOORBELL, 0);
		if (!adev->rmmio)
			goto err_mmio2;
		adev->rmmio_base = pci_resource_start(pdev,
						      KILN_GPU_BAR_DOORBELL);
		adev->rmmio_size = len;
		dev_info(&pdev->dev, "kiln: registers BAR2 0x%llx+0x%llx\n",
			 (u64)adev->rmmio_base, (u64)adev->rmmio_size);
	}

	len = kiln_gpu_bar_resource_len(adev, KILN_GPU_BAR_VRAM);
	if (len) {
		ret = pci_request_region(pdev, KILN_GPU_BAR_VRAM,
					 KILN_GPU_DRV_NAME);
		if (ret) {
			dev_warn(&pdev->dev,
				 "kiln: VRAM BAR0 unavailable, continuing without it\n");
		} else {
			adev->vram = pci_iomap(pdev, KILN_GPU_BAR_VRAM, 0);
			if (!adev->vram) {
				pci_release_region(pdev, KILN_GPU_BAR_VRAM);
			} else {
				adev->aper_base =
					pci_resource_start(pdev, KILN_GPU_BAR_VRAM);
				adev->aper_size = len;
				dev_info(&pdev->dev,
					 "kiln: VRAM aperture BAR0 0x%llx+0x%llx\n",
					 (u64)adev->aper_base, (u64)adev->aper_size);
			}
		}
	}
	return 0;

err_mmio5:
	pci_release_region(pdev, KILN_GPU_BAR_MMIO);
	return -ENOMEM;
err_mmio2:
	pci_release_region(pdev, KILN_GPU_BAR_DOORBELL);
	return -ENOMEM;
}

/**
 * kiln_gpu_bar_unmap - undo kiln_gpu_bar_map().
 * @adev: device whose BARs were mapped
 */
void kiln_gpu_bar_unmap(struct kiln_gpu_device *adev)
{
	struct pci_dev *pdev = adev->pdev;

	if (adev->vram) {
		pci_iounmap(pdev, adev->vram);
		pci_release_region(pdev, KILN_GPU_BAR_VRAM);
		adev->vram = NULL;
	}
	if (adev->rmmio) {
		int bar = pci_resource_len(pdev, KILN_GPU_BAR_MMIO) ?
			  KILN_GPU_BAR_MMIO : KILN_GPU_BAR_DOORBELL;
		pci_iounmap(pdev, adev->rmmio);
		pci_release_region(pdev, bar);
		adev->rmmio = NULL;
	}
}

/* ---- PCI probe / remove ---- */

/**
 * kiln_gpu_probe - claim and initialise the GPU function.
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
static int kiln_gpu_probe(struct pci_dev *pdev, const struct pci_device_id *id)
{
	struct kiln_gpu_device *adev;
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

	ret = kiln_gpu_bar_map(adev);
	if (ret)
		goto err_disable;

	adev->memsize_reg = kiln_gpu_rreg_nbio(adev,
						 KILN_REG_RCC_CONFIG_MEMSIZE);
	dev_info(&pdev->dev, "kiln: revision 0x%02x, memsize reg 0x%08x\n",
		 adev->revision, adev->memsize_reg);

	ret = kiln_gpu_ip_discovery_read(adev, &adev->ip);
	if (ret)
		goto err_unmap;
	dev_info(&pdev->dev,
		 "kiln: discovery v%u, %u dies, %u IPs, GC base 0x%x MMHUB base 0x%x\n",
		 adev->ip.version, adev->ip.num_dies, adev->ip.num_ips,
		 adev->ip.gc_base, adev->ip.mmhub_base);

	ret = kiln_gpu_gmc_sw_init(adev);
	if (ret)
		goto err_unmap;

	ret = kiln_gpu_gmc_hw_init(adev);
	if (ret)
		goto err_gmc_fini;

	ret = kiln_gpu_gfx_sw_init(adev);
	if (ret)
		goto err_gmc_hw_fini;

	ret = kiln_gpu_gfx_hw_init(adev);
	if (ret)
		goto err_gfx_sw_fini;

	/* The DRM render node is published from probe, not at module load: a node
	 * must exist only while a device is bound.  The publishing step
	 * (kiln_gpu_nodes_register) is deliberately last, so that a failure in
	 * any step below leaves no render node and no /dev/kfd behind. */
	ret = kiln_gpu_drm_init(adev);
	if (ret) {
		dev_err(&pdev->dev,
			"kiln: probe step kiln_gpu_drm_init() failed (%d)\n",
			ret);
		goto err_gfx_hw_fini;
	}

	ret = kiln_gpu_kfd_init(adev);
	if (ret) {
		dev_err(&pdev->dev,
			"kiln: probe step kiln_gpu_kfd_init() failed (%d)\n",
			ret);
		goto err_drm_fini;
	}

	kiln_gpu_kfd_chrdev_bind(adev);

	/* The DRM render node and /dev/kfd.  This is the step that makes the
	 * replacement a loadable *driver* rather than a device-less PCI stub:
	 * without it there is no /dev/dri/renderD128 and no /dev/kfd. */
	ret = kiln_gpu_nodes_register(adev);
	if (ret) {
		dev_err(&pdev->dev,
			"kiln: probe step kiln_gpu_nodes_register() failed: no render node, no /dev/kfd (%d)\n",
			ret);
		goto err_kfd_unbind;
	}

	return 0;

err_kfd_unbind:
	kiln_gpu_kfd_chrdev_unbind(adev);
	kiln_gpu_kfd_fini(adev);
err_drm_fini:
	kiln_gpu_drm_fini(adev);
err_gfx_hw_fini:
	kiln_gpu_gfx_hw_fini(adev);
err_gfx_sw_fini:
	kiln_gpu_gfx_sw_fini(adev);
err_gmc_hw_fini:
	kiln_gpu_gmc_hw_fini(adev);
err_gmc_fini:
	kiln_gpu_gmc_sw_fini(adev);
err_unmap:
	kiln_gpu_bar_unmap(adev);
err_disable:
	pci_disable_device(pdev);
	return ret;
}

/**
 * kiln_gpu_remove - release a claimed GPU function.
 * @pdev: the PCI function being removed
 *
 * Disables framebuffer access on the memory controller, clears GMC software
 * state, unmaps and releases every BAR, and disables the device, in the
 * reverse order of probe.
 */
static void kiln_gpu_remove(struct pci_dev *pdev)
{
	struct kiln_gpu_device *adev = pci_get_drvdata(pdev);

	if (!adev)
		return;
	kiln_gpu_nodes_unregister(adev);
	kiln_gpu_kfd_chrdev_unbind(adev);
	kiln_gpu_mem_reset(adev);
	kiln_gpu_kfd_fini(adev);
	kiln_gpu_drm_fini(adev);
	kiln_gpu_gfx_hw_fini(adev);
	kiln_gpu_gfx_sw_fini(adev);
	kiln_gpu_gmc_hw_fini(adev);
	kiln_gpu_gmc_sw_fini(adev);
	kiln_gpu_bar_unmap(adev);
	pci_disable_device(pdev);
}

static const struct pci_device_id kiln_gpu_pci_tbl[] = {
	{ PCI_DEVICE(KILN_GPU_VENDOR_ID, KILN_GPU_DEVICE_ID_1586) },
	{ 0, }
};
MODULE_DEVICE_TABLE(pci, kiln_gpu_pci_tbl);

static struct pci_driver kiln_gpu_pci_driver = {
	.name		= KILN_GPU_DRV_NAME,
	.id_table	= kiln_gpu_pci_tbl,
	.probe		= kiln_gpu_probe,
	.remove		= kiln_gpu_remove,
};

static int __init kiln_gpu_init(void)
{
	return pci_register_driver(&kiln_gpu_pci_driver);
}

static void __exit kiln_gpu_exit(void)
{
	pci_unregister_driver(&kiln_gpu_pci_driver);
}

module_init(kiln_gpu_init);
module_exit(kiln_gpu_exit);

MODULE_AUTHOR("kiln");
MODULE_DESCRIPTION(KILN_GPU_DESCRIPTION);
MODULE_VERSION(KILN_GPU_DRV_VERSION);
MODULE_LICENSE("GPL");
