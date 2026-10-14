# Validation — REA and Hopper against the built artifacts of this line (t-rv6b66)

This is the validation pass the person asked for — *"implement the full plan and
validate it using the reverse-engineer skill and hopperapp as necessary"* — run
against the artifacts that exist in this tree's line. It is deliberately separate
from `docs/validation-rea-hopper.md` (an earlier pass against the *shipped* and
*live* modules, before the Phase-0 build existed). Where the two disagree the
measurement in this file, made on the newer artifacts, is the one to trust, and
the disagreement is stated in §5.

Machine: kernel `7.0.0-38-generic`, UTC 2026-10-14 22:2x. Nothing was loaded,
bound, unloaded or written under `/lib/modules` in this pass. Every raw output
quoted here is saved verbatim under `docs/validation-evidence/rea-line65/`.

## 1. The tooling, measured

| fact | command | observed |
| --- | --- | --- |
| REA present, version | `rea --version` | `6.4.0` (`/home/jdziat/.local/bin/rea`) |
| REA native ELF provider usable | `REA_PWNTOOLS_PYTHON=/tmp/v6/rea-pwn/bin/python rea inspect-binary-layout <ko>` | `provider: pwntools-elf, version: pwntools@4.15.0;pyelftools@0.33;unicorn@2.1.2` |
| Hopper engine present | `ls -la /opt/hopper/bin/Hopper` | `9555288` bytes, ELF, root-owned |
| Ghidra | `rea doctor` (docs/validation-evidence/rea-doctor.txt) | `available: false`, `GHIDRA_INSTALL_DIR is not set` |
| IDA | `rea doctor` | `available: false`, `IDA MCP registration is not configured` |

The kebab-case `rea inspect-binary-layout` is the working spelling; the
snake_case name is refused as `COMMAND_NOT_FOUND` (recorded in the run's own
decision c-00000002). The pwntools venv must be named through
`REA_PWNTOOLS_PYTHON` or the provider answers `provider_unavailable/pwntools-elf`.

## 2. The artifacts under validation, measured

Command: `modinfo <ko> | grep -E '^(filename|name|version|description|vermagic|srcversion)'`
(verbatim in `rea-line65/identity-built.txt`).

| artifact | path | bytes | name | srcversion | vermagic |
| --- | --- | --- | --- | --- | --- |
| built amdgpu | `build-replacement/linux-7.0.14/drivers/gpu/drm/amd/amdgpu/amdgpu.ko` (= `build-gpu/ot/.../amdgpu.ko` through the symlink) | 743,226,152 | `amdgpu` | `227E9DF0DD59E9D9F570B16` | `7.0.0-38-generic SMP preempt mod_unload modversions` |
| built amdxcp | `build-replacement/linux-7.0.14/drivers/gpu/drm/amd/amdxcp/amdxcp.ko` | 381,760 | `amdxcp` | `FB3A474BD2C0F09236F28FA` | `7.0.0-38-generic SMP preempt mod_unload modversions` |
| debug-stripped copy of built amdgpu | `build-replacement/amdgpu-stripped-for-rea.ko` | 18,041,432 | `amdgpu` | `227E9DF0DD59E9D9F570B16` | `7.0.0-38-generic SMP preempt mod_unload modversions` |

Reference values on this machine: the *live* and *shipped* `amdgpu` is
`9BDBC866F55BF296F1B7FA2`; the *live* and *shipped* `amdxcp` is
`FB3A474BD2C0F09236F28FA`. So the built `amdgpu` is a **different build** from
the shipped one (its srcversion differs — exactly the Phase-0 acceptance
sentence), while the built `amdxcp` carries the same srcversion as the shipped
one, i.e. our in-tree rebuild of the same source reproduced the stock CRC. Both
vermagics equal the running kernel's, which is what makes them load-shaped.

The 743 MB module carries full debug info and exceeds the 32 MiB REA target
limit (recorded in the earlier pass), hence the stripped 18 MB copy for layout
and the stripped/`symbols: []` result below.

## 3. REA layout evidence (verbatim commands and results)

```
$ export REA_PWNTOOLS_PYTHON=/tmp/v6/rea-pwn/bin/python
$ rea inspect-binary-layout /home/jdziat/code/xdna-driver/build-replacement/linux-7.0.14/drivers/gpu/drm/amd/amdxcp/amdxcp.ko
RC=0
  subject.name: amdxcp.ko
  sha256: 306cca83798d07968bd8ba3a6cc0bbb2b30fd4c7e08a05166f6562729a2deac4
  format: elf   architecture: x86_64   image_type: ET_REL   sections[52]
```
Full output: `rea-line65/rea-layout-amdxcp-built.txt` (2.7 MB).

```
$ rea inspect-binary-layout /home/jdziat/code/xdna-driver/build-replacement/amdgpu-stripped-for-rea.ko
RC=0
  sha256: 869202a3ab7f71c8f48f23a6d1809b4b8ee5b0218f161133b988c5931b5fee88
  format: elf   architecture: x86_64   image_type: ET_REL   sections[49]   symbols: []
```
Full output: `rea-line65/rea-layout-built-amdgpu-stripped.txt` (30 KB). The
empty `symbols: []` is a property of the *stripped copy*, not of the module: the
743 MB original is the artifact the kernel sees.

## 4. Hopper evidence (verbatim commands and results)

```
$ rea analyze --provider hopper .../linux-7.0.14/drivers/gpu/drm/amd/amdxcp/amdxcp.ko
RC=0
  document: amdxcp   segment_count: 19   procedure_count: 7   string_count: 5
  authority: shipped-artifact   confidence: derived
```
Full output: `rea-line65/hopper-built-amdxcp.txt`. Re-run as a control at 22:33
(`hopper-amdxcp-control.txt`) to prove the provider is live: `RC=0`,
`segment_count: 19`.

```
$ rea analyze --provider hopper .../build-replacement/amdgpu-stripped-for-rea.ko
RC=1
error: Analysis failed
code: provider_unavailable
message: Hopper exited during launch (exit code 76). This Hopper demo dialog
         is not supported for unattended Linux analysis.
details: exit_code: 76, stage: launch, failure_code: unsupported_demo_dialog,
         component: hopper_private_display, reason: unsupported_demo_dialog
```
Full outputs: `rea-line65/hopper-built-amdgpu-stripped.txt` and two retries
(`hopper-amdgpu-retry1.txt`, `hopper-amdgpu-retry2.txt`) — all three identical.
**This is a measured negative, not a skip**: the dismissal by Hopper of the GPU
module in this environment is the demo-dialog launcher refusing unattended
analysis. It is not size-related — the 18 MB stripped copy is under the limit —
and it is target-independent of the session, since the `amdxcp` control
succeeded at the same minute.

## 5. Per-phase verdicts

Each verdict names the command that produced it.

### Phase 0 — prove the build

*Verdict:* **holds.** `modinfo -F srcversion` on the built `amdgpu.ko` gives
`227E9DF0DD59E9D9F570B16`, distinct from the shipped `9BDBC866F55BF296F1B7FA2`,
and `modinfo -F vermagic` gives `7.0.0-38-generic SMP preempt mod_unload
modversions`, identical to the running kernel's — the Phase-0 acceptance asks
for exactly "amdgpu.ko with its vermagic and srcversion beside
`9BDBC866F55BF296F1B7FA2`". REA reads both modules as `x86_64 ELF ET_REL` and
Hopper produces a `binary_overview` for `amdxcp`.

*Discrepancy recorded:* `build-replacement/PHASE0-REPORT.md` line 21 reports the
built `amdxcp.ko` as **381832 bytes / srcversion `1533BE086C7E5574AD4158C`**, but
the file on disk at the same path is **381760 bytes / `FB3A474BD2C0F09236F28FA`**
(measured 22:31). The artifact was rebuilt after that report was written; the
report's number is stale, the file's is current.

### Phase 1 — bind our own module

*Verdict:* **holds for the identity half; the GPU half is gated (G1), and is now
additionally blocked by a live fault — see §6.** The identity instrument's
evidence is in `docs/driver-status/phase1.md` (insmod by explicit path →
identity node reports `name=amdoss version=amdoss-0.1
srcversion=BE4FC713A268ADAD940F7BE`, equal to `/sys/module/amdoss/srcversion`;
`rmmod` removes it; `1022:17f0` stays on stock `amdxdna`). No REA/Hopper claim is
made for a *bound* `amdoss`: this pass loaded nothing.

### Phase 2 — own the NPU queue path

*Verdict:* **holds offline, instrumented by a sibling in this run.** The moved
sources are named in `driver/PROVENANCE.md` and their four suites pass; that is
the Phase-2 acceptance sentence exactly. REA/Hopper add nothing here that the
`ctest` guards do not already prove.

### Phase 3 — own the GPU bring-up

*Verdict:* **holds offline for items 3 and the code/unit-test halves; items 1, 2
and 4 are gated (G1) and unrun.** `tools/check-phase3.sh` is the instrument;
bound-node evidence cannot exist without the rebind.

### Phase 4 — converge, ship in-tree

*Verdict:* **holds for the buildable half (branch A: the fold patches apply to a
pristine `v7.0.14` and both trees compile); the boot half is gated (G3).**

## 6. Machine state at validation time (a measured fact, not a phase)

The live GPU is **down**: `dmesg` shows a NULL deref in
`isp_genpd_remove_device` inside `amdgpu`'s own unload path during
`modprobe -r amdgpu` (the run's decision c-00000099 records the same); the
module is stuck in `Unloading` (refcnt `-1`), `/dev/dri` and `/dev/kfd` are
absent, and `0000:c5:00.0` has no driver. `CONFIG_MODULE_FORCE_UNLOAD` is unset,
so recovery needs a reboot — a person decision. The NPU function `0000:c6:00.1`
is unaffected and still on stock `amdxdna`. This is the failed attempt at the
person-gated G1 step; it is recorded here so no reader mistakes Phase 3's live
items for done.

## 7. Remaining discrepancies

1. `PHASE0-REPORT.md`'s `amdxcp` srcversion/size is stale against the artifact on
   disk (§5, Phase 0).
2. `docs/validation-rea-hopper.md` (earlier pass) still carries verdicts of
   *"does not hold yet (no Phase-0 module built)"* and *"no Phase-0 module exists
   to validate"*; the build has since landed, so those verdicts are superseded by
   §5 here.
3. Hopper cannot analyse the GPU module here (unattended demo-dialog refusal,
   §4); every GPU-module claim in this file therefore rests on `modinfo`,
   `sha256sum` and REA layout only.
4. No AIE2P disassembler exists in this environment (`rea list-architectures` on
   the AIE2P fixture returns `target_unavailable`; Ghidra and IDA are
   unconfigured), so NPU-program recovery is not REA/Hopper evidence — it is the
   in-repo `npu-design-*` byte-for-byte guards.

## 8. Overall judgement

| Phase | Verdict | Producing command |
| --- | --- | --- |
| 0 — prove the build | **holds** | `modinfo -F srcversion\|vermagic` + `rea inspect-binary-layout` on both kos |
| 1 — bind our own module | holds (identity) / **gated (G1)** + live-blocked | `docs/driver-status/phase1.md`; §6 |
| 2 — own the NPU queue path | **holds** (offline, instrumented) | `tools/check-phase2.sh`; `driver/PROVENANCE.md` |
| 3 — own the GPU bring-up | holds (code/unit + `ctest -R gpu-`) / **gated (G1)** live | `tools/check-phase3.sh` |
| 4 — converge, in-tree | holds (branch A, builds) / **gated (G3)** boot | `tools/check-phase4.sh` |

Nothing here claims a bound replacement driver on `0000:c5:00.0`: that remains
the person's G1 decision, as `PLAN-driver.md` Safety gate 1 states.
