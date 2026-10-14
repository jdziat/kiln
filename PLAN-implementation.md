# Implementation plan: the remaining GPU gaps

This plan closes the outstanding items named in `PLAN.md`, section "Remaining
work toward the goal", sub-bullet "GPU gaps, split by path". It was written
against the measured state of this machine, not against the headers alone. Every
acceptance line is one command run from the repository root.

Environment the plan was measured on:

- `amdgpu` reports `AMDGPU_INFO_DEV_INFO` `family=0x96`, `device_id=0x1586`
  (Strix Halo / Radeon 8060S), `userq_ip_mask=0x0`.
- Compute IP is 11.0 (GFX11) with ring 0 available; DMA IP is exposed as
  `AMDGPU_HW_IP_DMA` = 2, version 6.0, one ring available.
- `DRM_AMDGPU_USERQ` is registered by the loaded `amdgpu` module
  (`DRM_IOCTL_DEF_DRV(AMDGPU_USERQ, amdgpu_userq_ioctl, ...)` in
  `amdgpu_drv.c`), but a create request returns `-ENOTSUPP` (524), and
  `userq_ip_mask` is 0.

## Order and dependencies

```
A. mach validation ─────────────┐
B. user-queue capability probe ─┤  (independent)
C. SDMA through KFD ────────────┤  needs the typed queue-create entry point
D. scratch outside the CS path ─┘  needs C's ring/sync machinery for nothing;
                                   it is gated on the flat-scratch interface
```

A, B, C and D touch different files; only D reads what C adds. A through C are
implementable and hardware-verifiable on this machine. D is the one item whose
interface is absent, and that item states the missing interface instead of
faking it.

## A. Target validation beyond GFX11 (mach ids)

**Gap.** "only GFX11 targets are validated". The check in
`src/gpu.c:123` (`amdoss_gpu_code_object_target_supported`) is
`(mach >= 0x41 && mach <= 0x47) || mach == 0x4a`.

**Measured defect.** `llvm-mc -triple=amdgcn-amd-amdhsa -mcpu=<target>` plus
`llvm-readobj --file-headers` on this machine give the real
`EF_AMDGPU_MACH_AMDGCN_*` values in the `e_flags` low byte:

| mach | target | GFX11 encoder? |
|------|--------|----------------|
| 0x2c | gfx900 | no |
| 0x2d | gfx906 | no |
| 0x33 | gfx1010 | no |
| 0x3c | gfx1030 | no |
| 0x41 | gfx1100 | yes |
| 0x42 | gfx1013 | no |
| 0x43 | gfx1150 | yes |
| 0x44 | gfx1103 | yes |
| 0x45 | gfx1036 | no |
| 0x46 | gfx1101 | yes |
| 0x47 | gfx1102 | yes |
| 0x4a | gfx1151 | yes |

So the range wrongly accepts `0x42` and `0x45` (RDNA2 ids that the GFX11
preamble cannot encode) and wrongly rejects `0x43` and `0x4a` is at least
admitted. The fix is the exact measured set, named, with the reason per id.

**Files.** `src/gpu.c` (the predicate and its comment),
`tests/gpu_code_object.c` (positive and negative cases).

**Acceptance.**
`ctest --test-dir build -R gpu-code-object`

## B. Private / persistent queues

**Gap.** "private/persistent queues ... outstanding".

**Measured reachability.** Both KFD and amdgpu were probed on this machine.

- KFD: `include/amdoss/uapi/kfd_ioctl.h:61-64` offers
  `KFD_IOC_QUEUE_TYPE_COMPUTE`, `_SDMA`, `_COMPUTE_AQL`, `_SDMA_XGMI`, and
  `struct kfd_ioctl_create_queue_args` has no flags field at all. A KFD queue
  is therefore never persistent; nothing in this UAPI can ask for one.
- amdgpu: user queues are the only persistence mechanism, through
  `DRM_AMDGPU_USERQ` 0x16 (`include/amdoss/uapi/amdgpu_drm.h:1469` mentions
  `userq_ip_mask`). A live `AMDGPU_USERQ_OP_CREATE` ioctl on
  `/dev/dri/renderD128` returns `-ENOTSUPP`, and `AMDGPU_INFO_DEV_INFO` reports
  `userq_ip_mask=0x0`: the driver implements the path but advertises no IP that
  supports it, so the request cannot succeed on this device.

**Missing interface (named).** `DRM_AMDGPU_USERQ` needs a GFX11 MQD, a
userspace-allocated queue ring plus wptr/rptr buffers, and the firmware/MES
support the mask reports. With `userq_ip_mask == 0` there is no interface this
tree can call to obtain a persistent queue on this hardware.

**What is implemented instead.** `amdoss_gpu_user_queue_supported()` in
`src/gpu.c`, declared in `include/amdoss/gpu.h`: it queries
`AMDGPU_INFO_DEV_INFO.userq_ip_mask` and answers whether a persistent queue is
reachable, so the limit is a checked runtime fact rather than an assumption.
The plan records the limit; the code does not pretend to overcome it.

**Files.** `include/amdoss/gpu.h`, `src/gpu.c`, `tests/gpu_userq.c`,
`CMakeLists.txt`.

**Acceptance.**
`ctest --test-dir build -R gpu-user-queue`
plus `ctest --test-dir build` for the whole suite.

## C. SDMA through KFD

**Gap.** "SDMA through KFD ... outstanding". Today `src/kfd.c:506` is the only
queue-create call and it hardcodes `KFD_IOC_QUEUE_TYPE_COMPUTE_AQL`;
`amdoss_kfd_queue_create(kfd, ring_entries, out)` takes no type, so SDMA is
unreachable through the API even though the UAPI defines
`KFD_IOC_QUEUE_TYPE_SDMA`.

**Work.**

1. `amdoss_kfd_queue_create_type(kfd, type, ring_entries, out)`, with the
   existing `amdoss_kfd_queue_create` kept as the `_COMPUTE_AQL` wrapper so no
   caller changes.
2. An SDMA ring that writes `SDMA_OP_COPY` packets (`COPY_LINEAR` sub-op) with a
   completion fence word, plus `amdoss_kfd_sdma_copy(kfd, queue, src, dst, bytes)`.
3. A test that copies a known pattern between two GTT buffers and compares it
   against the CPU model, exiting 77 only when no DMA ring is usable.

**Files.** `include/amdoss/kfd.h`, `src/kfd.c`, `tests/kfd_sdma.c`,
`CMakeLists.txt`.

**Acceptance.**
`ctest --test-dir build -R gpu-kfd-sdma`

## D. Scratch outside the CS path

**Gap.** "any scratch use outside this launcher path are outstanding".

**State.** `amdoss_gpu_launch_kernel` already routes a private-segment kernel
to the KFD AQL queue (`kernel_needs_kfd`, `src/gpu.c`). The remaining case is
calling `amdoss_gpu_dispatch` directly with a kernel that uses a private
segment.

**Missing interface (measured, not guessed).** `struct amdoss_gpu_dispatch`
(`include/amdoss/gpu.h:157`) has fields for code, code_offset, vgpr_count,
lds_bytes, user_data, workgroup_size and grid_workgroups — and **no
private-segment or scratch field of any kind**. The CS path therefore cannot
even express "this kernel needs scratch", so there is nothing for it to
program. Programming the GFX11 flat-scratch base would additionally need
`PKT3_WRITE_DATA` to a flat-scratch register whose address is not in this
tree (the vendored UAPI is KFD and amdgpu DRM only), so guessing one would
corrupt a real dispatch.

**What holds instead.** The CS path keeps the KFD route for scratch (the
launcher), and `amdoss_gpu_dispatch` keeps its `-ENOTSUP` for anything it
cannot encode. The plan records the absent interface rather than inventing it.

**Acceptance.**
`ctest --test-dir build -R gpu-dispatch`

## Whole-plan acceptance

```
cmake -S . -B build -DBUILD_SHARED_LIBS=ON
cmake --build build
ctest --test-dir build
```
