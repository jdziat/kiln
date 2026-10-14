/* SPDX-License-Identifier: MIT */
/*
 * tests/drv-gpu-address.c - userspace unit test for the hardware-independent
 * address maths of the amdoss GPU module (PLAN-driver.md Phase 3b).
 *
 * The three functions under test are pure arithmetic over a struct
 * amdoss_gpu_device that this test fills on the stack: no GPU, no kernel and
 * no hardware is needed, which is exactly why they live in amdoss_gpu_mem.c
 * rather than in the kernel-only probe path.
 */
#include "amdoss_shim.h"
#include "amdoss_gpu.h"
#include "linux/kernel.h"

/* A plausible BAR0 aperture: 256 MiB at MC 0x100000000, VRAM beginning there. */
#define APER_BASE	0x100000000ULL
#define APER_SIZE	0x10000000ULL

int main(void)
{
	struct amdoss_gpu_device adev;
	u64 off = 0;
	int rc;

	adev.aper_base = APER_BASE;
	adev.aper_size = APER_SIZE;
	adev.gmc.vram_start = APER_BASE;

	/* ---- amdoss_gpu_bar_offset: the half-open aperture ---- */

	/* The first address of the aperture is at offset 0. */
	amdoss_check(amdoss_gpu_bar_offset(APER_BASE, APER_BASE, APER_SIZE) == 0,
		     "bar_offset of the aperture base is 0");

	/* The last byte of the aperture is inside it: offset aper_size-1. */
	amdoss_check(amdoss_gpu_bar_offset(APER_BASE + APER_SIZE - 1, APER_BASE, APER_SIZE)
		     == APER_SIZE - 1,
		     "bar_offset of the last byte is aper_size-1");

	/* One byte past the end is outside: the aperture is half-open. */
	amdoss_check(amdoss_gpu_bar_offset(APER_BASE + APER_SIZE, APER_BASE, APER_SIZE)
		     == U64_MAX,
		     "bar_offset one byte past the end is U64_MAX");

	/* An empty aperture contains nothing, so even its own base is outside. */
	amdoss_check(amdoss_gpu_bar_offset(APER_BASE, APER_BASE, 0) == U64_MAX,
		     "bar_offset with aper_size 0 is U64_MAX");
	amdoss_check(amdoss_gpu_bar_offset(0, APER_BASE, 0) == U64_MAX,
		     "bar_offset with aper_size 0 at address 0 is U64_MAX");

	/* An address below the aperture must not wrap into a valid offset. */
	amdoss_check(amdoss_gpu_bar_offset(APER_BASE - 1, APER_BASE, APER_SIZE) == U64_MAX,
		     "bar_offset below aper_base is U64_MAX");
	amdoss_check(amdoss_gpu_bar_offset(0, APER_BASE, APER_SIZE) == U64_MAX,
		     "bar_offset of address 0 below aper_base is U64_MAX");

	/* A middle address maps to its distance from the base. */
	amdoss_check(amdoss_gpu_bar_offset(APER_BASE + 0x4000, APER_BASE, APER_SIZE)
		     == 0x4000,
		     "bar_offset in the middle of the aperture");

	/* ---- amdoss_gpu_reg_offset: dwords to bytes ---- */

	amdoss_check(amdoss_gpu_reg_offset(0, 0) == 0,
		     "reg_offset for the zero base and zero register is 0");
	amdoss_check(amdoss_gpu_reg_offset(0, 0x00c3) == 0x30c,
		     "reg_offset of NBIO RCC_CONFIG_MEMSIZE (0xc3) is 0x30c");
	amdoss_check(amdoss_gpu_reg_offset(0x4000, 0x10) == 0x10040,
		     "reg_offset adds the base in dwords then scales by 4");
	amdoss_check(amdoss_gpu_reg_offset(0xffffffffULL, 3) == 0x400000008ULL,
		     "reg_offset does not overflow a 32-bit base");

	/* ---- amdoss_gpu_gfx_ring_gpu_addr: VRAM offset -> MC address ---- */

	/* An in-aperture ring resolves to vram_start + offset. */
	off = 0;
	rc = amdoss_gpu_gfx_ring_gpu_addr(&adev, 0x1000, &off);
	amdoss_check(rc == 0 && off == APER_BASE + 0x1000,
		     "ring_gpu_addr resolves an in-aperture VRAM offset");

	/* Offset 0 is VRAM start, still inside the aperture. */
	off = 0;
	rc = amdoss_gpu_gfx_ring_gpu_addr(&adev, 0, &off);
	amdoss_check(rc == 0 && off == APER_BASE,
		     "ring_gpu_addr at VRAM offset 0 gives the VRAM base");

	/* A NULL output pointer is caller error. */
	amdoss_check(amdoss_gpu_gfx_ring_gpu_addr(&adev, 0x1000, NULL) == -EINVAL,
		     "ring_gpu_addr with NULL out returns -EINVAL");

	/* A ring past the end of the aperture is unreachable. */
	off = 0;
	rc = amdoss_gpu_gfx_ring_gpu_addr(&adev, APER_SIZE, &off);
	amdoss_check(rc == -EINVAL,
		     "ring_gpu_addr past the aperture end returns -EINVAL");
	rc = amdoss_gpu_gfx_ring_gpu_addr(&adev, APER_SIZE + 0x1000, &off);
	amdoss_check(rc == -EINVAL,
		     "ring_gpu_addr well past the aperture returns -EINVAL");

	/* With vram_start unset the aperture base is the anchor, as probe has it
	 * before gmc_sw_init runs. */
	adev.gmc.vram_start = 0;
	off = 0;
	rc = amdoss_gpu_gfx_ring_gpu_addr(&adev, 0x2000, &off);
	amdoss_check(rc == 0 && off == APER_BASE + 0x2000,
		     "ring_gpu_addr falls back to aper_base when vram_start is 0");
	adev.gmc.vram_start = APER_BASE;

	/* A zero-size aperture makes every ring unreachable. */
	adev.aper_size = 0;
	off = 0;
	rc = amdoss_gpu_gfx_ring_gpu_addr(&adev, 0x1000, &off);
	amdoss_check(rc == -EINVAL,
		     "ring_gpu_addr with aper_size 0 returns -EINVAL");
	adev.aper_size = APER_SIZE;

	/* A NULL device is caller error, not a crash. */
	amdoss_check(amdoss_gpu_gfx_ring_gpu_addr(NULL, 0x1000, &off) == -EINVAL,
		     "ring_gpu_addr with NULL adev returns -EINVAL");

	return amdoss_summary();
}
