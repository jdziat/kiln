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

/* Kernel-only opaque handle (amdoss_gpu_nodes.c); never dereferenced here, so
 * the shim build needs only the forward declaration. */
struct drm_device;
struct vm_area_struct;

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

/* IP-discovery signatures.  The PSP-published binary header carries upstream
 * BINARY_SIGNATURE; the table header carries "IPDS".  A TMR the PSP has not
 * published yet reads back all-zero or all-ones, so the binary signature is
 * what separates "not ready yet" from "corrupt".
 */
#define AMDOSS_BINARY_SIGNATURE		0x28211407
#define AMDOSS_IP_DISCOVERY_SIGNATURE	0x53445049
#define AMDOSS_GC_TABLE_ID		0x4347

/* How long to wait for the PSP to publish the discovery table (upstream allows
 * up to two seconds for IFWI init) and how often to re-read the TMR.
 */
#define AMDOSS_DISCOVERY_WAIT_US	(2 * 1000 * 1000)
#define AMDOSS_DISCOVERY_POLL_MS	10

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

/*
 * The MEMSIZE and BIF_FB_EN registers live on base-index 2 (segment 2) of
 * NBIO/NBIF, not index 0.  On this family the discovery table reports
 * NBIF base_address[2] = 0xD20; that value is also the documented fallback
 * used for the pre-discovery memsize read, before the table has been parsed.
 */
#define AMDOSS_NBIO_SEG2_DEFAULT_BASE_DWORDS	0xD20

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
 * @nbio_base: NBIO/NBIF register base idx 0 in dwords (0 if absent)
 * @nbio_base2: NBIO/NBIF register base idx 2 in dwords (segment 2)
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
	u32	nbio_base2;
	u32	num_umc;
};

/*
 * amdoss_gpu_nbio_seg2_base - NBIO/NBIF base for the registers that live on
 * base-index 2 (MEMSIZE, BIF_FB_EN).  Falls back to the documented default
 * until the discovery table has supplied NBIF base_address[2].
 */
static inline u32 amdoss_gpu_nbio_seg2_base(const struct amdoss_gpu_ip_info *ip)
{
	return ip->nbio_base2 ? ip->nbio_base2
			      : AMDOSS_NBIO_SEG2_DEFAULT_BASE_DWORDS;
}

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

/*
 * ---------------------------------------------------------------------------
 * Phase 3b of PLAN-driver.md: the GFX IP block, the DRM render node and
 * /dev/kfd, built on the Phase 3a device/GMC state above.  The types and
 * prototypes in this section are the frozen interface: the owners of
 * amdoss_gpu_gfx.c, amdoss_gpu_drm.c, amdoss_gpu_kfd.c and amdoss_gpu_mem.c
 * implement them and may add register/ABI constants in their own headers, but
 * must not change a signature here without a note on the plan.
 *
 * Everything in this section is hardware-independent logic where the kernel
 * is not reachable: address and minor-number arithmetic, table decoding and
 * ioctl argument validation are all plain functions of their arguments, which
 * is what the drv-gpu- userspace unit tests exercise.
 * ---------------------------------------------------------------------------
 */

/* Forward declaration; the definition lives in amdoss_gpu_drm.h. */
struct amdoss_gpu_drm;

/* GFX ring sizing: upstream allocates a 1 MiB GFX ring (256K dwords), page
 * aligned in GPU address space.  The MC (GPU) address the ring lives at is
 * resolved from the ring's VRAM offset through the VRAM aperture. */
#define AMDOSS_GPU_GFX_RING_DWORDS	(256 * 1024)
#define AMDOSS_GPU_GFX_RING_SIZE	(AMDOSS_GPU_GFX_RING_DWORDS * 4)

/**
 * struct amdoss_gpu_gfx - GFX (GC) IP block state.
 *
 * @gc_base: GC register base in dwords, 0 when discovery found no GC entry
 * @gc_hw_id: hardware IP id of the chosen GC entry
 * @gc_instance: instance number of the chosen GC entry
 * @major: GC HCID major version
 * @minor: GC HCID minor version
 * @revision: GC HCID revision
 * @num_se: shader engines, read from the GC hardware configuration
 * @num_rb: raster back-ends, read from the GC hardware configuration
 * @ring_gpu_addr: GFX ring base in GPU (MC) address space, 0 before init
 * @ring_size: GFX ring size in bytes
 * @initialized: true once sw_init has run
 */
struct amdoss_gpu_gfx {
	u32	gc_base;
	u16	gc_hw_id;
	u8	gc_instance;
	u8	major;
	u8	minor;
	u8	revision;
	u32	num_se;
	u32	num_rb;
	u64	ring_gpu_addr;
	u32	ring_size;
	bool	initialized;
};

/* KFD queue slots the driver tracks; upstream sizes one slot per queue a
 * process may create on this device. */
#define AMDOSS_GPU_KFD_MAX_QUEUES	32

/* GPU allocations ALLOC_MEMORY_OF_GPU hands out and MAP/FREE address by
 * handle; upstream needs at least one live allocation per queue plus its
 * kernarg and scratch rings. */
#define AMDOSS_GPU_KFD_MAX_ALLOCS	64

/* Aperture entries GET_PROCESS_APERTURES may report; matches the UAPI's own
 * NUM_OF_SUPPORTED_GPUS so the args struct never overflows. */
#define AMDOSS_GPU_KFD_MAX_APERTURES	7

/**
 * struct amdoss_gpu_kfd_alloc - one ALLOC_MEMORY_OF_GPU allocation.
 * @handle: the handle the UAPI reports and MAP/FREE index with, 0 when free
 * @gpu_va: its base in GPU (MC) address space
 * @size: its size in bytes, page aligned
 * @mapped: true once MAP_MEMORY_TO_GPU accepted it
 */
struct amdoss_gpu_kfd_alloc {
	u32	handle;
	u64	gpu_va;
	u64	size;
	bool	mapped;
};

/**
 * struct amdoss_gpu_kfd_queue - one KFD queue slot.
 * @slot: slot index in struct amdoss_gpu_kfd
 * @type: KFD_IOC_QUEUE_TYPE_* (0 compute, 1 SDMA, 2 compute AQL, 3 SDMA XGMI)
 * @ring_base: ring base in GPU (MC) address space
 * @ring_size: ring size in bytes
 * @doorbell_offset: byte offset of this queue's doorbell within the aperture
 * @wptr_addr: user-mode write pointer address reported to the queue
 * @ctx_save_restore_area_addr: context save/restore area, GPU address
 * @ctx_save_restore_area_size: its size in bytes
 * @active: true while the slot is owned by a live queue
 */
struct amdoss_gpu_kfd_queue {
	u32	slot;
	u32	type;
	u64	ring_base;
	u32	ring_size;
	u32	doorbell_offset;
	u64	wptr_addr;
	u64	ctx_save_restore_area_addr;
	u32	ctx_save_restore_area_size;
	bool	active;
};

/**
 * struct amdoss_gpu_kfd - /dev/kfd state for this device.
 * @num_queues: live queues
 * @scratch_base: compute scratch area base, GPU address
 * @scratch_size: its size in bytes
 * @event_mask: bits of KFD_IOC_EVENT_* currently signalled
 * @queue: queue slots
 * @initialized: true once sw_init has run
 * @vm_acquired: true once AMDKFD_IOC_ACQUIRE_VM bound the process VM
 * @vm_gpu_id: the gpu_id ACQUIRE_VM bound to, valid when @vm_acquired
 * @apertures: the node apertures GET_PROCESS_APERTURES reports, one per node
 * @num_apertures: how many of @apertures are filled in
 * @mem_base: first GPU address handed out by ALLOC_MEMORY_OF_GPU
 * @mem_next: next free GPU address in that same region
 * @mem_bytes: bytes currently allocated out of @mem_base
 * @next_handle: the next handle to hand out; handles start at 1, 0 is invalid
 * @num_allocs: live entries of @allocs
 * @mem_map_count: how many allocations MAP_MEMORY_TO_GPU has mapped
 * @allocs: the live allocations MAP/FREE index by handle
 * (the fields above are append-only extensions: every field of this struct
 * that existed before them keeps its offset, so the kernel/host split stays
 * one ABI);
 */
struct amdoss_gpu_kfd {
	u32	num_queues;
	u64	scratch_base;
	u64	scratch_size;
	u64	event_mask;
	struct amdoss_gpu_kfd_queue queue[AMDOSS_GPU_KFD_MAX_QUEUES];
	bool	initialized;

	/* ---- append-only, added with the 8-command dispatch ---- */
	bool	vm_acquired;
	u32	vm_gpu_id;
	struct {
		u64	base;
		u64	limit;
	} apertures[AMDOSS_GPU_KFD_MAX_APERTURES];
	u32	num_apertures;
	u64	mem_base;
	u64	mem_next;
	u64	mem_bytes;
	u32	next_handle;
	u32	num_allocs;
	u32	mem_map_count;
	struct amdoss_gpu_kfd_alloc allocs[AMDOSS_GPU_KFD_MAX_ALLOCS];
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
/* ---------------------------------------------------------------------------
 * Shared GPU memory registry (amdoss_gpu_mem.c).
 *
 * One table, consulted by both surfaces: the KFD node (which hands userspace a
 * handle and an mmap_offset) and the DRM render node (whose .mmap resolves that
 * mmap_offset).  Keeping it here means a KFD allocation is mappable through the
 * render node it was not even issued on, which is exactly the cycle the
 * userspace harness performs.
 *
 * The mmap_offset encoding is the one the KFD node already used for doorbells:
 *   bits 63:62  object type (0 = memory allocation, 3 = doorbell)
 *   bits 61:46  gpu_id
 *   bits 45:0   byte offset of the object
 * ------------------------------------------------------------------------ */
#define AMDOSS_GPU_MEM_MAX_OBJECTS	64

/* The mmap_offset type field (bits 63:62).  Type 0 is a memory allocation, and
 * is the value this registry hands out; type 3 is a KFD doorbell, a different
 * object class the same node publishes. */
#define AMDOSS_GPU_MMAP_TYPE_SHIFT	62
#define AMDOSS_GPU_MMAP_TYPE_MASK	(3ULL << AMDOSS_GPU_MMAP_TYPE_SHIFT)
#define AMDOSS_GPU_MMAP_TYPE_MEMORY	0ULL
#define AMDOSS_GPU_MMAP_OFFSET_MASK	((1ULL << 46) - 1)
#define AMDOSS_GPU_MMAP_FLAG_SYSTEM	0x1
#define AMDOSS_GPU_MMAP_FLAG_VRAM	0x2

/* One live allocation.  @gpu_addr is the GPU-visible address the KFD ioctl
 * reports; @size is rounded up to a page; @flags carries the SYSTEM/VRAM
 * choice the caller asked for. */
struct amdoss_gpu_mem_object {
	u64	size;
	u64	gpu_addr;	/* GPU-visible address reported to the caller */
	u64	mmap_offset;	/* page-aligned token the render node mmaps */
	u64	phys;		/* kernel-only: backing allocation's device addr */
	void	*backing;	/* kernel-only: what must be freed */
	u32	flags;
	u32	handle;
	u32	slot;
};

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

	/* Phase 3b state.  @gfx is filled even when probe is gated, because the
	 * discovery decode is hardware-independent; @drm is NULL until the DRM
	 * render node is registered, and only amdoss_gpu_drm.c dereferences it. */
	struct amdoss_gpu_gfx	gfx;
	struct amdoss_gpu_kfd	kfd;
	struct amdoss_gpu_drm	*drm;
	u32			render_minor;
	/* Kernel-only: the registered DRM device behind /dev/dri/renderD128,
	 * NULL until amdoss_gpu_nodes_register() succeeds. */
	struct drm_device	*drm_dev;

	/* The shared allocation registry (amdoss_gpu_mem.c).  Both the KFD node
	 * and the render node reach it, which is what lets an allocation made on
	 * /dev/kfd be mapped on the render node's fd. */
	struct amdoss_gpu_mem_object	*mem_objects[AMDOSS_GPU_MEM_MAX_OBJECTS];
	u32			mem_next_handle;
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

/* ---- BAR / VRAM / GART address maths (defined in amdoss_gpu_mem.c) ---- */
/* The byte offset inside the BAR0 aperture of a GPU (MC) address, or U64_MAX
 * when the address is not in the aperture.  Pure arithmetic: a checker does
 * not need a device. */
u64 amdoss_gpu_bar_offset(u64 gpu_addr, u64 aper_base, u64 aper_size);
/* MFENCE-free helper: byte offset of a dword register within the MMIO mapping
 * for an IP instance whose base is @ip_base_dwords dwords into the mapping. */
u64 amdoss_gpu_reg_offset(u64 ip_base_dwords, u32 reg_dwords);

/* ---- GFX IP block (defined in amdoss_gpu_gfx.c) ---- */
/* Select the GC entry of the discovery table and copy it into @out. */
int amdoss_gpu_gfx_find(struct amdoss_gpu_device *adev, struct amdoss_gpu_gfx *out);
/* GRBM_STATUS: bit 31 (GRBM_STATUS__GUI_ACTIVE / busy) report idle/busy. */
bool amdoss_gpu_gfx_grbm_busy(u32 grbm_status);
/* Resolve a GFX ring's GPU address from its VRAM byte offset through BAR0.
 * (Defined in amdoss_gpu_mem.c with the other address maths.) */
int amdoss_gpu_gfx_ring_gpu_addr(struct amdoss_gpu_device *adev, u64 ring_vram_offset,
				 u64 *out_gpu_addr);
int amdoss_gpu_gfx_sw_init(struct amdoss_gpu_device *adev);
int amdoss_gpu_gfx_hw_init(struct amdoss_gpu_device *adev);
void amdoss_gpu_gfx_hw_fini(struct amdoss_gpu_device *adev);
void amdoss_gpu_gfx_sw_fini(struct amdoss_gpu_device *adev);

/* ---- DRM render node (defined in amdoss_gpu_drm.c) ---- */
/* DRM_MINOR_RENDER + index; the render node is renderD<this number>. */
u32 amdoss_gpu_drm_render_minor(int index);
int amdoss_gpu_drm_init(struct amdoss_gpu_device *adev);
void amdoss_gpu_drm_fini(struct amdoss_gpu_device *adev);

/* ---- node registration (defined in amdoss_gpu_nodes.c, kernel-only) ---- */
/* Create the DRM render node (/dev/dri/renderD128) and /dev/kfd for @adev.
 * Runs from probe; returns 0 or a negative errno and leaves no node behind on
 * failure.  unregister() is its exact inverse and runs from remove. */
int amdoss_gpu_nodes_register(struct amdoss_gpu_device *adev);
void amdoss_gpu_nodes_unregister(struct amdoss_gpu_device *adev);

/* ---- /dev/kfd (defined in amdoss_gpu_kfd.c) ---- */
/* First free queue slot, 0..AMDOSS_GPU_KFD_MAX_QUEUES-1, or -ENOSPC. */
int amdoss_gpu_kfd_find_slot(struct amdoss_gpu_kfd *kfd, u32 *out_slot);
/* Validate a queue request and, when valid, take the next free slot. */
int amdoss_gpu_kfd_queue_create(struct amdoss_gpu_kfd *kfd,
				const struct amdoss_gpu_kfd_queue *req, u32 *out_slot);
int amdoss_gpu_kfd_queue_destroy(struct amdoss_gpu_kfd *kfd, u32 slot);
/* Compute-scratch layout: base aligned up to the wave size, size per CU. */
int amdoss_gpu_kfd_scratch_layout(u64 base, u32 num_cu, u64 *out_base, u64 *out_size);

/* ---- the AMDKFD_IOC_* command surface (pure, host-testable) -------------
 *
 * amdoss_gpu_kfd.c decodes and answers the eight AMDKFD_IOC_* commands the
 * validation suite drives.  These helpers are the whole decision, with no
 * kernel dependency, so tests/drv-gpu-kfd.c exercises them against the shim
 * and tools/check-kfd-ioctls.sh joins them against the UAPI header.
 *
 * None of them fabricates a result: each answers 0 only when the state it
 * reads says yes, and a defined negative errno (-ENOTTY for a command this
 * driver does not implement, -EINVAL for a malformed one, -ENODEV/-ENOSPC/
 * -ENOMEM for one the device state refuses) otherwise.
 */

/* Number of AMDKFD_IOC_* commands this driver decodes; the table and the
 * kernel switch must both agree with it. */
#define AMDOSS_GPU_KFD_IOCTL_COUNT	8

/* The one entry per command the checkers read: the _IOC nr and the UAPI name.
 * Valid for 0 <= i < AMDOSS_GPU_KFD_IOCTL_COUNT. */
struct amdoss_gpu_kfd_ioctl {
	u32		number;		/* the AMDKFD_IOC_* _IOC nr */
	const char	*uapi_name;	/* the UAPI macro, for the checker */
};
const struct amdoss_gpu_kfd_ioctl *
amdoss_gpu_kfd_ioctl_entry(u32 index);

/* The export tests/drv-gpu-kfd.c and the checker join against the UAPI: the
 * numbers this driver decodes, in the same order as the table above. */
extern const struct amdoss_gpu_kfd_ioctl
	amdoss_gpu_kfd_ioctl_table[AMDOSS_GPU_KFD_IOCTL_COUNT];
extern const u32 amdoss_gpu_kfd_ioctl_numbers[AMDOSS_GPU_KFD_IOCTL_COUNT];

/* Decode cmd against the eight commands above: 0 when some handler answers
 * it, -ENOTTY when the driver does not decode it, -EINVAL when it does but
 * carries no argument.  Pure: it reads @cmd alone. */
int amdoss_gpu_kfd_ioctl_implements(u32 cmd);

/* AMDKFD_IOC_GET_PROCESS_APERTURES: fill @kfd->apertures with the node
 * windows this device exposes and set @kfd->num_apertures.  0, or -ENODEV
 * when the device is not initialised (there is no aperture to report). */
int amdoss_gpu_kfd_get_process_apertures(struct amdoss_gpu_device *adev);

/* AMDKFD_IOC_ACQUIRE_VM: bind the process to @gpu_id once.  0, -EINVAL for a
 * gpu_id no node answers. */
int amdoss_gpu_kfd_acquire_vm(struct amdoss_gpu_kfd *kfd, u32 gpu_id);

/* AMDKFD_IOC_ALLOC_MEMORY_OF_GPU: hand out @size bytes from the device's
 * GPU-address region and report the address in @out_gpu_va.  0, -EINVAL for
 * a zero/unaligned @size, -ENOMEM when the region cannot satisfy it. */
int amdoss_gpu_kfd_alloc_memory_of_gpu(struct amdoss_gpu_kfd *kfd,
				       const struct amdoss_gpu_gmc *gmc,
				       u64 size, u64 *out_gpu_va,
				       u32 *out_handle);

/* AMDKFD_IOC_MAP_MEMORY_TO_GPU: map the allocation @handle names.  0,
 * -EINVAL for handle 0, -ENOENT for a handle ALLOC never handed out. */
int amdoss_gpu_kfd_map_memory_to_gpu(struct amdoss_gpu_kfd *kfd, u32 handle);

/* AMDKFD_IOC_FREE_MEMORY_OF_GPU: return the allocation @handle names.  0,
 * -EINVAL for handle 0, -ENOENT for a handle ALLOC never handed out. */
int amdoss_gpu_kfd_free_memory_of_gpu(struct amdoss_gpu_kfd *kfd, u32 handle);

/* AMDKFD_IOC_SET_SCRATCH_BACKING_VA: this driver decodes it but the suite
 * does not drive it; -EOPNOTSUPP until a user really asks for it. */
int amdoss_gpu_kfd_set_scratch_backing_va(struct amdoss_gpu_kfd *kfd,
					  u64 va_addr, u32 gpu_id);

/* Kernel-only node registration/teardown, implemented inside the
 * AMDOSS_GPU_KERNEL_BUILD blocks of amdoss_gpu_drm.c and amdoss_gpu_kfd.c and
 * called only from the PCI probe/remove path. */
#ifdef AMDOSS_GPU_KERNEL_BUILD
int amdoss_gpu_drm_register(struct amdoss_gpu_device *adev);
void amdoss_gpu_drm_unregister(struct amdoss_gpu_device *adev);
int amdoss_gpu_kfd_register(struct amdoss_gpu_device *adev);
void amdoss_gpu_kfd_unregister(struct amdoss_gpu_device *adev);
#endif
int amdoss_gpu_kfd_init(struct amdoss_gpu_device *adev);
void amdoss_gpu_kfd_fini(struct amdoss_gpu_device *adev);

int  amdoss_gpu_mem_create(struct amdoss_gpu_device *adev, u64 size, u32 flags,
			   u64 gpu_addr, u32 *handle_out, u64 *mmap_offset_out);
int  amdoss_gpu_mem_destroy(struct amdoss_gpu_device *adev, u32 handle);
int  amdoss_gpu_mem_lookup(struct amdoss_gpu_device *adev, u64 mmap_offset,
			   u64 *gpu_addr_out, u64 *size_out, u32 *handle_out);
int  amdoss_gpu_mem_lookup_handle(struct amdoss_gpu_device *adev, u32 handle,
				  u64 *gpu_addr_out, u64 *size_out);
int  amdoss_gpu_mem_map_vma(struct amdoss_gpu_device *adev,
			    struct vm_area_struct *vma);
void amdoss_gpu_mem_reset(struct amdoss_gpu_device *adev);

#endif /* __AMDOSS_GPU_H__ */
