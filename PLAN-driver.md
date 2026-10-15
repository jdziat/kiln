# PLAN-driver.md — a loadable replacement driver for the AMD GPU and NPU

Written 2026-10-14 against kernel `7.0.0-38-generic` on the Strix Halo
workstation (`1002:1586` GPU, `1022:17f0` NPU).

This supersedes the userspace framing of `PLAN-implementation.md`. The
deliverable is a kernel driver: built, loaded, bound to both AMD functions,
carrying code this project owns. The `amdoss` userspace library remains as the
reference client and test harness — it is what proves the driver works, because
it already speaks the real DRM and AMDXDNA uAPIs.

The governing idea is **replace first, converge after**. A driver built from a
sibling project's source, loaded on this machine, that keeps the library's suite
green, is a working replacement driver. Its provenance is stated, never implied.
Ownership then grows subsystem by subsystem, each step held to the same suite.

## What exists today, measured

| fact | value | how it was read |
|---|---|---|
| GPU driver | `amdgpu`, a **module** (`amdgpu.ko.zst`), srcversion `9BDBC866F55BF296F1B7FA2` | `modinfo -n amdgpu`, `/sys/module/amdgpu/srcversion` |
| GPU binding | **none** — `0000:c5:00.0` has no driver; `/sys/bus/pci/drivers/amdgpu/` lists only `module`; the stock `amdgpu` is stuck in `Unloading` after a 22:15 kernel oops in `isp_genpd_remove_device` during `amdgpu_device_fini_hw` | `readlink /sys/bus/pci/devices/0000:c5:00.0/driver`, `awk '$1=="amdgpu"' /proc/modules` |
| GPU dependencies | split into DLKM: `amdgpu` + `amdxcp`, plus 13 shared `drm_*`/`ttm`/`video` modules | `modinfo -F depends amdgpu` |
| NPU driver | `amdxdna`, bound to `1022:17f0`; live srcversion `6F5B77B5…` | `lsmod`, `/sys/module/amdxdna/srcversion` |
| NPU source | XRT 2.23.0, on disk, the same commit (`558f164`) the live module was built from | `/usr/src/xrt-amdxdna-2.23.0` |
| GPU source, running kernel | **headers only** — `drivers/gpu/drm/amd/amdgpu/` below `linux-hwe-7.0-headers-7.0.0-38` has `Kconfig` and `Makefile` and **no `.c`** | `ls /usr/src/linux-hwe-7.0-headers-7.0.0-38/drivers/gpu/drm/amd/amdgpu/*.c` |
| GPU source, AMD out-of-tree | `amdgpu` DKMS 6.16.13-2278356.24.04, **1024 `.c`**, builds `amdgpu`+`amdttm`+`amdkcl` as modules; its DKMS build dir is only `kernel-6.8.0-146` | `/usr/src/amdgpu-6.16.13-2278356.24.04`, `/var/lib/dkms/amdgpu/` |
| NPU reference source | XRT 2.23.0, on disk, the same commit (`558f164`) the live module was built from | `/usr/src/xrt-amdxdna-2.23.0` |
| Build environment | out-of-tree module builds work; Secure Boot **off**; passwordless sudo; kernel source network-reachable | `mokutil --sb-state`, `build-replacement/build-module.sh` |
| Display risk | **none present** — no X or Wayland session, no `/dev/dri` at all (the GPU function is unbound); headless SSH only, so rebinding the GPU cannot take a console down | `who`, `loginctl list-sessions`, `ls /dev/dri` |

Two consequences. Replacement-vs-scratch is still a real choice for the NPU,
where the compiling source for the running kernel sits on disk and is already
proven to load. For the GPU it is a real choice with a caveat that Phase 0
answers: AMD's own out-of-tree `amdgpu` source is here and is written to build
across kernels, but its DKMS build dirs target `6.8.0-146`, so building it for
`7.0.0-38` is the open question, not an assumed win. On this node the GPU is already unbound, and the
console is not on it (headless), so rebinding costs no display — but nothing can be
bound until the wedge is cleared by a reboot (see
`docs/driver-status/replacement-load-readiness.md`).

## Execution status, 2026-10-14 23:33–00:10 UTC (measured)

What is done, what is blocked, and by what — so nobody re-derives it:

| thing | state | evidence |
|---|---|---|
| One command builds the replacement `.ko` for `7.0.0-38-generic` | **done** | `bash tools/check-loadable-replacement.sh` → exit 0, from an **empty** `build-replacement/` (fetch → extract → build → identity → link audit); transcript `docs/validation-evidence/replacement-build-from-scratch.txt` |
| Identity is honest and distinct | **done** | built srcversion `7C39B0BF2FC38547B9EB678` ≠ shipped `9BDBC866F55BF296F1B7FA2`; vermagic `7.0.0-38-generic SMP preempt mod_unload modversions`; 311 PCI aliases identical to shipped (`diff` = 0) |
| The module will load once the name is free | **proved as far as this boot allows** | 1129 symbols needed, **0 missing, 0 CRC mismatch** vs `/lib/modules/7.0.0-38-generic/build/Module.symvers`; and a throwaway out-of-tree module built the same way `insmod`-ed successfully (`hello_probe … Live`, rc 0), proving the loader works |
| Binding `0000:c5:00.0` with our module | **BLOCKED, environmental** | the stock `amdgpu` is stuck in `Unloading` (22:15 oops), so `rmmod amdgpu` and `insmod` of ours both return `Device or resource busy`. `bash tools/load-replacement-gpu.sh --preflight` reports it; the swap is one command after a reboot |
| One-command load + rollback | **done, unexercised** | `sudo bash tools/load-replacement-gpu.sh` / `--rollback`; `--preflight` changes nothing and is what runs today |
| The library suite | **green modulo 18 GPU skips** | `bash tools/verify-baseline.sh` → 101/101 "passed", 0 failed (83 ran, 18 skipped, all `gpu-*` exit 77 because no GPU is bound). The brief's "green with no skips" needs a bound GPU and is **not** claimed |
| Provenance names all four moved files | **done and asserted** | `driver/PROVENANCE.md` lines 52–55; `bash tools/check-provenance-queue-path.sh` → PASS (also checks the report's row 2.4) |
| Hygiene: no `.yours`, ignore rules, SwiGLU fixture | **done and asserted** | `bash tools/check-hygiene.sh` → PASS |

Not determinable on this node: whether the bound-and-running replacement passes
`gpu-*` with zero skips, whether `dmesg` is clean on a real bind, and the source
diff of our module against the shipped one at byte level (ours is upstream
`v7.0.14` built with this toolchain; the shipped one is Ubuntu's build of the
same release).

Reporting note, not a fix: `.build/` (210 files, 63 MB) is **tracked** yet holds
build outputs, including `amdoss.ko`. It is also load-bearing evidence for
`tools/check-phase2.sh` rows 2.1–2.3, which read `aie2_*.o` and `.cmd` from it,
so untracking it here would break that harness. Left as-is deliberately.

## Architecture, decided

- Own the two PCI functions `1002:1586` and `1022:17f0`; coexist with everything
  else on the machine (`drm`, `ttm`, `gpu_sched`, `amdgpu`'s GoV, the MXM/ACPI
  paths) rather than replacing the shared layers.
- The driver's bound/ready state must be readable from the driver itself —
  a module identity (name, `MODULE_VERSION`, srcversion) and a node under
  debugfs or sysfs — so "my driver is running" is a measurement, not a claim.
- The library's suite is the acceptance, unchanged and un-parameterised. It must
  stay green with `amdgpu` absent and with `amdxdna` ours.

## Phases

Each phase ends with something measurable, and the machine is left in a
recoverable state at every point. `rmmod` + `modprobe` restores stock.

### Phase 0 — prove the build (hours) — **RUN, result below**

Build an `amdgpu` (and `amdkfd`, which `amdgpu` needs for `/dev/kfd`) as an
out-of-tree module against `/lib/modules/$(uname -r)/build`, without loading it.
The base is AMD's source at `/usr/src/amdgpu-6.16.13-2278356.24.04`, whose
`dkms.conf` already declares `BUILT_MODULE_NAME` entries for `amdttm` and
`amdkcl`, so the module boundaries match. Rebuild `amdxdna` from the XRT source
already proven to work, to re-establish the NPU side of the baseline.

#### Phase 0 result (measured 2026-10-14)

The base **does not build for this kernel, and refuses by design.**

```
$ cd build-gpu/src && make KERNELVER=7.0.0-38-generic
Makefile:62: *** dma_resv->seq is missing. exit....  Stop.
```

`make` was not parallel-safe (the `-j` run raced `configure` and exited 2), and
the serial run then failed on the `Makefile:60` KCL macro check.
`/lib/modules/7.0.0-38-generic/build` reports its kernel as **7.0.14**, whose
`dma_resv` no longer has `seq`. The consuming code is isolated: the check is the
single guard at `Makefile:60`, against exactly seven `dma_resv` sites under
`amd/`.

Two findings follow. AMD's out-of-tree `amdgpu` cannot be the base for a
`7.0.0`-class kernel without patching the `dma_resv` API surface it was written
against. And a modern kernel's own `amdgpu` cannot be fetched the easy way
either: no `linux-hwe-7.0` source package exists (`E: Unable to find a source
package for linux-hwe-7.0`; `linux-source` in apt is 6.8.0), and the Ubuntu
kernel git is a 403 from here. `git.kernel.org` is reachable — `linux` v7.0 is a
real tag — so the authoritative tree for `7.0.14` is obtainable over git, which
makes the rebuild-the-kernel path viable.

This changes the base decision rather than the target. The GPU half is a source
problem before it is a driver problem, and the smallest honest next step is not
"port AMD's DKMS shims forward" — it is to build the `7.0.14` kernel's own
`amdgpu` from the upstream tree and use that as the base, then make the driver
ours in Phase 1-2.

The matching tree is confirmed obtainable: `refs/tags/v7.0.14` exists in
`https://git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git`
(`b38d6c0b6e7f…`), `/boot/config-7.0.0-38-generic` is present to seed the
configuration, and the machine has 32 cores and 197 GB free.

One constraint the build must respect: the running kernel has `CONFIG_MODVERSIONS`
enabled (`/boot/config-$(uname -r)`) and ships `Module.symvers`
(`/lib/modules/$(uname -r)/build/Module.symvers`, 2380508 bytes). So an `amdgpu.ko`
built from a vanilla `v7.0.14` tree will refuse to load against the running
kernel's already-loaded `drm`/`ttm` modules unless it is built with the running
kernel's `Module.symvers` — the tree's own copy would carry different symbol
CRCs. Building against `/lib/modules/$(uname -r)/build` for the shared symbols,
with `amdgpu`'s own sources from the `v7.0.14` tag, is the shape to try first;
`vermagic` and symbol CRC agreement are what the acceptance must show.

- Files: `/home/jdziat/code/xdna-driver/build-replacement/` (scripts + logs).
- Acceptance: one reproducible command produces `amdgpu.ko` on this machine
  from that base; the report prints its `vermagic` and srcversion beside the
  shipped module's `9BDBC866F55BF296F1B7FA2`, and names the exact error and the
  minimal correction if the source does not build against `7.0.0-38`. If the
  out-of-tree base cannot be made to build, the fallback is the kernel's own
  `amdgpu` source for `7.0.0-38`, which is not on disk and must be fetched.
- **Result: the fallback is what is needed.** Build the `7.0.14` kernel's own
  `amdgpu` from the upstream `linux` tree at the matching rangetag, and report
  `amdgpu.ko` with its `vermagic` and srcversion beside `9BDBC866F55BF296F1B7FA2`.
  The upstream `linux` v7.0 tag is reachable and is the authoritative source.
- **No module is loaded, unbound or written to `/lib/modules` in this phase.**

### Phase 1 — bind our own module (days)

Give the built module our identity: `MODULE_VERSION("amdoss-0.1")`, our
description, a driver-identity node, and the packaging rename. Then bind it —
the one step that costs the local display.

- Files: `/home/jdziat/code/xdna-driver/src/driver/amdxdna/amdxdna_pci_drv.c`,
  `/home/jdziat/code/xdna-driver/build-replacement/`.
- Acceptance: `insmod` of our module binds `1022:17f0` **and**, separately,
  the GPU replacement binds `0000:c5:00.0`; `modinfo` and the identity node
  report ours; `dmesg` is clean; the suite is green; rollback is one command.
- Gate (see below): the GPU half of this phase needs a display decision from
  the person before it runs.

### Phase 2 — own the NPU queue path (days)

Move the command-submission path out of the vendored source into code this
project owns, beginning with the parts the library already exercises
(`npu-passthrough`, `npu-parallel`, `npu-debug-buffer`, hang recovery).

- Files: `src/driver/amdxdna/aie2_ctx*.c`, `aie2_message.c`, `aie2_hwctx.c`.
- Acceptance: for each subsystem moved, a suite test that exercises it stays
  green, and the moved code is named in the driver's provenance file.

### Phase 3 — own the GPU bring-up (weeks)

The GPU side in we-own-it code: PCI probe, BAR mapping, GMC/VRAM bring-up, the
GFX IP block, then the DRM render node and `/dev/kfd`.

- Acceptance per subsystem, in order:
  1. the device probes and initialises with `amdgpu` never loaded;
  2. `renderD128` appears and `amdoss_gpu_open` succeeds;
  3. `ctest -R 'gpu-'` is green (the PM4/AQL path already built in the library);
  4. `/dev/kfd` serves a dispatch, so `gpu-kfd-scratch` passes without `amdfd`.

### Phase 4 — converge, then ship in-tree

Fold our code back into the kernel's `drivers/gpu/drm/amd` source, build the
kernel with ours selected and the distro modules masked, and load it at boot
with no `insmod`. Acceptance: the machine boots into our driver, the identity
node agrees, and the full suite is green.

## Safety gates

1. **The display.** `0000:c5:00.0` is one function; binding a replacement
   detaches `amdgpu` from it, and the live X session goes with it. The person
   works over SSH, so testing can proceed headless — but the moment is theirs to
   choose. No GPU rebind runs without their go-ahead for this phase.
2. **`/lib/modules` and DKMS.** Never overwrite the stock modules. Load by
   explicit path until Phase 4, so `rmmod` + `modprobe` is always the way back.
3. **The NPU swap already made.** Live `amdxdna` is currently a rebuild of
   AMD's 2.23.0 source with `MODULE_VERSION` changed. Phase 1 replaces it with
   something whose identity is honest.
4. **Out-of-scope work is named, not silently dropped.** Private/persistent
   queues remain unreachable on this driver (`userq_ip_mask=0x0`); that is a
   measured property of the driver, recorded in `PLAN-implementation.md`.

### Doc integrity — corrected here, and one defect handed on

Corrected in this commit: the "GPU bound, refcount 1" and "an X session is live on
the GPU" rows (both false after the 22:15 wedge); the `REPORT-driver.md` row 2.4
evidence grep, which named three of the four moved `aie2_*.c` files and omitted
`aie2_hwctx.c`; the row 3.6 claim `100% passed … out of 23`, which contradicted
the report's own §6 (5 run / 16 skip / 2 not-run) — measured split is 5 / 18 / 0;
and the `PLAN.md` claims `ctest is 95 of 95 with no skips` (three places), which
are true only on a bound GPU and are now stated as measured (101 / 83 / 18 / 0).

Also corrected: every build srcversion this tree had recorded. The built module's
srcversion drifts with each rebuild — `227E9DF0DD59E9D9F570B16` →
`C3A8AEFA798EA43B9673501` → `4F5C8C3B57F8DA15B66C039` → this run's
`7C39B0BF2FC38547B9EB678` — so no document should quote one as current. The one
that matters is the shipped reference `9BDBC866F55BF296F1B7FA2`, which is fixed,
and ours, which the acceptance command prints.

**Defect handed on, not fixed:** `.build/amdoss-module/` is **tracked** (210
files, 63 MB) even though it is a build tree, and its source entries are
*absolute symlinks into the tree that last ran the harness* — the committed ones
point at `3fa4ec70…/trees/66/…`, and a run in any other copy re-points them at
itself. So every `.build` file changes on every run, in every copy, and the
committed state is stale for everyone. It is left tracked because
`tools/check-phase2.sh` rows 2.1–2.3 read `aie2_*.o` and `.cmd` out of it; the
fix is to have the check build it on demand from `driver/amdxdna/*.c` and
`.gitignore` the directory. I did not commit my run's `.build` changes: the
branch diff carries only intended files.

## What this plan does not claim

A driver that loads is not a driver that is feature-complete against an OEM
driver. The phases above are ordered so every step is reversible and every step
is bounded by the library's existing tests rather than by assertion. Where a
capability is absent (user queues, a second GPU, SR-IOV), the plan says so and
records the measurement, in the same way the userspace plan already does.
