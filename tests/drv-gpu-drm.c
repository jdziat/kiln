/* SPDX-License-Identifier: MIT */
/* tests/drv-gpu-drm.c - the DRM render-node identity and ABI of the amdoss GPU
 * module, unit-tested without hardware (PLAN-driver.md Phase 3b).
 *
 * The DRM render node is /dev/dri/renderD<DRM_MINOR_RENDER + index>, and the
 * module's ioctl argument validation is a pure function of the command and the
 * argument size, so both are checked here against the ABI the project already
 * owns in include/amdoss/uapi/drm.h.  The UAPI header is included - not
 * re-typed - so a layout change breaks this test.
 */
#include <stdint.h>
#include <stddef.h>

/* The shim's linux/types.h shadows the system one and does not define the
 * kernel scalar spellings the imported UAPI uses, so supply them first (the
 * same preamble tests/drv-gpu-kfd.c carries). */
#if !defined(__u32) && !defined(_AMDOSS_UAPI_SCALARS)
#define _AMDOSS_UAPI_SCALARS
typedef uint8_t __u8;   typedef uint16_t __u16;
typedef uint32_t __u32; typedef uint64_t __u64;
typedef int8_t __s8;    typedef int16_t __s16;
typedef int32_t __s32;  typedef int64_t __s64;
typedef size_t __kernel_size_t;
#endif

#include "../../include/amdoss/uapi/drm.h"
#include "../../include/amdoss/uapi/amdgpu_drm.h"

#include "amdoss_shim.h"
#include "amdoss_gpu.h"
#include "amdoss_gpu_drm.h"

#include <linux/errno.h>
#include <string.h>

int main(void)
{
	struct amdoss_gpu_device adev;
	u32 cmd_bad_type;

	/* ---- render-node minor arithmetic: renderD128 is index 0 ---- */
	amdoss_check(amdoss_gpu_drm_render_minor(0) == 128,
		     "render_minor(0) == 128 (renderD128)");
	amdoss_check(amdoss_gpu_drm_render_minor(1) == 129,
		     "render_minor(1) == 129 (renderD129)");
	amdoss_check(amdoss_gpu_drm_render_minor(2) == 130,
		     "render_minor(2) == 130 (renderD130)");
	amdoss_check(AMDOSS_GPU_DRM_RENDER_MINOR_BASE == 128,
		     "DRM_MINOR_RENDER base is 128 as upstream declares");

	/* ---- the ABI the module reports, pinned against the uapi ---- */
	amdoss_check(sizeof(struct drm_version) ==
		     (size_t)AMDOSS_GPU_DRM_VERSION_ARG_SIZE,
		     "sizeof(struct drm_version) matches the module's ABI record");
	amdoss_check(sizeof(struct drm_version) == 64,
		     "struct drm_version is 64 bytes on LP64 (uapi layout)");
	amdoss_check(_IOC_SIZE(DRM_IOCTL_VERSION) == sizeof(struct drm_version),
		     "DRM_IOCTL_VERSION encodes the uapi struct size");
	amdoss_check(_IOC_SIZE(DRM_IOCTL_GEM_CLOSE) ==
		     sizeof(struct drm_gem_close),
		     "DRM_IOCTL_GEM_CLOSE encodes struct drm_gem_close");
	amdoss_check(_IOC_SIZE(DRM_IOCTL_GEM_FLINK) ==
		     sizeof(struct drm_gem_flink),
		     "DRM_IOCTL_GEM_FLINK encodes struct drm_gem_flink");
	amdoss_check(_IOC_SIZE(DRM_IOCTL_GEM_OPEN) == sizeof(struct drm_gem_open),
		     "DRM_IOCTL_GEM_OPEN encodes struct drm_gem_open");

	/* ---- init error path and successful init ---- */
	memset(&adev, 0, sizeof(adev));
	amdoss_check(amdoss_gpu_drm_init(NULL) == -ENOMEM,
		     "init(NULL) fails with -ENOMEM");
	amdoss_check(amdoss_gpu_drm_init(&adev) == 0,
		     "init(&adev) succeeds");
	amdoss_check(adev.render_minor == 128,
		     "init records render_minor == 128");
	amdoss_check(adev.drm != NULL, "init sets adev->drm");
	amdoss_check(adev.drm->initialized, "init marks the DRM state initialized");
	amdoss_check(adev.drm->minor == 128, "the DRM state records minor 128");
	amdoss_check(strcmp(adev.drm->name, "renderD128") == 0,
		     "the render node is named renderD128 for index 0");
	amdoss_check(adev.drm->abi_major == AMDOSS_GPU_DRM_ABI_MAJOR &&
		     adev.drm->abi_minor == AMDOSS_GPU_DRM_ABI_MINOR &&
		     adev.drm->abi_patchlevel == AMDOSS_GPU_DRM_ABI_PATCHLEVEL,
		     "the recorded ABI version is the module's declared ABI");

	/* ---- ioctl argument validation (pure function of its arguments) ---- */
	amdoss_check(amdoss_gpu_drm_validate_ioctl(
			     (u32)DRM_IOCTL_VERSION, sizeof(struct drm_version)) == 0,
		     "a well-formed core DRM ioctl is accepted");
	amdoss_check(amdoss_gpu_drm_validate_ioctl((u32)DRM_IOCTL_GEM_CLOSE,
			     sizeof(struct drm_gem_close)) == 0,
		     "a well-formed GEM_CLOSE is accepted");
	amdoss_check(amdoss_gpu_drm_validate_ioctl((u32)DRM_IOCTL_VERSION, 8) ==
		     -EINVAL,
		     "an argument size disagreeing with the command is EINVAL");
	amdoss_check(amdoss_gpu_drm_validate_ioctl((u32)DRM_IOCTL_VERSION, 0) ==
		     -EINVAL,
		     "a zero-length ioctl argument is EINVAL");
	amdoss_check(amdoss_gpu_drm_validate_ioctl((u32)DRM_IOCTL_VERSION,
			     AMDOSS_GPU_DRM_IOCTL_MAX_ARG + 1) == -EINVAL,
		     "an oversized ioctl argument is EINVAL");
	/* 'x' instead of 'd' in the type byte: not a DRM ioctl at all. */
	cmd_bad_type = ((u32)1 << 30) | ((u32)64 << 16) | ((u32)'x' << 8) | 0x00;
	amdoss_check(amdoss_gpu_drm_validate_ioctl(cmd_bad_type, 64) == -ENOTTY,
		     "a non-DRM ioctl type is ENOTTY");
	/* nr 0x40 is DRM_COMMAND_BASE: a driver ioctl this module has none of. */
	amdoss_check(amdoss_gpu_drm_validate_ioctl(
			     ((u32)'d' << 8) | AMDOSS_GPU_DRM_CORE_IOCTL_BASE,
			     AMDOSS_GPU_DRM_CORE_IOCTL_BASE) == -EINVAL,
		     "an unregistered driver ioctl is EINVAL");

	amdoss_check(amdoss_gpu_drm_validate_version(
			     AMDOSS_GPU_DRM_ABI_MAJOR, AMDOSS_GPU_DRM_ABI_MINOR,
			     AMDOSS_GPU_DRM_ABI_PATCHLEVEL,
			     sizeof(struct drm_version)) == 0,
		     "a version request for our ABI major is accepted");
	amdoss_check(amdoss_gpu_drm_validate_version(99, 0, 0,
			     sizeof(struct drm_version)) == -EINVAL,
		     "a foreign ABI major is EINVAL");
	amdoss_check(amdoss_gpu_drm_validate_version(AMDOSS_GPU_DRM_ABI_MAJOR, 0, 0,
			     8) == -EINVAL,
		     "a version request with the wrong argument size is EINVAL");


	/* ---- the render-node DRM_IOCTL_* decoders ----
	 *
	 * Each command the suite drives is decoded by one named function and the
	 * sizes those decoders check are the UAPI's own, so a layout change in
	 * include/amdoss/uapi/ breaks this test rather than the node.
	 */
	amdoss_check(AMDOSS_GPU_DRM_IOC_SIZE_VERSION ==
		     (u32)_IOC_SIZE(DRM_IOCTL_VERSION),
		     "VERSION decoder size is _IOC_SIZE(DRM_IOCTL_VERSION)");
	amdoss_check(AMDOSS_GPU_DRM_IOC_SIZE_GEM_CLOSE ==
		     (u32)_IOC_SIZE(DRM_IOCTL_GEM_CLOSE),
		     "GEM_CLOSE decoder size is _IOC_SIZE(DRM_IOCTL_GEM_CLOSE)");
	amdoss_check(AMDOSS_GPU_DRM_IOC_SIZE_GEM_FLINK ==
		     (u32)_IOC_SIZE(DRM_IOCTL_GEM_FLINK),
		     "GEM_FLINK decoder size is _IOC_SIZE(DRM_IOCTL_GEM_FLINK)");
	amdoss_check(AMDOSS_GPU_DRM_IOC_SIZE_GEM_OPEN ==
		     (u32)_IOC_SIZE(DRM_IOCTL_GEM_OPEN),
		     "GEM_OPEN decoder size is _IOC_SIZE(DRM_IOCTL_GEM_OPEN)");
	amdoss_check(AMDOSS_GPU_DRM_IOC_SIZE_PRIME_HANDLE_TO_FD ==
		     (u32)_IOC_SIZE(DRM_IOCTL_PRIME_HANDLE_TO_FD),
		     "PRIME_HANDLE_TO_FD decoder size is the uapi size");
	amdoss_check(AMDOSS_GPU_DRM_IOC_SIZE_PRIME_FD_TO_HANDLE ==
		     (u32)_IOC_SIZE(DRM_IOCTL_PRIME_FD_TO_HANDLE),
		     "PRIME_FD_TO_HANDLE decoder size is the uapi size");
	amdoss_check(AMDOSS_GPU_DRM_IOC_SIZE_SYNCOBJ_DESTROY ==
		     (u32)_IOC_SIZE(DRM_IOCTL_SYNCOBJ_DESTROY),
		     "SYNCOBJ_DESTROY decoder size is the uapi size");
	amdoss_check(AMDOSS_GPU_DRM_IOC_SIZE_SYNCOBJ_TIMELINE_WAIT ==
		     (u32)_IOC_SIZE(DRM_IOCTL_SYNCOBJ_TIMELINE_WAIT),
		     "SYNCOBJ_TIMELINE_WAIT decoder size is the uapi size");
	amdoss_check(AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_INFO ==
		     (u32)_IOC_SIZE(DRM_IOCTL_AMDGPU_INFO),
		     "AMDGPU_INFO decoder size is _IOC_SIZE(DRM_IOCTL_AMDGPU_INFO)");
	amdoss_check(AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_GEM_CREATE ==
		     (u32)_IOC_SIZE(DRM_IOCTL_AMDGPU_GEM_CREATE),
		     "AMDGPU_GEM_CREATE decoder size is the uapi size");
	amdoss_check(AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_GEM_MMAP ==
		     (u32)_IOC_SIZE(DRM_IOCTL_AMDGPU_GEM_MMAP),
		     "AMDGPU_GEM_MMAP decoder size is the uapi size");
	amdoss_check(AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_GEM_VA ==
		     (u32)_IOC_SIZE(DRM_IOCTL_AMDGPU_GEM_VA),
		     "AMDGPU_GEM_VA decoder size is the uapi size");
	amdoss_check(AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_CTX ==
		     (u32)_IOC_SIZE(DRM_IOCTL_AMDGPU_CTX),
		     "AMDGPU_CTX decoder size is the uapi size");
	amdoss_check(AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_CS ==
		     (u32)_IOC_SIZE(DRM_IOCTL_AMDGPU_CS),
		     "AMDGPU_CS decoder size is the uapi size");
	amdoss_check(AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_WAIT_CS ==
		     (u32)_IOC_SIZE(DRM_IOCTL_AMDGPU_WAIT_CS),
		     "AMDGPU_WAIT_CS decoder size is the uapi size");
	amdoss_check(AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_BO_LIST ==
		     (u32)_IOC_SIZE(DRM_IOCTL_AMDGPU_BO_LIST),
		     "AMDGPU_BO_LIST decoder size is the uapi size");
	amdoss_check(AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_USERQ ==
		     (u32)_IOC_SIZE(DRM_IOCTL_AMDGPU_USERQ),
		     "AMDGPU_USERQ decoder size is the uapi size");

	/* The table has one entry per render-node command, each with a handler,
	 * and every name a decoder is reachable by. */
	amdoss_check(amdoss_gpu_drm_decoder_count == AMDOSS_GPU_DRM_DECODER_COUNT,
		     "the decoder table has one entry per render-node command");
	amdoss_check(amdoss_gpu_drm_decoder_lookup("DRM_IOCTL_VERSION") != NULL,
		     "DRM_IOCTL_VERSION is in the decoder table");
	amdoss_check(amdoss_gpu_drm_decoder_lookup("DRM_IOCTL_AMDGPU_USERQ") != NULL,
		     "DRM_IOCTL_AMDGPU_USERQ is in the decoder table");
	amdoss_check(amdoss_gpu_drm_decoder_lookup("DRM_IOCTL_AMDGPU_INFO")->decode != NULL,
		     "the AMDGPU_INFO entry carries a non-NULL handler");
	amdoss_check(amdoss_gpu_drm_decoder_lookup("NOT_A_DRM_COMMAND") == NULL,
		     "an unknown name has no decoder");
	amdoss_check(amdoss_gpu_drm_decode(&adev, "NOT_A_DRM_COMMAND",
		     AMDOSS_GPU_DRM_IOC_SIZE_VERSION) == -ENOTTY,
		     "dispatching an unknown command name is ENOTTY");

	/* Answerable from state: VERSION is the module's own ABI, and the
	 * identity query is answered from the device the probe filled. */
	amdoss_check(amdoss_gpu_drm_decode_version(&adev,
		     AMDOSS_GPU_DRM_IOC_SIZE_VERSION) == 0,
		     "VERSION is answered for this module's ABI");
	amdoss_check(amdoss_gpu_drm_decode_amdgpu_info(&adev,
		     AMDOSS_GPU_DRM_IOC_SIZE_AMDGPU_INFO) == 0,
		     "AMDGPU_INFO is answerable from device state");
	amdoss_check(amdoss_gpu_drm_decode_version(&adev, 8) == -EINVAL,
		     "VERSION with a wrong argument size is EINVAL");

	/* Nothing is fabricated: a command whose backing subsystem this module
	 * does not implement is refused, and one needing absent device state
	 * fails with ENODEV before that. */
	amdoss_check(amdoss_gpu_drm_decode_gem_close(&adev,
		     AMDOSS_GPU_DRM_IOC_SIZE_GEM_CLOSE) == -ENOSYS,
		     "GEM_CLOSE is refused with ENOSYS, no handle table exists");
	amdoss_check(amdoss_gpu_drm_decode_gem_flink(&adev, 8) == -ENOSYS,
		     "GEM_FLINK is refused with ENOSYS");
	amdoss_check(amdoss_gpu_drm_decode_gem_open(&adev, 8) == -EINVAL,
		     "GEM_OPEN with a wrong argument size is EINVAL");
	amdoss_check(amdoss_gpu_drm_decode_prime_handle_to_fd(&adev, 12) == -ENOSYS,
		     "PRIME_HANDLE_TO_FD is refused with ENOSYS, no dma-buf export");
	amdoss_check(amdoss_gpu_drm_decode_prime_fd_to_handle(&adev, 12) == -ENOSYS,
		     "PRIME_FD_TO_HANDLE is refused with ENOSYS");
	amdoss_check(amdoss_gpu_drm_decode_syncobj_destroy(&adev, 8) == -ENOSYS,
		     "SYNCOBJ_DESTROY is refused with ENOSYS");
	amdoss_check(amdoss_gpu_drm_decode_syncobj_timeline_wait(&adev, 48) == -ENOSYS,
		     "SYNCOBJ_TIMELINE_WAIT is refused with ENOSYS");
	amdoss_check(amdoss_gpu_drm_decode_amdgpu_gem_mmap(&adev, 8) == -ENOSYS,
		     "AMDGPU_GEM_MMAP is refused with ENOSYS, no GEM object table");
	amdoss_check(amdoss_gpu_drm_decode_amdgpu_bo_list(&adev, 24) == -ENOSYS,
		     "AMDGPU_BO_LIST is refused with ENOSYS");
	amdoss_check(amdoss_gpu_drm_decode_amdgpu_userq(&adev, 72) == -ENOSYS,
		     "AMDGPU_USERQ is refused with ENOSYS, no userq manager");

	/* A device with no GMC/GFX state cannot host those subsystems at all. */
	memset(&adev, 0, sizeof(adev));
	amdoss_check(amdoss_gpu_drm_decode_amdgpu_gem_create(&adev, 32) == -ENODEV,
		     "AMDGPU_GEM_CREATE without GMC state is ENODEV");
	amdoss_check(amdoss_gpu_drm_decode_amdgpu_gem_va(&adev, 64) == -ENODEV,
		     "AMDGPU_GEM_VA without GMC state is ENODEV");
	amdoss_check(amdoss_gpu_drm_decode_amdgpu_ctx(&adev, 16) == -ENODEV,
		     "AMDGPU_CTX without GFX state is ENODEV");
	amdoss_check(amdoss_gpu_drm_decode_amdgpu_cs(&adev, 24) == -ENODEV,
		     "AMDGPU_CS without GFX state is ENODEV");
	amdoss_check(amdoss_gpu_drm_decode_amdgpu_wait_cs(&adev, 32) == -ENODEV,
		     "AMDGPU_WAIT_CS without GFX state is ENODEV");
	amdoss_check(amdoss_gpu_drm_decode_amdgpu_ctx(&adev, 8) == -EINVAL,
		     "AMDGPU_CTX with a wrong argument size is EINVAL before state");
	adev.gmc.initialized = true;
	adev.gfx.initialized = true;
	amdoss_check(amdoss_gpu_drm_decode_amdgpu_gem_create(&adev, 32) == -ENOSYS,
		     "AMDGPU_GEM_CREATE with GMC up is ENOSYS, no allocator");
	amdoss_check(amdoss_gpu_drm_decode_amdgpu_ctx(&adev, 16) == -ENOSYS,
		     "AMDGPU_CTX with GFX up is ENOSYS, no context manager");
	amdoss_check(amdoss_gpu_drm_decode_amdgpu_cs(&adev, 24) == -ENOSYS,
		     "AMDGPU_CS with GFX up is ENOSYS");
	amdoss_check(amdoss_gpu_drm_decode_amdgpu_wait_cs(&adev, 32) == -ENOSYS,
		     "AMDGPU_WAIT_CS with GFX up is ENOSYS");
	amdoss_check(amdoss_gpu_drm_decode_amdgpu_gem_va(&adev, 64) == -ENOSYS,
		     "AMDGPU_GEM_VA with GMC up is ENOSYS, no VA manager");

	/* ---- fini clears the state and is idempotent ---- */
	amdoss_gpu_drm_fini(&adev);
	amdoss_check(adev.drm == NULL, "fini clears adev->drm");
	amdoss_check(adev.render_minor == 0, "fini clears adev->render_minor");
	amdoss_gpu_drm_fini(&adev);
	amdoss_check(adev.drm == NULL && adev.render_minor == 0,
		     "fini on an already-fini device is safe");
	amdoss_gpu_drm_fini(NULL);
	amdoss_check(1, "fini(NULL) is safe");

	/* A second init after fini must work again (probe teardown/rebind). */
	amdoss_check(amdoss_gpu_drm_init(&adev) == 0 && adev.drm != NULL &&
		     adev.render_minor == 128,
		     "init succeeds again after fini");
	amdoss_gpu_drm_fini(&adev);

	return amdoss_summary();
}
