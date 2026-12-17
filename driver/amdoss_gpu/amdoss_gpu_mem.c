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
#include "linux/slab.h"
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

/* ---------------------------------------------------------------------------
 * The shared allocation registry.
 *
 * Bookkeeping is deliberately hardware-independent: handle assignment, the
 * mmap_offset encoding and the lookup both surfaces perform are pure integer
 * work, so the host logic build exercises them without a GPU.  The backing
 * pages, which only a kernel build can obtain, sit behind the guard below.
 * ------------------------------------------------------------------------ */

/* A token in its own page-aligned space, with the type bits clear: the render
 * node's mmap can therefore tell a memory token from a doorbell offset, and
 * vm_pgoff is an index this table can resolve. */
static u64 amdoss_gpu_mem_token(u32 slot)
{
	return (u64)(slot + 1) << PAGE_SHIFT;
}

int amdoss_gpu_mem_create(struct amdoss_gpu_device *adev, u64 size, u32 flags,
			  u64 gpu_addr, u32 *handle_out, u64 *mmap_offset_out)
{
	struct amdoss_gpu_mem_object *obj;
	u32 slot;

	if (!adev || !handle_out || !mmap_offset_out || !size)
		return -EINVAL;
	if (size > U64_MAX - (PAGE_SIZE - 1))
		return -EINVAL;

	for (slot = 0; slot < AMDOSS_GPU_MEM_MAX_OBJECTS; slot++)
		if (!adev->mem_objects[slot])
			break;
	if (slot == AMDOSS_GPU_MEM_MAX_OBJECTS)
		return -ENOMEM;

	obj = kzalloc(sizeof(*obj), GFP_KERNEL);
	if (!obj)
		return -ENOMEM;

	obj->size = (size + PAGE_SIZE - 1) & ~((u64)PAGE_SIZE - 1);
	obj->flags = flags;
	obj->handle = ++adev->mem_next_handle;
	obj->slot = slot;
	obj->mmap_offset = amdoss_gpu_mem_token(slot);
	obj->gpu_addr = gpu_addr ? gpu_addr : obj->mmap_offset;

#ifdef AMDOSS_GPU_KERNEL_BUILD
	/* Real, mappable backing: the render node remaps exactly this. */
	{
		dma_addr_t dma = 0;

		obj->backing = dma_alloc_coherent(&adev->pdev->dev, obj->size,
						  &dma, GFP_KERNEL);
		if (!obj->backing) {
			kfree(obj);
			return -ENOMEM;
		}
		obj->phys = (u64)dma;
	}
#endif
	adev->mem_objects[slot] = obj;

	*handle_out = obj->handle;
	*mmap_offset_out = obj->mmap_offset;

	return 0;
}

int amdoss_gpu_mem_destroy(struct amdoss_gpu_device *adev, u32 handle)
{
	u32 i;

	if (!adev || !handle)
		return -EINVAL;

	for (i = 0; i < AMDOSS_GPU_MEM_MAX_OBJECTS; i++) {
		struct amdoss_gpu_mem_object *obj = adev->mem_objects[i];

		if (obj && obj->handle == handle) {
#ifdef AMDOSS_GPU_KERNEL_BUILD
			if (obj->backing)
				dma_free_coherent(&adev->pdev->dev, obj->size,
						  obj->backing, obj->phys);
#endif
			adev->mem_objects[i] = NULL;
			kfree(obj);
			return 0;
		}
	}

	return -EINVAL;
}

int amdoss_gpu_mem_lookup(struct amdoss_gpu_device *adev, u64 mmap_offset,
			  u64 *gpu_addr_out, u64 *size_out, u32 *handle_out)
{
	u32 i;

	if (!adev || !gpu_addr_out || !size_out)
		return -EINVAL;

	/* A doorbell offset (type 3) is not a memory object. */
	if ((mmap_offset & AMDOSS_GPU_MMAP_TYPE_MASK) != AMDOSS_GPU_MMAP_TYPE_MEMORY)
		return -EINVAL;

	for (i = 0; i < AMDOSS_GPU_MEM_MAX_OBJECTS; i++) {
		struct amdoss_gpu_mem_object *obj = adev->mem_objects[i];

		if (obj && obj->mmap_offset == mmap_offset) {
			*gpu_addr_out = obj->gpu_addr;
			*size_out = obj->size;
			if (handle_out)
				*handle_out = obj->handle;
			return 0;
		}
	}

	return -EINVAL;
}

int amdoss_gpu_mem_lookup_handle(struct amdoss_gpu_device *adev, u32 handle,
				 u64 *gpu_addr_out, u64 *size_out)
{
	u32 i;

	if (!adev || !handle)
		return -EINVAL;

	for (i = 0; i < AMDOSS_GPU_MEM_MAX_OBJECTS; i++) {
		struct amdoss_gpu_mem_object *obj = adev->mem_objects[i];

		if (obj && obj->handle == handle) {
			if (gpu_addr_out)
				*gpu_addr_out = obj->gpu_addr;
			if (size_out)
				*size_out = obj->size;
			return 0;
		}
	}

	return -EINVAL;
}

void amdoss_gpu_mem_reset(struct amdoss_gpu_device *adev)
{
	u32 i;

	if (!adev)
		return;

	for (i = 0; i < AMDOSS_GPU_MEM_MAX_OBJECTS; i++) {
		struct amdoss_gpu_mem_object *obj = adev->mem_objects[i];

		if (!obj)
			continue;
#ifdef AMDOSS_GPU_KERNEL_BUILD
		if (obj->backing)
			dma_free_coherent(&adev->pdev->dev, obj->size,
					  obj->backing, obj->phys);
#endif
		kfree(obj);
		adev->mem_objects[i] = NULL;
	}

	adev->mem_next_handle = 0;
}

#ifdef AMDOSS_GPU_KERNEL_BUILD
#include <linux/dma-mapping.h>
#include <linux/mutex.h>

static DEFINE_MUTEX(amdoss_gpu_mem_lock);

/* Map a registry object into a userspace VMA via dma_mmap_coherent() so
 * IOMMU-backed DMA allocations map their true backing pages rather than
 * treating an IOVA as a physical PFN. */
int amdoss_gpu_mem_map_vma(struct amdoss_gpu_device *adev,
			   struct vm_area_struct *vma)
{
	u64 offset, gpu_addr = 0, size = 0;
	unsigned long len;
	u32 h = 0, i;
	void *backing = NULL;
	dma_addr_t dma = 0;
	int ret = -EINVAL;

	if (!adev || !vma)
		return -EINVAL;

	offset = (u64)vma->vm_pgoff << PAGE_SHIFT;
	len = vma->vm_end - vma->vm_start;

	mutex_lock(&amdoss_gpu_mem_lock);
	if (amdoss_gpu_mem_lookup(adev, offset, &gpu_addr, &size, &h) || !h ||
	    !len || len > size)
		goto out_unlock;

	for (i = 0; i < AMDOSS_GPU_MEM_MAX_OBJECTS; i++) {
		struct amdoss_gpu_mem_object *o = adev->mem_objects[i];

		if (o && o->handle == h) {
			backing = o->backing;
			dma = (dma_addr_t)o->phys;
			break;
		}
	}
	if (!backing)
		goto out_unlock;

	/* Reset vm_pgoff to 0 for dma_mmap_coherent (the token was only the
	 * lookup key, not an offset within the allocation). */
	vma->vm_pgoff = 0;
	ret = dma_mmap_coherent(&adev->pdev->dev, vma, backing, dma, len);
out_unlock:
	mutex_unlock(&amdoss_gpu_mem_lock);
	return ret;
}
#endif /* AMDOSS_GPU_KERNEL_BUILD */
