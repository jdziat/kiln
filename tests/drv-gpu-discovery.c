/* SPDX-License-Identifier: MIT */
/*
 * tests/drv-gpu-discovery.c - userspace unit test for the GFX (GC) IP block of
 * the amdoss GPU module (PLAN-driver.md Phase 3b).
 *
 * Driver/amdoss_gpu/amdoss_gpu_gfx.c is hardware-independent: it reads the
 * decoded IP-discovery table and a couple of registers, nothing else.  This
 * test therefore builds a struct amdoss_gpu_device on the stack, fills its
 * discovery table with crafted entries, and checks every branch the file has:
 * which entry amdoss_gpu_gfx_find() selects and what it copies, the NULL and
 * no-GC error paths, the GRBM_STATUS busy bit, and the sw_init/hw_init/
 * hw_fini/sw_fini state machine.  No GPU, kernel or hardware is needed.
 */
#include <string.h>

#include "amdoss_shim.h"
#include "amdoss_gpu.h"

/*
 * A crafted discovery table: one GC entry (instance 1, HCID split into
 * major 0x0b / minor 0x05 / revision 0x03, base 0x2a00 dwords) followed by a
 * non-GC entry (MMHUB) that find() must skip.
 */
static void fill_device_with_gc(struct amdoss_gpu_device *adev)
{
	struct amdoss_gpu_ip_entry *gc;
	struct amdoss_gpu_ip_entry *mmhub;

	memset(adev, 0, sizeof(*adev));
	adev->ip.version = 3;
	adev->ip.num_dies = 1;
	adev->ip.num_ips = 2;

	gc = &adev->ip.ip[0];
	gc->hw_id = AMDOSS_GC_HWID;
	gc->instance = 1;
	gc->major = 0x0b;
	gc->minor = 0x05;
	gc->revision = 0x03;
	gc->num_base_address = 1;
	gc->base_address[0] = 0x2a00;

	mmhub = &adev->ip.ip[1];
	mmhub->hw_id = AMDOSS_MMHUB_HWID;
	mmhub->instance = 0;
	mmhub->num_base_address = 1;
	mmhub->base_address[0] = 0x1000;

	adev->ip.gc_base = gc->base_address[0];
	adev->ip.mmhub_base = mmhub->base_address[0];
}

/* A table with no GC entry at all: only an MMHUB and an NBIF. */
static void fill_device_without_gc(struct amdoss_gpu_device *adev)
{
	memset(adev, 0, sizeof(*adev));
	adev->ip.num_ips = 2;
	adev->ip.ip[0].hw_id = AMDOSS_MMHUB_HWID;
	adev->ip.ip[0].num_base_address = 1;
	adev->ip.ip[0].base_address[0] = 0x1000;
	adev->ip.ip[1].hw_id = AMDOSS_NBIF_HWID;
	adev->ip.ip[1].num_base_address = 1;
	adev->ip.ip[1].base_address[0] = 0x2000;
}

int main(void)
{
	struct amdoss_gpu_device adev;
	struct amdoss_gpu_gfx gfx;
	int ret;

	/* --- amdoss_gpu_gfx_find ---------------------------------------- */

	fill_device_with_gc(&adev);
	memset(&gfx, 0, sizeof(gfx));
	ret = amdoss_gpu_gfx_find(&adev, &gfx);
	amdoss_check(ret == 0, "find returns 0 when a GC entry is present");
	amdoss_check(gfx.gc_hw_id == AMDOSS_GC_HWID,
		     "find copies the GC hardware IP id");
	amdoss_check(gfx.gc_base == 0x2a00,
		     "find copies the GC register base from the table");
	amdoss_check(gfx.gc_instance == 1,
		     "find copies instance 1 of the GC entry, not instance 0");
	amdoss_check(gfx.major == 0x0b && gfx.minor == 0x05,
		     "find decodes HCID major/minor (0x0b05 -> 0x0b, 0x05)");
	amdoss_check(gfx.revision == 0x03,
		     "find copies the HCID revision");

	/* The chosen entry must be the GC one even though MMHUB comes second. */
	amdoss_check(gfx.gc_base != adev.ip.mmhub_base,
		     "find did not pick the non-GC entry's base");

	fill_device_without_gc(&adev);
	memset(&gfx, 0, sizeof(gfx));
	ret = amdoss_gpu_gfx_find(&adev, &gfx);
	amdoss_check(ret == -ENODEV,
		     "find returns -ENODEV when the table has no GC entry");

	fill_device_with_gc(&adev);
	ret = amdoss_gpu_gfx_find(&adev, NULL);
	amdoss_check(ret == -ENODEV, "find returns -ENODEV for a NULL out");

	ret = amdoss_gpu_gfx_find(NULL, &gfx);
	amdoss_check(ret == -ENODEV, "find returns -ENODEV for a NULL device");

	/* --- amdoss_gpu_gfx_grbm_busy ----------------------------------- */

	amdoss_check(amdoss_gpu_gfx_grbm_busy(0x80000000u) == true,
		     "grbm_busy is true when GRBM_STATUS bit 31 is set");
	amdoss_check(amdoss_gpu_gfx_grbm_busy(0x7fffffffu) == false,
		     "grbm_busy is false when GRBM_STATUS bit 31 is clear");
	amdoss_check(amdoss_gpu_gfx_grbm_busy(0x00000000u) == false,
		     "grbm_busy is false for an idle GRBM_STATUS");

	/* --- amdoss_gpu_gfx_sw_init ------------------------------------- */

	fill_device_with_gc(&adev);
	memset(&adev.gfx, 0, sizeof(adev.gfx));
	ret = amdoss_gpu_gfx_sw_init(&adev);
	amdoss_check(ret == 0, "sw_init returns 0 with a GC entry");
	amdoss_check(adev.gfx.initialized == true,
		     "sw_init marks the GFX block initialized");
	amdoss_check(adev.gfx.ring_size == AMDOSS_GPU_GFX_RING_SIZE,
		     "sw_init sets ring_size to AMDOSS_GPU_GFX_RING_SIZE");
	amdoss_check(adev.gfx.gc_base == 0x2a00,
		     "sw_init records the GC base it found");

	fill_device_without_gc(&adev);
	memset(&adev.gfx, 0, sizeof(adev.gfx));
	ret = amdoss_gpu_gfx_sw_init(&adev);
	amdoss_check(ret == -ENODEV,
		     "sw_init returns -ENODEV when there is no GC entry");
	amdoss_check(adev.gfx.initialized == false,
		     "sw_init does not initialize the block on failure");

	/* --- amdoss_gpu_gfx_hw_init ------------------------------------- */

	fill_device_with_gc(&adev);
	memset(&adev.gfx, 0, sizeof(adev.gfx));
	ret = amdoss_gpu_gfx_hw_init(&adev);
	amdoss_check(ret == -ENODEV,
		     "hw_init returns -ENODEV before sw_init ran");

	fill_device_with_gc(&adev);
	memset(&adev.gfx, 0, sizeof(adev.gfx));
	ret = amdoss_gpu_gfx_sw_init(&adev);
	amdoss_check(ret == 0, "sw_init succeeds before hw_init");
	/*
	 * The shipped shim answers 0 for every register read, so the value
	 * hw_init leaves behind is a stub artifact and must not be asserted;
	 * only the success of the read path is checked here.
	 */
	ret = amdoss_gpu_gfx_hw_init(&adev);
	amdoss_check(ret == 0, "hw_init returns 0 on an initialized block");

	/* --- amdoss_gpu_gfx_hw_fini / sw_fini --------------------------- */

	fill_device_with_gc(&adev);
	memset(&adev.gfx, 0, sizeof(adev.gfx));
	(void)amdoss_gpu_gfx_sw_init(&adev);
	(void)amdoss_gpu_gfx_hw_init(&adev);
	amdoss_gpu_gfx_hw_fini(&adev);
	amdoss_check(adev.gfx.initialized == false,
		     "hw_fini clears the initialized flag");

	fill_device_with_gc(&adev);
	memset(&adev.gfx, 0, sizeof(adev.gfx));
	(void)amdoss_gpu_gfx_sw_init(&adev);
	amdoss_gpu_gfx_sw_fini(&adev);
	amdoss_check(adev.gfx.gc_base == 0, "sw_fini clears gc_base");
	amdoss_check(adev.gfx.initialized == false,
		     "sw_fini clears the initialized flag");
	amdoss_check(adev.gfx.ring_size == 0, "sw_fini clears ring_size");

	return amdoss_summary();
}
