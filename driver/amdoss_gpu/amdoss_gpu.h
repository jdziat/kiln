/* SPDX-License-Identifier: MIT */
/*
 * amdoss_gpu.h - device structure and interfaces for the amdoss GPU driver.
 *
 * Phase 3a of PLAN-driver.md: PCI probe, BAR discovery and mapping, and
 * GMC/VRAM bring-up, all in code this project owns.  No kernel source is
 * vendored here; the struct layouts and register offsets below are the
 * documented AMD IP-discovery and NBIO/MMHUB register definitions, published
 * upstream in drivers/gpu/drm/amd/include/{discovery.h,asic_reg/...}.
 *
 * Phase 3b builds on this header: it adds the GFX IP block, the DRM render
 * node and /dev/kfd on top of struct amdoss_gpu_device and its GMC state.
 *
 * Nothing in this file touches hardware; probe does, and probe only runs when
 * the module is bound to 1002:1586 - which this project gates on the person's
 * display decision.
 */
#ifndef __AMDOSS_GPU_H__
#define __AMDOSS_GPU_H__

#include <linux/pci.h>
#include <linux/types.h>

#define AMDOSS_GPU_VENDOR_ID		0x1002
#define AMDOSS_GPU_DEVICE_ID_1586	0x1586
#define AMDOSS_GPU_DRV_NAME		"amdoss_gpu"
#define AMDOSS_GPU_DRV_VERSION		"amdoss-gpu-0.1"

/* Module signature and provenance, reported by modinfo. */
#define AMDOSS_GPU_DESCRIPTION \
	"amdoss GPU bring-up: PCI probe, BAR mapping, GMC/VRAM (Phase 3a)"

/*
 * BAR assignment measured on this workstation for 0000:c5:00.0:
 *   BAR0 - 2 GiB prefetchable   - VRAM aperture (framebuffer / visible VRAM)
 *   BAR2 - 256 MiB prefetchable - doorbell / non-VRAM aperture
 *   BAR4 - 256 B I/O            - legacy I/O
 *   BAR5 - 1 MiB non-prefetchable - MMIO register aperture
 * amdgpu uses BAR5 for registers on Bonaire and later; the same layout is
 * asserted here rather than assumed, and probe falls back to BAR2 if a future
 * board differs.
 */
enum amdoss_gpu_bar {
	AMDOSS_GPU_BAR_VRAM	= 0,
	AMDOSS_GPU_BAR_DOORBELL	= 2,
	AMDOSS_GPU_BAR_IO	= 4,
	AMDOSS_GPU_BAR_MMIO	= 5,
	AMDOSS_GPU_BAR_MAX	= 6,
};

/* IP-discovery binary header signature ("IPDS" little-endian) and table ids. */
#define AMDOSS_IP_DISCOVERY_SIGNATURE	0x53445049
#define AMDOSS_GC_TABLE_ID		0x4347

/* The discovery TMR sits this far below the top of VRAM. */
#define AMDOSS_DISCOVERY_TMR_OFFSET	(64 * 1024)
#define AMDOSS_DISCOVERY_TMR_SIZE	(10 * 1024)
#define AMDOSS_IP_DISCOVERY_MAX_DIES	16

/* AMD hardware IP ids we care about for bring-up (upstream soc15_hw_ip.h). */
#define AMDOSS_GC_HWID			11
#define AMDOSS_MMHUB_HWID		34
#define AMDOSS_NBIF_HWID		108
#define AMDOSS_UMC_HWID			150

/* Register base indices (upstream *_BASE_IDX definitions). */
#define AMDOSS_NBIO_BASE_IDX		2
#define AMDOSS_MMHUB_BASE_IDX		0

/*
 * The IP-discovery binary must be located before the discovery tables that
 * name each IP's register base are known, so the very first NBIO register
 * access uses this default base (instance 0 of NBIO/NBIF on this family
 * reports base 0).  Parsed bases override it once available.
 */
#define AMDOSS_NBIO_DEFAULT_BASE_DWORDS	0

/* Register dword offsets relative to their IP base. */
#define AMDOSS_REG_RCC_CONFIG_MEMSIZE		0x00c3 /* NBIO, base idx 2    */
#define AMDOSS_REG_BIF_FB_EN			0x0100 /* NBIO, base idx 2    */
#define AMDOSS_REG_MMMC_VM_FB_LOCATION_BASE	0x0554 /* MMHUB, base idx 0   */
#define AMDOSS_REG_MMMC_VM_FB_LOCATION_TOP	0x0555 /* MMHUB, base idx 0   */
#define AMDOSS_REG_MMMC_VM_FB_OFFSET		0x04c7 /* MMHUB, base idx 0   */

#define AMDOSS_FB_LOCATION_MASK			0x00ffffffULL
#define AMDOSS_FB_LOCATION_SHIFT		24
#define AMDOSS_MEMSIZE_UNIT_SHIFT		20 /* register value is in MiB */

/* Address-space limits shared with the upstream GMC code. */
#define AMDOSS_GMC_HOLE_START			0x0000800000000000ULL
#define AMDOSS_GMC_DEFAULT_GART_SIZE		(512ULL << 20)
#define AMDOSS_GMC_MAX_VRAM_SIZE		(64ULL << 40)
#define AMDOSS_GMC_PAGE_SIZE			PAGE_SIZE

/**
 * struct amdoss_gpu_ip_entry - one IP instance found in the discovery table.
 * @hw_id: AMD hardware IP id (AMDOSS_*_HWID)
 * @instance: instance number of that IP
 * @major: HCID major version
 * @minor: HCID minor version
 * @revision: HCID revision
 * @num_base_address: entries valid in @base_address
 * @base_address: register base per base-index, in dwords
 */
struct amdoss_gpu_ip_entry {
	u16	hw_id;
	u8	instance;
	u8	major;
	u8	minor;
	u8	revision;
	u8	num_base_address;
	u32	base_address[8];
};

/**
 * struct amdoss_gpu_ip_info - decoded discovery data for this device.
 * @version: IP-discovery table version
 * @num_dies: number of dies described
 * @num_ips: number of IP entries decoded into @ip
 * @ip: decoded IP entries (bounded by AMDOSS_GPU_MAX_IP)
 * @gc_base: GC register base in dwords (0 if absent)
 * @mmhub_base: MMHUB register base in dwords (0 if absent)
 * @nbio_base: NBIO/NBIF register base in dwords (0 if absent)
 * @num_umc: number of UMC instances (VRAM channels)
 */
#define AMDOSS_GPU_MAX_IP	128
struct amdoss_gpu_ip_info {
	u16	version;
	u16	num_dies;
	u32	num_ips;
	struct amdoss_gpu_ip_entry ip[AMDOSS_GPU_MAX_IP];
	u32	gc_base;
	u32	mmhub_base;
	u32	nbio_base;
	u32	num_umc;
};

/**
 * struct amdoss_gpu_gmc - GMC (graphics memory controller) state.
 *
 * The field set and ordering mirror upstream struct amdgpu_gmc for the parts
 * bring-up needs: sizes, the VRAM aperture, the GART window, and the MC
 * address mask.  Filled by amdoss_gpu_gmc_sw_init().
 *
 * @mc_vram_size: total VRAM as reported by the memory-size register
 * @real_vram_size: VRAM usable after limits
 * @visible_vram_size: VRAM reachable through the PCI aperture
 * @aper_base: BAR0 aperture base
 * @aper_size: BAR0 aperture size
 * @vram_start: vram_start..vram_end is the VRAM range in MC address space
 * @vram_end: see @vram_start
 * @fb_start: framebuffer range, equal to VRAM on a single-node device
 * @fb_end: see @fb_start
 * @gart_start: gart_start..gart_end is the GTT window in MC address space
 * @gart_end: see @gart_start
 * @gart_size: size of the GTT window
 * @gart_table_size: bytes of page tables needed for @gart_size
 * @gart_num_pages: GPU pages in the GTT window
 * @mc_mask: MC address mask (bits available to the memory controller)
 * @vram_type: VRAM type id from discovery, 0 when unknown
 * @vram_width: VRAM bus width in bits from discovery, 0 when unknown
 * @vram_vendor: VRAM vendor id from discovery, 0 when unknown
 * @num_umc: UMC instances backing VRAM
 * @initialized: true once sw_init has run
 */
struct amdoss_gpu_gmc {
	u64	mc_vram_size;
	u64	real_vram_size;
	u64	visible_vram_size;
	u64	aper_base;
	u64	aper_size;
	u64	vram_start;
	u64	vram_end;
	u64	fb_start;
	u64	fb_end;
	u64	gart_start;
	u64	gart_end;
	u64	gart_size;
	u64	gart_table_size;
	u32	gart_num_pages;
	u64	mc_mask;
	u32	vram_type;
	u32	vram_width;
	u32	vram_vendor;
	u32	num_umc;
	bool	initialized;
};

/**
 * struct amdoss_gpu_device - the driver's per-device state.
 *
 * This is the structure Phase 3b extends with the GFX IP block, the render
 * node and /dev/kfd; every field below is stable for that use.
 *
 * @pdev: PCI function this device was probed from
 * @rmmio: mapped MMIO register aperture (BAR5, or BAR2 fallback)
 * @rmmio_base: physical base of @rmmio
 * @rmmio_size: size of @rmmio
 * @vram: mapped VRAM aperture (BAR0), NULL when not mapped
 * @aper_base: physical base of @vram
 * @aper_size: size of @vram
 * @ip: decoded IP-discovery data for this device
 * @gmc: GMC/VRAM state
 * @memsize_reg: raw value read from the NBIO memory-size register
 * @revision: PCI revision id
 * @is_apu: true when the device is an APU (integrated GPU)
 */
struct amdoss_gpu_device {
	struct pci_dev		*pdev;
	void __iomem		*rmmio;
	resource_size_t		rmmio_base;
	resource_size_t		rmmio_size;
	void __iomem		*vram;
	resource_size_t		aper_base;
	resource_size_t		aper_size;
	struct amdoss_gpu_ip_info	ip;
	struct amdoss_gpu_gmc	gmc;
	u32			memsize_reg;
	u8			revision;
	bool			is_apu;
};

/* ---- register access (defined in amdoss_gpu_drv.c) ---- */
u32 amdoss_gpu_rreg(struct amdoss_gpu_device *adev, u32 reg);
void amdoss_gpu_wreg(struct amdoss_gpu_device *adev, u32 reg, u32 value);
u32 amdoss_gpu_rreg_ip(struct amdoss_gpu_device *adev, u32 ip_base_dwords,
		       u32 reg_dwords);
void amdoss_gpu_wreg_ip(struct amdoss_gpu_device *adev, u32 ip_base_dwords,
			u32 reg_dwords, u32 value);
u32 amdoss_gpu_rreg_nbio(struct amdoss_gpu_device *adev, u32 reg_dwords);
int amdoss_gpu_vram_read(struct amdoss_gpu_device *adev, u64 offset,
			 void *dst, size_t len);
int amdoss_gpu_vram_write(struct amdoss_gpu_device *adev, u64 offset,
			  const void *src, size_t len);

/* ---- IP discovery (defined in amdoss_gpu_discovery.c) ---- */
int amdoss_gpu_ip_discovery_parse(const u8 *bin, size_t len,
				  struct amdoss_gpu_ip_info *out);
int amdoss_gpu_ip_discovery_read(struct amdoss_gpu_device *adev,
				 struct amdoss_gpu_ip_info *out);

/* ---- GMC / VRAM bring-up (defined in amdoss_gpu_gmc.c) ---- */
u64 amdoss_gpu_gmc_size_from_memsize(u32 memsize_reg);
int amdoss_gpu_gmc_size_from_discovery(struct amdoss_gpu_device *adev,
				       u64 *out_size, u32 *out_umc);
void amdoss_gpu_gmc_vram_location(struct amdoss_gpu_gmc *gmc, u64 base);
void amdoss_gpu_gmc_gart_location(struct amdoss_gpu_gmc *gmc);
int amdoss_gpu_gmc_sw_init(struct amdoss_gpu_device *adev);
void amdoss_gpu_gmc_sw_fini(struct amdoss_gpu_device *adev);
int amdoss_gpu_gmc_hw_init(struct amdoss_gpu_device *adev);
void amdoss_gpu_gmc_hw_fini(struct amdoss_gpu_device *adev);

/* ---- device setup/teardown (defined in amdoss_gpu_drv.c) ---- */
int amdoss_gpu_bar_map(struct amdoss_gpu_device *adev);
void amdoss_gpu_bar_unmap(struct amdoss_gpu_device *adev);

#endif /* __AMDOSS_GPU_H__ */
