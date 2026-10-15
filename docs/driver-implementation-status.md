# PLAN-driver.md - implementation status

Item-by-item status of `PLAN-driver.md` phases 1-4, as implemented in this tree
(commit `e6579a6`, branch `task/implement-plan-driver-md-phases-d15d72`).
Every **implemented** row carries a rerunnable command that was run in THIS tree
and its decisive result. Every **gated** row names the person decision required
and the exact command that would run once the decision is given.

Legend: `implemented` - code exists and a command here proves it;
`gated (person)` - cannot run without a person decision; `not attempted`.

Everything below was produced without touching hardware: no GPU rebind, no live
NPU swap, no kernel boot. Those are the three person gates (section G).

---

## Phase 1 - bind our own module (owned identity)

| # | Item (PLAN Phase 1) | Status | Evidence / rerunnable command |
|---|---|---|---|
| 1.1 | MODULE_VERSION("amdoss-0.1") | implemented | `bash tools/build-npu-module.sh` then `modinfo build/amdoss.ko` -> `version: amdoss-0.1` |
| 1.2 | Owned MODULE_DESCRIPTION | implemented | `modinfo build/amdoss.ko` -> `description: amdoss replacement driver for the AMD NPU, built from the amdxdna source of record` |
| 1.3 | Driver-identity node reporting name/version/srcversion | implemented | `bash tools/check-npu-identity.sh` -> `check-npu-identity: OK (all steps passed)` |
| 1.4 | Packaging rename (amdxdna -> amdoss) | implemented | `modinfo build/amdoss.ko` -> `name: amdoss` |
| 1.5 | Out-of-tree build | implemented | `bash tools/build-npu-module.sh` -> exit 0, `build/amdoss.ko` produced |
| 1.6 | insmod binds 1022:17f0; modinfo and identity node report ours; dmesg clean; suite green; rollback one command | implemented (live insmod/rmmod proof, no bind/rebind) | `bash tools/check-npu-identity.sh` -> `OK (all steps passed)`: step 3 insmod by explicit path succeeded, step 4 identity node reported `name=amdoss version=amdoss-0.1 srcversion=BE4FC713A268ADAD940F7BE` equal to /sys/module/amdoss/srcversion, step 5 rmmod removed it, step 6 `1022:17f0` still `amdxdna` with unchanged srcversion, step 7 dmesg window clean; `modinfo build/amdoss.ko` -> `alias: pci:v00001022d*sv*sd*bc11sc80i*` (NPU function only); `bash tools/verify-baseline.sh` -> OK |
| 1.7 | GPU half of Phase 1 (GPU replacement binds 0000:c5:00.0) | gated (person) | See G1. |

## Phase 2 - own the NPU queue path

Files moved into code this project owns: `driver/amdxdna/aie2_ctx.c`,
`aie2_ctx_runqueue.c`, `aie2_message.c`, `aie2_hwctx.c` (origin
`/usr/src/xrt-amdxdna-2.23.0/driver/amdxdna`, commit `558f164`), named as owned
in `driver/PROVENANCE.md`.

| # | Item (PLAN Phase 2) | Status | Evidence / rerunnable command |
|---|---|---|---|
| 2.1 | aie2_ctx*.c owned | implemented | `bash tools/build-npu-module.sh` then `ls .build/amdoss-module/driver/amdxdna/aie2_ctx.o .build/amdoss-module/driver/amdxdna/aie2_ctx_runqueue.o` (the owned files are the ones compiled) |
| 2.2 | aie2_message.c owned | implemented | `ls .build/amdoss-module/driver/amdxdna/aie2_message.o` after `bash tools/build-npu-module.sh` |
| 2.3 | aie2_hwctx.c owned | implemented | `ls .build/amdoss-module/driver/amdxdna/aie2_hwctx.o` after `bash tools/build-npu-module.sh` |
| 2.4 | Moved files named in the driver provenance file | implemented | `grep -n "project-owned (moved queue path)" driver/PROVENANCE.md` -> names all four of aie2_ctx.c, aie2_ctx_runqueue.c, aie2_message.c, aie2_hwctx.c |
| 2.5 | Each moved subsystem suite stays green (npu-passthrough, npu-parallel, npu-debug-buffer) | implemented | `ctest --test-dir build -R "npu-passthrough|npu-parallel|npu-debug-buffer"` -> `100% tests passed, 0 tests failed out of 3`; full gate `bash tools/verify-baseline.sh` -> `verify-baseline: OK (101/101 tests passed)` |
| 2.6 | Hang recovery suite stays green | gated (person) | The recovery test deliberately hangs a hardware queue and is registered only with `-DAMDOSS_ENABLE_HANG_RECOVERY_TEST=ON` (OFF by default; CMakeLists.txt:606). It needs the live NPU, so it runs with G2: `cmake -S . -B build-hang -DAMDOSS_ENABLE_HANG_RECOVERY_TEST=ON && ctest --test-dir build-hang -R npu-recovery` |

## Phase 3 - own the GPU bring-up

| # | Item (PLAN Phase 3) | Status | Evidence / rerunnable command |
|---|---|---|---|
| 3.1 | PCI probe / BAR mapping / GMC-VRAM / GFX IP source owned and compiles | implemented | `bash tools/build-gpu-module.sh` -> exit 0, `driver/amdoss_gpu/amdoss_gpu.ko` (`version: amdoss-gpu-0.1`, `alias: pci:v00001002d00001586...`); `nm -a driver/amdoss_gpu/amdoss_gpu.ko` -> `amdoss_gpu_probe`, `amdoss_gpu_remove`, `amdoss_gpu_bar_map`, `amdoss_gpu_gmc_sw_init`, `amdoss_gpu_ip_discovery_parse` |
| 3.2 | Hardware-free unit tests for those subsystems | implemented | `bash tools/test-gpu-module-logic.sh` -> `ALL TESTS PASSED (0 failures)` |
| 3.3 | DRM render node + /dev/kfd code and unit tests | implemented (logic); node registration landed, ioctl surface pending | `driver/amdoss_gpu/amdoss_gpu_kfd.c` (bookkeeping) + `driver/amdoss_gpu/amdoss_gpu_drm.c` (render-minor arithmetic, ABI record, ioctl validation) + `tests/drv-gpu-drm.c`/`tests/drv-gpu-kfd.c` -> `bash tools/check-drv-gpu.sh` prints `PASS drv-gpu-discovery, PASS drv-gpu-address, PASS drv-gpu-drm, PASS drv-gpu-kfd` (4/4). The kernel-side registration that turns these into real nodes is `driver/amdoss_gpu/amdoss_gpu_nodes.c` (see row 3.8). What is still missing is the ioctl surface the suite drives: the workspace uses 28 distinct `DRM_IOCTL_*` commands (GEM, PRIME, `AMDGPU_CTX`, `AMDGPU_CS`, `AMDGPU_WAIT_CS`, `AMDGPU_BO_LIST`, `AMDGPU_USERQ`) and 8 `AMDKFD_IOC_*` commands; the module handles one (`AMDGPU_INFO`) and no KFD ioctl. Owned by t-xeblls. |
| 3.4 | Acceptance 1: device probes/initialises with amdgpu never loaded | gated (person) | See G1. |
| 3.5 | Acceptance 2: renderD128 appears, amdoss_gpu_open succeeds | gated (person) | See G1. |
| 3.6 | Acceptance 3: `ctest -R 'gpu-'` green | **not met** (was recorded as implemented) | `ctest --test-dir build -R 'gpu-'` -> exit 0 but 18 of the 23 tests print `(Skipped)` for want of a bound node and the remaining 5 are logic-only; an instrument that exits 0 while skipping the subject is not the acceptance sentence, which says "is green". Depends on row 3.3's ioctl surface and on G1. |
| 3.7 | Acceptance 4: /dev/kfd serves a dispatch, gpu-kfd-scratch passes without amdfd | gated (person) | See G1. |
| 3.8 | Node registration: the module creates the DRM render node and `/dev/kfd` | implemented (build-verified; appears on bind) | `driver/amdoss_gpu/amdoss_gpu_nodes.c` (Kbuild-only): `amdoss_gpu_nodes_register()` does `drm_dev_alloc()`+`drm_dev_register()` with `DRIVER_GEM\|DRIVER_RENDER` then `misc_register()` for `/dev/kfd`, called from `amdoss_gpu_probe()` after `gmc_hw_init`; `unregister()` is its exact inverse from `amdoss_gpu_remove()`. `bash tools/build-gpu-module.sh` -> exit 0, `amdoss_gpu.ko` 1893920 B; `nm -u driver/amdoss_gpu/amdoss_gpu.ko` -> imports `drm_dev_alloc`, `drm_dev_register`, `drm_dev_unregister`, `drm_dev_put`, `misc_register`, `misc_deregister`, `drm_open/ioctl/compat_ioctl/read/poll`; `nm driver/amdoss_gpu/amdoss_gpu.ko` -> defines `amdoss_gpu_nodes_register`, `amdoss_gpu_nodes_unregister`. Whether `renderD128` and `/dev/kfd` actually appear requires the bind, which is G1. Evidence: `docs/validation-evidence/node-registration-glue.txt`. |

## Phase 4 - converge, ship in-tree

| # | Item (PLAN Phase 4) | Status | Evidence / rerunnable command |
|---|---|---|---|
| 4.1 | In-tree fold definition (kernel-tree patch and/or config + masking) documented | implemented | `test -f driver/intree-fold/README.md` and `test -f driver/intree-fold/masking.md` |
| 4.2 | Fold built without booting | implemented | `bash tools/check-phase4.sh` -> exit 0, verdict `BRANCH A PROVEN` |
| 4.3 | Distro modules masked / signature handling documented | implemented | `grep 'MODULE_SIG_FORCE' driver/intree-fold/masking.md` |
| 4.4 | Machine boots into our driver, no insmod | gated (person) | See G3. |

---

## G - Person-gated steps (NOT run)

**G1 - GPU rebind of 0000:c5:00.0.** PLAN Safety gate 1: that function drives
the local display, so binding a replacement module costs the display. Person
decision required: *authorize unbinding amdgpu from 0000:c5:00.0 for the test
window.* Exact commands once given are recorded verbatim in
`docs/driver-status/phase3a.md` and `docs/driver-status/phase3b.md` (PCI unbind
via the driver's sysfs unbind node, then insmod of
`driver/amdoss_gpu/amdoss_gpu.ko`; rollback = rmmod plus rebind). Covers rows
1.7, 3.4, 3.5, 3.7, including PLAN Phase 3 item 4 (gpu-kfd-scratch without
amdfd).

**G2 - live NPU module swap for 1022:17f0.** PLAN Safety gate 3: live amdxdna is
already a rebuild, so a swap is the person's call. Person decision required:
*authorize replacing the live NPU module with amdoss for the window.* Commands:
`sudo insmod build/amdoss.ko` (explicit path; never install into /lib/modules),
rollback `sudo rmmod amdoss`. Covers rows 1.6 (live variant) and 2.5 (live
suite run).

**G3 - in-tree kernel fold boot.** PLAN Phase 4 acceptance: the machine boots
into our driver. Person decision required: *authorize building/installing the
folded kernel and rebooting.* The exact command sequence is quoted in
`driver/intree-fold/masking.md` and `docs/driver-status/phase4.md`.

All exact commands for G1-G3 are also collected in
`docs/driver-status/gated-steps.md`.

## Safety-gate compliance (PLAN "Safety gates")

1. Display: no rebind performed - G1.
2. /lib/modules and DKMS: nothing written there; modules load by explicit path
   (`tools/build-npu-module.sh`, `tools/build-gpu-module.sh`).
3. NPU swap: not performed - G2.
4. Out-of-scope work named, not dropped: private/persistent queue stays named in
   `docs/driver-status/phase2.md`.

## Reversibility (per phase)

- Phase 1/2 (NPU): `sudo rmmod amdoss` returns the machine to stock amdxdna; the
  stock module file is never overwritten.
- Phase 3 (GPU): rebuild-only in this run; a live bind is reversed by
  `sudo rmmod amdoss_gpu` then rebinding amdgpu (G1).
- Phase 4 (fold): `driver/intree-fold/apply-fold.sh --reverse` undoes the
  patches; the boot-time fold is not installed (G3).

## Phase 0 (PLAN-driver.md) - prove the build

| # | Item | Status | Evidence / rerunnable command |
|---|---|---|---|
| 0.1 | Build an out-of-tree amdgpu/amdkfd against the running kernel without loading it; report vermagic/srcversion | implemented (build) | `bash tools/build-replacement-gpu.sh` → PASS (`amdgpu.ko` srcversion `4F5C8C3B57F8DA15B66C039`, `amdxcp.ko` `FB3A474BD2C0F09236F28FA`, both vermagic `7.0.0-38-generic SMP preempt mod_unload modversions`); re-checked by `bash tools/check-replacement-build.sh`. Artifact record `docs/validation-evidence/replacement-build.txt`; status `docs/driver-status/phase0.md`; build decision in `docs/kernel-toolchain.md`. Upstream v7.0.14 clone at `xdna-driver/build-replacement/linux-7.0.14`. No module is loaded, unbound or written to `/lib/modules`. |

## Adjacent plan: PLAN-implementation.md (userspace gaps A-D)

These are the userspace-library gap items from `PLAN-implementation.md`, listed
here so no plan item is silently dropped. They are implemented and hardware-free
tested; the live `/dev/kfd` runs are gated with G1.

| # | Item | Status | Evidence / rerunnable command |
|---|---|---|---|
| A | Target validation beyond GFX11 (mach ids) | implemented | `ctest --test-dir build -R gpu-code-object` |
| B | Private / persistent queues (interface absent, named) | implemented as a checked runtime fact | `ctest --test-dir build -R gpu-user-queue` |
| C | SDMA through KFD | implemented | `ctest --test-dir build -R gpu-kfd-sdma` |
| D | Scratch outside the CS path (interface absent, named) | implemented as `-ENOTSUP` plus the KFD route | `ctest --test-dir build -R gpu-dispatch` |

## What this status does NOT claim

- No GPU rebind of `0000:c5:00.0` (G1), no live NPU module swap (G2), no kernel
  boot into the folded tree (G3). Everything above is compile/unit/live-insmod
  evidence on the unmodified display stack.
- Private/persistent queues remain unreachable on this hardware
  (`userq_ip_mask == 0`); item B records the absent interface rather than
  faking it.
- The reverse-engineer-skill / hopperapp validation of these artifacts is a
  separate plan task (`docs/validation-rea-hopper.md`), not this doc.
