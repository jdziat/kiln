# Combined validation — the loadable replacement driver against stock, with the reverse-engineer skill

Owner: task `t-e7kzb6` ("reverse engineer validation"). This document is the C/D half of
the decomposition `(A | B) > C > D`: A built the NPU/XDNA (`amdoss`) replacement, B built
and bound the GPU replacement stack, C validates the combined replacement against stock
with the reverse-engineer skill, D exercises it with hopperapp. It integrates the child
parts and the per-phase verification records; every claim below names the file or command
that carries it, and nothing here is copied from a plan note.

## 0. What "hopperapp" is on this host (part D)

There is no separate `hopperapp` binary. "Hopper" is the Hopper Disassembler application at
`/opt/hopper/bin/Hopper` (ELF 64-bit LSB pie executable, x86-64, stripped, BuildID
`e703f1211530a4703ae5708fb8a2ff808cf20a6c`), and the reverse-engineer skill drives it
through REA (`rea analyze --provider hopper`); the REA bridge to it is
`rea-agents/dist/application/LinuxHopper.js`. Part D is therefore *exercising the Hopper
engine through REA on the built modules*, which is what §2 records — not a separate tool.

## 1. The replacement artifacts, measured

Measured by `modinfo`/`stat` at write time (2026-10-14 22:39). The GPU module was rebuilt
during this run, so its srcversion below is the current one, not an earlier build's.

| Artifact | Path | Size | srcversion | vermagic |
| --- | --- | --- | --- | --- |
| replacement `amdgpu.ko` | `build-replacement/linux-7.0.14/drivers/gpu/drm/amd/amdgpu/amdgpu.ko` | 743,271,256 | `4F5C8C3B57F8DA15B66C039` | `7.0.0-38-generic SMP preempt mod_unload modversions` |
| replacement `amdxcp.ko` | `.../drivers/gpu/drm/amd/amdxcp/amdxcp.ko` | 381,760 | `FB3A474BD2C0F09236F28FA` (identical to stock) | same |
| replacement `amdoss.ko` | `.build/amdoss-module/build/amdoss.ko` | 1,058,944 | per `modinfo`; identity node reports the *running* module | same |
| stock `amdgpu.ko` | `/lib/modules/7.0.0-38-generic/kernel/drivers/gpu/drm/amd/amdgpu/amdgpu.ko` | — | `9BDBC866F55BF296F1B7FA2` | same |
| stock `amdxcp.ko` | `.../amdxcp/amdxcp.ko` | — | `FB3A474BD2C0F09236F28FA` | same |

Replacement `amdgpu.ko`: 311 aliases, `depends:` = `amdxcp,drm_display_helper,ttm,gpu-sched,
drm_panel_backlight_quirks,drm_buddy,cec,drm_suballoc_helper,drm_exec,video,drm_ttm_helper,
i2c-algo-bit`. Evidence: `docs/validation-evidence/stock-vs-replacement.md` §"Identity
table" and `stock-vs-replacement/identity-*.txt`.

## 2. Part C — the replacement against stock, with the reverse-engineer skill

### 2.1 REA and Hopper: what actually ran

Full command/output record: `docs/validation-evidence/stock-vs-replacement.md` (346 lines,
17 raw captures); negative record: `docs/validation-evidence/rea-negative/` with narrative
in `docs/hardware-validation.md` §"Reverse-engineering validation of the built modules".

- **REA succeeded on the small modules.** `rea inspect-binary-layout` on stock and
  replacement `amdxcp.ko` returned layouts (stock `sections[39]`, replacement
  `sections[52]`): `stock-vs-replacement/rea-layout-stock-amdxcp.txt`, `...-repl-amdxcp.txt`.
  Requires `REA_PWNTOOLS_PYTHON=/tmp/v6/rea-pwn/bin/python`, or REA answers
  `provider_unavailable`.
- **Hopper succeeded through REA on `amdxcp` and `amdoss`.** Stock vs replacement `amdxcp`
  returned *identical* overviews — 19 segments, 7 procedures, 5 strings, same digest
  `09770af21e8c334eb183693a66ed460ab3a372a3b520721e635ad997ba19114f`, same workflow digest
  `76a860da18f9852933dd997837cfa5141714b18d9165c18e00dd933dff060330` — corroborating the
  identical srcversion. `amdoss` yielded `procedure_count: 558` (1251 strings).
- **Both tools refuse the 743 MB `amdgpu.ko`.** REA: `invalid_request`/`out_of_range` against
  a 33,554,432-byte limit, still refused after `objcopy --strip-debug`
  (`rea-layout-refusal-repl-amdgpu-stripped.txt`). Hopper via `rea analyze --provider
  hopper`: `provider_unavailable`, Hopper exit 76 `unsupported_demo_dialog`
  (`hopper-analyze-refusal-repl-amdgpu.txt`).
- **REA on replacement `amdoss`** hit a 64 MiB reply budget (`unreadable_output`) on the
  inspect path while Hopper's analyze path still returned the 558-procedure overview.
- **The native-ELF `amdgpu` identity claim is therefore carried by substitute evidence**,
  not by REA/Hopper (§2.2). This is the honest limit of the reverse-engineer skill here and
  is recorded as a refusal, not claimed as a success.

### 2.2 Substitute evidence, and a fresh independent ABI check

| What the REA step would establish | How it is evidenced instead |
| --- | --- |
| ELF identity (class/type/machine) | `objdump -f`: `elf64-x86-64`, `i386:x86-64`, `HAS_RELOC, HAS_SYMS` |
| entry/exit symbols present | `readelf -s`: `amdgpu_init` / `amdgpu_exit` (`objdump-d-amdgpu-init.txt`) |
| module identity + aliases | `modinfo`: name `amdgpu`, 311 aliases, srcversion above |
| ABI compatibility with the booted kernel | `modprobe --dump-modversions` vs the booted kernel's `Module.symvers`: **1129 imported symbols, 0 absent from the kernel, 0 CRC mismatches**, spot checks `module_layout 0xd954c786`, `drm_ioctl 0x8666a5cb`, `drm_dev_register 0x83f26fd9`, `amdgpu_xcp_drm_dev_free 0x2230ce0e` all MATCH — `docs/validation-evidence/abi-modversions-crc-built-amdgpu.txt` (run by this task; reproduce block inside) |
| the in-repo recovery chain | `tools/npu/import_design.py`, the `npu-design-*` guards, `docs/hardware-validation.md`, `docs/kernel-toolchain.md` — `docs/validation-evidence/recovery-chain-in-repo.txt` |

Disassembly identity: `docs/validation-evidence/objdump-d-amdgpu-init.txt`,
`objdump-readelf-amdoss.txt`, `readelf-amdgpu-identity-abi.txt`.

## 3. Per-phase acceptance status

Source of each acceptance sentence: `PLAN-driver.md`. The instrument each row names was
**run**, not read.

| Phase | Instrument / reading | Result |
| --- | --- | --- |
| 0 — prove the build | out-of-tree `amdgpu.ko` + `amdxcp.ko`; modpost symbol/CRC check | **holds** — both modules built, vermagic exact, every imported symbol resolved with a matching CRC (independently re-checked in §2.2), 0 undefined-symbol entries |
| 1 — bind our own module | `tools/build-npu-module.sh` + `sudo tools/check-npu-identity.sh` (there is no `tools/check-phase1.sh` in this tree; part 49 wrote one as a thin wrapper on its own branch) | **holds (NPU half)** — `sudo tools/check-npu-identity.sh` exit 0 with 14 PASS / 0 FAIL (part 49's wrapper prints `VERDICT: PASS`); `modinfo -F version` → `amdoss-0.1`; identity node reports `name=amdoss version=amdoss-0.1 srcversion=BE4FC713A268ADAD940F7BE`; `rmmod amdoss` removed the node and left `amdxdna` bound. Item 1.7 (GPU half) is the GPU part's. `docs/driver-status/phase1.md` |
| 2 — own the NPU queue path | `tools/check-phase2.sh` | **holds** — `VERDICT: PASS - phase 2 acceptance holds (module, objects, 4 suites, provenance)`; the four owned objects compile (`Kbuild=yes built=yes dot.cmd=yes modlist=yes cc-log=yes`), `PROVENANCE.md` classifies them as owned, and `npu-passthrough`/`npu-parallel`/`npu-debug-buffer`/`npu-recovery` each PASS. `docs/driver-status/phase2-verification.md` |
| 3 — own the GPU bring-up | `tools/check-phase3.sh`; live bind attempted | **build/design holds; live items are a measured negative** — instrument: `PASS: Phase 3 acceptance holds (3/3 steps)`; module compiles, `amdoss_gpu_probe`/`_bar_map`/`_gmc_sw_init` present, logic tests `ALL TESTS PASSED (0 failures)`, 0 placeholders. Items 3.4/3.5/3.7 (device probes, `renderD128`, `/dev/kfd` dispatch) **ATTEMPTED — MEASURED NEGATIVE**, §4. `docs/driver-status/phase3-verification.md`, `phase3-acceptance.md` |
| 4 — converge, then ship in-tree | `tools/check-phase4.sh` | **holds for branch A; boot gated on the person** — `BRANCH A PROVEN`, exit 0: both patches apply with no `.rej`, `CONFIG_DRM_ACCEL_AMDXDNA=y` and `CONFIG_DRM_AMDGPU=y` after `olddefconfig`, bounded in-tree builds of `drivers/accel/amdxdna/` and `drivers/gpu/drm/amd/amdgpu/` exit 0, NPU fold patch present. Item 4.5 (boot) is `PLAN-driver.md` gate 1, not attempted. `docs/driver-status/phase4-verification.md` |

The per-item version of this table — 25 rows, pass/fail/gated, each with its decisive
command — is `docs/driver-status/plan-driver-verification.md` on branch
`task/build-install-and-verify-the-npu-156051` (commit `573b136`, part 49's deliverable).
That branch did not merge cleanly into this tree (it conflicts over generated `.build/`
objects and logs only); it is the person's call which side survives, so it is read here and
deliberately not merged.

## 4. Part C's acceptance reading: the live bind is a measured negative

The Phase 3 acceptance sentence is "the `gpu-*` ctest suite is green with our module
bound". That reading was taken and it **does not hold**, for a cause outside the
replacement (`docs/driver-status/phase3-acceptance.md`; evidence
`docs/driver-status/evidence/load-transcript.txt`, `dmesg-after-rmmod.txt`,
`ctest-gpu-after-swap.txt`):

- the real holder of `/dev/dri/renderD128` was `salamander-server.service` (pid 200552),
  stopped along with `salamander-watchdog.timer`; no X server existed;
- `sudo modprobe -r amdgpu` faulted inside the **stock** module's own unload path —
  `RIP: isp_genpd_remove_device+0xc/0xf0 [amdgpu]`, NULL read at `fffffffffffffffb8`,
  via `amdgpu_driver_unload_kms → amdgpu_pci_remove → bus_remove_driver`;
- the stock `amdgpu` is now trapped in `MODULE_STATE_GOING` and only a reboot clears it
  (`CONFIG_MODULE_FORCE_UNLOAD` is not set). Re-verified live at write time:
  `/proc/modules` → `amdgpu 21204992 -1 - Unloading`; `/dev/dri` and `/dev/kfd` absent;
  `amdxdna` still live;
- `gpu-*` ctest therefore reported "100% passed" only vacuously: 18 of 19 tests skipped
  (exit 77, `amdoss_gpu_open: -2`); only `gpu-code-object-abi` ran.

The replacement's own credentials are proven independently of the bind: srcversion
`4F5C8C3B57F8DA15B66C039` with exact vermagic and all 12 `depends:` modules present, and
every kernel symbol CRC matching (§2.2). Recovery and the recommended fresh boot are in
`docs/driver-status/phase3-acceptance.md`; the reboot is the person's decision
(`docs/driver-status/gated-steps.md`, gate G1).

## 5. Requirements walk (this task's ask)

| Requirement | Where it is answered | Evidence run |
| --- | --- | --- |
| "implement the full plan" — Phases 0–4 | §3 | each phase's own instrument, quoted verbatim; 25-row per-item table in `plan-driver-verification.md` |
| "validate it using the reverse-engineer skill" | §2 | REA/Hopper runs and refusals with exit codes, plus the substitute `modinfo`/`objdump`/`readelf`/CRC evidence |
| "and hopperapp as necessary" | §0, §2.1 | Hopper engine driven through REA; what it accepted (amdxcp, amdoss) and refused (amdgpu, exit 76) |
| validate the combined replacement **against stock** | §1, §2 | one identity row per artifact, stock vs replacement, plus the identical-digest Hopper comparison |

## 6. Honest limitations

- REA/Hopper cannot analyze the 743 MB native-ELF `amdgpu.ko` on this host; its identity is
  carried by `modinfo`/`objdump`/`readelf` plus the kernel-symbol CRC comparison.
- The live Phase 3 acceptance is not met and cannot be met without a reboot the plan gates
  on the person; it is recorded as a measured negative, not as a pass.
- `docs/validation-rea-hopper.md` was written before the modules were built and still
  carries "Phase 0 — does not hold yet (no module built)". That row is superseded by §1 and
  §3 here; that file is owned by another worker and is not edited by this task.
