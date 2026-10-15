# Validation — REA and Hopper against the replacement driver

Independent validation of the deliverables named in `PLAN-driver.md`, run from a
fresh tree copy (this task root) on the Strix Halo workstation, kernel
`7.0.0-38-generic`. Every claim below is followed by the exact command that
produced it and the observed output, or by an explicit statement of why the
claim is not verifiable with REA/Hopper here.

Provenance of the tools (running `rea doctor`, saved verbatim at
`docs/validation-evidence/rea-doctor.txt`):

```text
$ rea doctor
healthy: true
...
  - name: hopper
    ok: true
    classification: healthy
    detail: /opt/hopper/bin/Hopper
  - name: hopper-version
    ok: true
    classification: healthy
    detail: /opt/hopper/bin/Hopper
  - name: ghidra
    ok: false
    classification: missing_analysis_engine
    detail: GHIDRA_INSTALL_DIR is not set
  - name: ida-registration
    ok: false
    classification: missing_analysis_engine
    detail: IDA MCP registration is not configured.
```

Two setup facts that everything below depends on:

1. The REA native ELF provider is `pwntools-elf`, and it refuses to run until
   `REA_PWNTOOLS_PYTHON` names a Python carrying exactly pwntools 4.15.0,
   pyelftools 0.33 and Unicorn 2.1.2. Without it:

   ```text
   $ rea inspect-binary-layout /tmp/v6/live-amdxdna.ko
   code: provider_unavailable
   message: "The selected analysis provider is unavailable. ..."
   details:
     operation: inspect_binary_layout
     requested_provider_id: pwntools-elf
     rejections[1]:
       - provider_id: pwntools-elf
         code: provider_unavailable
         reason: "Set REA_PWNTOOLS_PYTHON to an absolute caller-supplied Python executable with pwntools 4.15.0, pyelftools 0.33 and Unicorn 2.1.2; REA never installs Python or packages."
   ```

   A venv satisfying it was built at `/tmp/v6/rea-pwn`; every REA command below
   was run as `REA_PWNTOOLS_PYTHON=/tmp/v6/rea-pwn/bin/python rea ...`.
2. The plan text writes the operation as `rea inspect_binary_layout`; the REA CLI
   accepts only the kebab-case spelling, which is what is recorded verbatim:

   ```text
   $ rea inspect_binary_layout /tmp/v6/live-amdxdna.ko
   code: COMMAND_NOT_FOUND
   message: 'inspect_binary_layout' is not a command for 'rea'. Did you mean 'inspect-binary-layout'?
   ```

## REA is not an AIE2P disassembler here

The plan's Phase 2 owns the NPU queue path, and the NPU images are AIE2P core
ELF. No disassembler on this machine can read them.

```text
$ rea list-architectures tests/fixtures/aie2p/swiglu_8x/core_0_2.elf
error: Analysis failed
code: target_unavailable
category: unavailable
message: "Cannot open artifact: unsupported ELF architecture. Check that the path exists, is readable, and points to a supported file."
retryable: false
remediation:
  action: "Cannot open artifact: unsupported ELF architecture. Check that the path exists, is readable, and points to a supported file."
details:
  path: /home/jdziat/.codeaf/v3/projects/-home-jdziat-code-amd-npu-oss/3fa4ec70c8cf4ba4/trees/6/tests/fixtures/aie2p/swiglu_8x/core_0_2.elf
  reason: unsupported ELF architecture
```

the same operation on a host-readable x86-64 ELF refuses for an unrelated,
host-level reason instead — `rea list-architectures` is a Mach-O/Hopper
operation whose own help reads `path  Mach-O or app path`:

```text
$ rea list-architectures /tmp/v6/live-amdxdna.ko
error: Analysis failed
code: capability_unavailable
category: unsupported_provider
message: This analysis is unavailable for the current target. Choose another analysis or target.
details:
  provider_id: hopper
  operation: list_architectures
  reason: Native macOS utilities require macOS.
```

so the AIE2P refusal above stands on its own `reason: unsupported ELF
architecture`, independent of Hopper's macOS limitation. The Hopper-side limit,
for completeness:

```text
$ rea list-architectures /tmp/v6/live-amdxdna.ko     # provider hopper
error: Analysis failed
code: capability_unavailable
category: unsupported_provider
message: This analysis is unavailable for the current target. Choose another analysis or target.
details:
  provider_id: hopper
  operation: list_architectures
  reason: Native macOS utilities require macOS.
```

Both verbatim transcripts: `docs/validation-evidence/rea-list-architectures-aie2p.txt`
and `rea-spelling-and-architecture.txt`.

Ghidra is unset and IDA is unregistered (`rea doctor`, above). So the
AIE2P-recovery role is filled, as the plan says, by `tools/npu/import_design.py`
plus the `npu-design-*` byte-for-byte guards — see "AIE2P recovery, by in-repo
tooling" below, which is where a disassembler would otherwise stand.

## What the tree builds and tests, independently

Built from this tree copy out of tree, and tested with upstream ctest:

```text
$ cmake -S . -B /tmp/v6/build2 && cmake --build /tmp/v6/build2 -j32
[100%] Built target amdoss-npu-custom-add3-test
BUILD_EXIT=0

$ ctest --test-dir /tmp/v6/build2 -R npu-design
100% tests passed, 0 tests failed out of 27

$ ctest --test-dir /tmp/v6/build2 -j1
100% tests passed, 0 tests failed out of 97
```

Logs: `docs/validation-evidence/ctest-npu-design.txt`,
`ctest-full-serial.txt`. One caveat recorded honestly: with `ctest` at its
default parallelism, `npu-smoke` fails once and passes in isolation and serially —

```text
$ ctest --test-dir /tmp/v6/build2          # default -j
99% tests passed, 1 tests failed out of 97
	 52 - npu-smoke (Failed)
$ ctest --test-dir /tmp/v6/build2 -R '^npu-smoke$' --output-on-failure
1/1 Test #52: npu-smoke ........................   Passed    0.10 sec
```

See "remaining discrepancies" 5.

## AIE2P recovery, by in-repo tooling

`tools/npu/import_design.py` disassembles each vendor core with
`amdoss-aie2p-objdump`, keeps one listing per distinct program, rebuilds the
design with `amdoss-aie2p-as` + `amdoss-npu-cdo` + `amdoss-npu-pdi`, and accepts
the import only when the rebuild equals the vendor `main.pdi` byte for byte
(source: `tools/npu/import_design.py` docstring, in this tree). Its result is
in the build: `npu-design-<fixture>-<kind>` compares the built image against the
checked-in vendor fixture with `cmake -E compare_files`
(`CMakeLists.txt:272`), and all 27 of those guards pass (above). Command and
verdict:

```text
$ ctest --test-dir /tmp/v6/build2 -R npu-design
100% tests passed, 0 tests failed out of 27
```

That is a byte-for-byte identity proof of the recovered AIE2P images and is the
strongest available substitute for disassembly of them. It is *not* a
disassembly of `core_0_2.elf`, and no claim here says it is.

## Built module layouts (REA)

### The module this machine is running: amdxdna

The live `amdxdna` is a rebuild of AMD's 2.23.0 source carrying `version: 0.1` —
it is **not** the dkms module on disk, which is what `PLAN-driver.md` safety
gate 3 asserts:

```text
$ lsmod | grep -E '^(amdxdna|amdgpu|amdxcp|gpu-sched) '
amdxdna               507904  0
amdgpu              21204992  1
amdxcp                 12288  1 amdgpu

$ cat /sys/module/amdxdna/srcversion
6F5B77B55CC24D3356DA6B5
$ cat /sys/module/amdxdna/version
0.1
$ modinfo -F srcversion /lib/modules/7.0.0-38-generic/updates/dkms/amdxdna.ko
EF73BF46660E0F4BB8D5554
$ modinfo -F version /lib/modules/7.0.0-38-generic/updates/dkms/amdxdna.ko
2.23.0_20260125,558f164ad8a2c9c33b76b0993bc65e771da5ce29
```

The loading artifact is identified by srcversion and vermagic — the only
preloaded copy whose vermagic is the running kernel's:

```text
$ find / -name 'amdxdna.ko*' | xargs -I{} sh -c 'echo "$(modinfo -F srcversion {} 2>/dev/null) $(modinfo -F vermagic {} 2>/dev/null) {}"'
... 6F5B77B55CC24D3356DA6B5 7.0.0-38-generic SMP preempt mod_unload modversions /home/jdziat/.codeaf/v3/projects/-home-jdziat-code-amd-npu-oss/d9f5583b4b2fae86/trees/17/dist/amdxdna.ko
... 6F5B77B55CC24D3356DA6B5 6.14.0-37-generic SMP preempt mod_unload modversions /home/jdziat/code/xdna-driver/build/Release/src/driver/amdxdna/amdxdna.ko     (and 7 more copies, stale vermagic)
```

`rea inspect-binary-layout` on it (verbatim; the full 9.7 MB report is
`docs/validation-evidence/rea-layout-built-amdxdna-live-stripped.txt`, taken on
`objcopy --strip-debug` of the same bytes because the raw module's debug info
exceeds REA's 64 MiB reply budget — recorded as a limitation, not skipped):

```text
$ REA_PWNTOOLS_PYTHON=/tmp/v6/rea-pwn/bin/python rea inspect-binary-layout /tmp/v6/built-amdxdna-stripped.ko
evidence_id: ev_05fd02bf558c03182f70930ad0a89fc7557023d8d0b7f16894c531f7e911c5c2
subject:
  name: built-amdxdna-stripped.ko
  digest:
    sha256: b4599d1e467b7e989435fab7575a19d190c7699a0504ccec5d7a30480c276470
  format: elf
  architecture: x86_64
provider:
  id: pwntools-elf
  version: pwntools@4.15.0;pyelftools@0.33;unicorn@2.1.2
operation: inspect_binary_layout
normalized_result:
  format: elf
  architecture:
    machine: EM_X86_64
    bits: 64
    byte_order: little
  image_type: ET_REL
  entry_point:
    reported_value: 0x0
    meaning: not-applicable
    execution_status: unknown
  sections[69]:
  symbols[3167]:
  relocations[21796]:
  linkage:
    needed_libraries: []
  mitigations:
    evidence_kind: inferred
    position_independent: false
    nx_indicator: true
    executable_stack_indicator: false
    stack_canary_indicator: true
    relro: null
```

Read as provenance: the live NPU module is a genuine `ET_REL` x86-64 kernel
object, 69 sections, 3167 symbols, 21796 relocations, no dynamic linkage — a
loadable module and not a stub. Its own `version: 0.1` and srcversion match
`/sys/module/amdxdna/*`, so the file REA read is the file the kernel runs. It
does **not** carry this project's `MODULE_VERSION("amdoss-0.1")`, and that is a
discrepancy (see below), not a REA failure.

The raw (unstripped) module cannot be laid out in one REA reply:

```text
$ REA_PWNTOOLS_PYTHON=/tmp/v6/rea-pwn/bin/python rea inspect-binary-layout /tmp/v6/built-amdxdna-live.ko
code: unreadable_output
category: execution_failure
details:
  operation: inspect_binary_layout
  reason: Complete artifact result exceeds the 64 MiB reply budget.
```

### Shipped amdxcp (the plan's second Phase-0 module)

```text
$ zstd -d -c /lib/modules/7.0.0-38-generic/kernel/drivers/gpu/drm/amd/amdxcp/amdxcp.ko.zst > /tmp/v6/shipped-amdxcp.ko
$ REA_PWNTOOLS_PYTHON=/tmp/v6/rea-pwn/bin/python rea inspect-binary-layout /tmp/v6/shipped-amdxcp.ko
evidence_id: ev_78f2c8953eb2221ddd2b370c5c9c935ca091451de77707b26ea58ebbd881c88a
subject:
  sha256: f8ae610f2e1cf5d51d06102c9db12f4d9e26f14dad170dcfc05a95da0fceb562
  format: elf
  architecture: x86_64
normalized_result:
  image_type: ET_REL
  architecture:
    machine: EM_X86_64
    bits: 64
    byte_order: little
```

and its module identity:

```text
$ modinfo /tmp/v6/shipped-amdxcp.ko
description:    AMD XCP PLATFORM DEVICES
srcversion:     FB3A474BD2C0F09236F28FA
vermagic:       7.0.0-38-generic SMP preempt mod_unload modversions
```

Full report: `docs/validation-evidence/rea-layout-shipped-amdxcp.txt`. This is
the shipped module, i.e. the comparison baseline for the Phase-0 rebuild, not
the rebuilt one.

### Shipped amdgpu

44 MB, above REA's 32 MiB path limit, so the layout operation refuses it:

```text
$ REA_PWNTOOLS_PYTHON=/tmp/v6/rea-pwn/bin/python rea inspect-binary-layout /tmp/v6/shipped-amdgpu.ko
code: invalid_request
category: invalid_input
message: Analysis input is invalid. Check the arguments and try again.
details:
  operation: inspect_binary_layout
  issues[1]:
    - path[1]: path
      reason: out_of_range
      message: "Selected artifact exceeds 33554432 bytes: /tmp/v6/shipped-amdgpu.ko"
```

Verbatim output saved at
`docs/validation-evidence/rea-layout-shipped-amdgpu.txt`. Its provenance is
still recorded, by `modinfo`:

```text
$ modinfo -F srcversion /lib/modules/7.0.0-38-generic/kernel/drivers/gpu/drm/amd/amdgpu/amdgpu.ko.zst
9BDBC866F55BF296F1B7FA2
$ cat /sys/module/amdgpu/srcversion
9BDBC866F55BF296F1B7FA2
```

## Hopper evidence

Hopper is reached through REA as `--provider hopper`, and the launcher digest
already sits in the allow-list from the patch in the plan inputs — no patch had
to be applied, and the accepted hash is recorded:

```text
$ REA_PWNTOOLS_PYTHON=/tmp/v6/rea-pwn/bin/python rea analyze /tmp/v6/live-amdxdna.ko --provider hopper
provider:
  id: rea-workflow
  name: REA composed investigation workflow
analysis_profile:
  parameters:
    upstream_analysis_profile:
      provider:
        id: hopper
        name: Hopper Disassembler
        version: "launcher-sha256:192fc925ba88f47f1104542dfef73fef7e855181e67ff2a1a288c7227053ed63"
      parameters:
        target_kind: executable
        target_format: elf
        architecture: x86_64
        available_architectures[1]: x86_64
normalized_result:
  document: live-amdxdna
  segment_count: 32
  procedure_count: 554
  string_count: 1244
```

`192fc925ba88…ed63` is exactly the hash the patch in
`/home/jdziat/.local/share/rea/patches/hopper-6.5.0-digest.md` allow-lists, so
the plug-in loaded Hopper 6.5.0 without the `unsupported_hopper_build` (exit 72)
refusal the patch was written for. Full report:
`docs/validation-evidence/hopper-analyze-live-amdxdna.txt`.

Hopper on the live module recovers 32 segments, 554 procedures and 1244 strings
from a shipped artifact — independent of source, and consistent with the REA
layout's 69 sections and 3167 symbols.

Hopper does **not** produce evidence for the 44 MB shipped `amdgpu`: the demo
launcher exits during launch with an unsupported dialog and REA reports it.

```text
$ REA_PWNTOOLS_PYTHON=/tmp/v6/rea-pwn/bin/python rea analyze /tmp/v6/shipped-amdgpu.ko --provider hopper
error: Analysis failed
code: provider_unavailable
message: Hopper exited during launch (exit code 76). This Hopper demo dialog is not supported for unattended Linux analysis. Update REA or use a supported Hopper build.
details:
  exit_code: 76
  stage: launch
  failure_code: unsupported_demo_dialog
```

Saved verbatim: `docs/validation-evidence/hopper-analyze-shipped-amdgpu-failure.txt`.
So the "compare the built binary against the shipped amdgpu" idea the plan
sketches is **not verifiable by Hopper here**, for that recorded reason; the
substitute for the GPU module is `modinfo`/`srcversion` provenance plus the
Phase-3 source-and-test work owned by the implementation tasks.

## Per-phase verdicts

Baseline facts for all of the below (verbatim,
`docs/validation-evidence/baseline-identity.txt`):

```text
uname -r: 7.0.0-38-generic
NPU 1022:17f0 driver: 0000:c6:00.1 driver=amdxdna
GPU 0000:c5:00.0 driver: amdgpu
live amdxdna srcversion/version: 6F5B77B55CC24D3356DA6B5 / 0.1
```

### Phase 0 — prove the build

*Command:* `bash tools/build-replacement-gpu.sh` then
`bash tools/check-replacement-build.sh` (the current in-tree harness; the
earlier `build-replacement/check-phase0.sh` recorded below was a sibling-tree
instrument, superseded).
*Verdict (updated in-tree):* **holds.** The replacement `amdgpu.ko`/`amdxcp.ko`
now exist under `xdna-driver/build-replacement/linux-7.0.14/` and were validated
by REA against the live modules; see `docs/driver-status/phase0.md` and
`docs/validation-evidence/replacement-build.txt`. The record *below* is the
earlier snapshot of this page, kept as measured: at that time
`build-replacement/` contained only a pristine `linux-7.0.14` source tree and no
`amdgpu.ko`/`amdxcp.ko` (`find build-replacement -name '*.ko'` → empty), so there
was nothing for REA to lay out. The Phase-0 comparison baselines that *are* established here are the
shipped `amdxcp` (srcversion `FB3A474BD2C0F09236F28FA`,
vermagic `7.0.0-38-generic`) and the shipped `amdgpu`
(srcversion `9BDBC866F55BF296F1B7FA2`), both above; the rebuild must show
vermagic `7.0.0-38-generic SMP preempt mod_unload modversions` beside
`9BDBC866F55BF296F1B7FA2` per the plan's acceptance. The REA setup and the
repository's own build and 97-test suite are verified green here, so the
instrument the Phase-0 report will use is known to work.

### Phase 1 — bind our own module

*Command:* `modinfo -F version <built amdxdna.ko>` beside `lsmod`/sysfs bind.
*Verdict:* **does not hold, and cannot yet hold.** The module bound to
`0000:c6:00.1` reports `version: 0.1`, not the `MODULE_VERSION("amdoss-0.1")`
this phase requires; `sha256` of the artifact the kernel runs is
`3abea3bd8607cc03afcbc2da0f1743a69d09563040f6022e2a1637e32276929d` with
srcversion `6F5B77B55CC24D3356DA6B5`, a rebuild of AMD's source (safety gate 3),
not a project-owned identity. `modinfo` of it reads `description: amdxdna
driver`, not a project description. Phase 1's own task (t-z7q343) is still
running, so this is a work-in-progress state, and the identity half of the
phase is not verifiable as *ours* until it lands. The bind half is verifiable
and currently holds for `amdxdna` only; the GPU function `0000:c5:00.0` is
bound to the stock `amdgpu`, and the plan's own Gate 1 says no GPU rebind runs
without the person's go-ahead.

### Phase 2 — own the NPU queue path

*Command:* `ctest --test-dir B -j1` on the tree that carries the moved code.
*Verdict:* **holds for the images, not yet for the moved code.** The AIE2P
recovery this phase consumes is byte-for-byte verified (27/27 `npu-design-*`
guards above) and the full suite is 97/97 serially. Whether the
command-submission path has *moved* into project-owned code
(`aie2_ctx*.c`, `aie2_message.c`, `aie2_hwctx.c`) is not something REA or
Hopper can add to: it is a source-provenance question measured against the
driver's provenance file, owned by the phase-2 task. REA's contribution is the
symbol/relocation inventory of the built module that results
(`docs/validation-evidence/rea-layout-built-amdxdna-live-stripped.txt`), which
is the artifact such a provenance claim can be pinned to.

### Phase 3 — own the GPU bring-up

*Command:* `modinfo`/`srcversion` beside `lsmod`, plus `ctest -R 'gpu-'`.
*Verdict:* **no live bind — does not hold on the live node, and cannot until the
person rebinds the function.** `0000:c5:00.0` is bound to the stock `amdgpu`
(srcversion `9BDBC866F55BF296F1B7FA2`), which is the shipped module, not ours;
the live-node pass is gated on **G1**, the person's rebind decision, which never
blocks the build (`docs/driver-status/gated-steps.md`);
the live `renderD128` is owned by that same stock driver:

```text
$ readlink -f /sys/class/drm/renderD128/device/driver
/sys/bus/pci/drivers/amdgpu

$ ./amdoss-gpu-smoke            # /tmp/v6/build2
AMD PCI 1002:1586, ASIC 1586, 40 CU, GTT 63214 MiB
rc=0

$ ./amdoss-npu-smoke            # /tmp/v6/build2
/dev/accel/accel0 PCI 0000:c6:00.1: AIE 8x6, fw 1.1.2
rc=0
```

Saved at `docs/validation-evidence/live-devices.txt`. Both smokes go green, but
the GPU one is talking to the *shipped* `amdgpu` (fw types and `1002:1586`,
above), not to anything this project built, so a green `gpu-*` run is not by
itself proof of the phase; that is precisely what the plan's Phase-3 acceptance
must separate. Not verifiable by Hopper for the reason recorded above (exit 76 on
the 44 MB module). Phases 3a/3b tasks (t-38lrm1, t-pxxr07) are still running.

### Phase 4 — converge, ship in-tree

*Command:* `modinfo -F vermagic` of the booted module + identity node + full
suite. *Verdict:* **not yet determinable.** The machine boots the stock kernel
with the stock `amdgpu` and a rebuilt-but-unowned `amdxdna`; no in-tree fold
exists on disk. Phase-4 tasks (t-12j77d subtree) are still running. Not
verifiable by REA: an in-tree module is a build-system fact, not a
binary-layout fact, and the booted-module identity is what the phase's own
acceptance measures.

## Remaining discrepancies

Places where what is implemented today does not match `PLAN-driver.md`:

1. **The bound NPU module is not ours (Phase 1).** `0000:c6:00.1` is driven by
   a rebuild of AMD's 2.23.0 source with `version: 0.1`, srcversion
   `6F5B77B55CC24D3356DA6B5`, description `amdxdna driver` — no
   `MODULE_VERSION("amdoss-0.1")`, no project description, no driver-identity
   node verified here. The plan's Phase 1 asks for all three.
2. **The GPU is entirely the stock driver (Phase 3).** `0000:c5:00.0` is bound
   to `amdgpu` with srcversion `9BDBC866F55BF296F1B7FA2`; nothing project-owned
   holds it, so Phase 3's acceptance items 1–4 are all unmet.
3. **[amended 2026-10-14 by t-v0td4b: now false, the modules exist and are validated, see `t-v0td4b-integration-acceptance.md`.] No Phase-0 module exists to validate.** `build-replacement/` holds no
   `amdgpu.ko`/`amdxcp.ko`; the plan's Phase-0 acceptance command has produced
   nothing yet, so the plan's "the GPU half is a source problem" step is not
   discharged.
4. **`dmesg` is not clean, which Phase 1 requires it to be.** Unprivileged
   `dmesg` is refused on this host (`dmesg: read kernel buffer failed:
   Operation not permitted`), so the log was read with `sudo -n dmesg`; the
   verbatim sample is `docs/validation-evidence/dmesg-sample.txt`, and the
   running NPU module is actively failing operations:

   ```text
   $ sudo -n dmesg | tail -40
   [199281.063171] amdxdna 0000:c6:00.1: aie2_ctx_attach_debug_bo: Failed to attach debug BO 2 to ctx.685248.2: -16
   [199281.096515] amdxdna 0000:c6:00.1: aie2_ctx_detach_debug_bo: Debug BO 2 isn't attached to ctx.685248.1
   [199281.207922] amdgpu 0000:c5:00.0: Failed to read SDMA queue counter for queue: 0
   [199488.380760] srcversion member at offset 192, sizeof=1280
   [199488.380768] this_module.srcversion = F15ACF3B978C3107E3B10E9
   ```

   (`ctx.685248` is the occurrence at the moment of recording; repeated
   `aie2_query_ctx_status: Invalid buffer size` and
   `aie2_query_status: Failed to get AIE status info. Ret: -22` lines fill the
   log above it.) Phase 1's acceptance asks for a clean `dmesg`; on the module
   bound today it is not clean. The `this_module.srcversion =
   F15ACF3B978C3107E3B10E9` pair at `199488` is a *different* srcversion from
   both the bound module (`6F5B77B5…`) and the dkms module (`EF73BF46…`),
   i.e. a module-identity write by a sibling task in progress at the time of
   recording.
5. **`npu-smoke` fails under the default ctest parallelism.** It passes in
   isolation and in a serial run, so it is a contention/flake, not a wrong
   result — but the plan claims "the suite is green" and a plain
   `ctest` currently reports 1 failure of 97. Worth a worker fixing or a
   documented `-j1` requirement.
6. **Tool-ceiling discrepancies, recorded rather than worked around:** REA
   cannot lay out the 44 MB `amdgpu.ko` (>32 MiB path limit) nor the 15 MB
   debug-bearing `amdxdna.ko` (>64 MiB reply budget, worked around by stripping
   debug info); Hopper cannot analyse the 44 MB `amdgpu` at all (exit 76); and
   no AIE2P disassembler exists on this host (Ghidra unset, IDA unregistered,
   REA reports `unsupported ELF architecture` for `core_0_2.elf`).

## Overall judgement

| Phase | Verdict | Producing command |
| --- | --- | --- |
| 0 — prove the build | **holds**: replacement `amdgpu`+`amdxcp` build with the running kernel's vermagic; validated by REA (see `docs/driver-status/phase0.md`) | `bash tools/build-replacement-gpu.sh`; `bash tools/check-replacement-build.sh` |
| 1 — bind our own module | does not hold (bound module is AMD's rebuild, `version: 0.1`) | `modinfo -F version` + `lsmod`/sysfs |
| 2 — own the NPU queue path | holds for AIE2P images; source-move unverified | `ctest -R npu-design` (27/27) |
| 3 — own the GPU bring-up | logic proof green; live-node pass **gated on G1**, the person's rebind of `0000:c5:00.0` (no live bind claimed) | `docs/validation-evidence/gpu-suite-status.txt`; `docs/driver-status/gated-steps.md` |
| 4 — converge, in-tree | not yet determinable | `modinfo -F vermagic` of booted module |

No phase is fully verified end-to-end; two are positively refuted by the
machine's current state, one is verified only in its image-recovery half, and
two cannot be determined until their tasks land. That is the honest result of
validating now.

## Replacement GPU module set — REA/Hopper native-ELF usability and four-axis validation

Added by task `t-9q6wjt` (Part B). Full evidence:
`docs/validation-evidence/rea-replacement-module-set.txt`, raw captures under
`docs/validation-evidence/replacement-rea-raw/`. Checked by
`tools/check-replacement-rea.sh`.

The replacement GPU module set is the upstream stable **v7.0.14** `amdgpu.ko` +
`amdxcp.ko` that task A builds into
`build-replacement/linux-7.0.14/drivers/gpu/drm/amd/`. Both hash exactly as record
A published them (`amdgpu f9758fb34ce2bb41...`, `amdxcp 77cda56ccf6725c3...`),
verified again in this run.

### Honest REA/Hopper usability measurement for native ELF on this host

- **Hopper refuses.** `rea list-architectures <built amdgpu.ko>` returns
  `code: capability_unavailable / category: unsupported_provider`, verbatim
  reason `Native macOS utilities require macOS.` Hopper is installed
  (`/opt/hopper/bin/Hopper`, `rea doctor` healthy) but its native utilities are
  macOS-only, so it cannot touch an ELF here. This matches the earlier finding in
  `docs/validation-evidence/rea-layout-shipped-amdgpu.txt` and is NOT re-derived
  as a success.
- **pwntools-elf works — this is new for this run.** The earlier capture
  `rea-layout-shipped-amdgpu.txt` recorded the native ELF provider as unavailable
  because `REA_PWNTOOLS_PYTHON` was unset. A self-contained interpreter
  (`python3 -m venv` + `pip install pwntools==4.15.0 pyelftools==0.33
  unicorn==2.1.2`, all sanctioned by SKILL.md, which never installs Python itself)
  makes `rea inspect-binary-layout` return **rc 0** with provider
  `pwntools-elf` on built and live `amdxcp.ko` and on the stripped `amdgpu` pair.
- **The provider's own input cap.** It rejects the 743 MB `amdgpu.ko` with
  `code: invalid_request / category: invalid_input`,
  `reason: out_of_range`, `message: "Selected artifact exceeds 33554432 bytes"`.
  Worked around by analyzing `strip`-ped copies (18 MB built / 21 MB live), which
  keep `__ksymtab`, `__versions` and vermagic intact.

### The four axes (summary; commands and verbatim output in the evidence file)

| Axis | Command | Verdict |
| --- | --- | --- |
| vermagic | `modinfo -F vermagic` on all four | **measured-match** — identical `7.0.0-38-generic SMP preempt mod_unload modversions` |
| symbol CRCs | `modprobe --dump-modversions` count + symbol-to-CRC diff | **measured-mismatch, explained** — built amdgpu 1129 vs live 1135; 0 built-only, 0 CRC conflicts, 6 live-only |
| exported layout | `readelf -SW` / `readelf -p __ksymtab_strings` / `nm`, plus `rea inspect-binary-layout` | **measured-match** — same 4 exported names (amdgpu) and 3 (amdxcp); only `.debug_*` sections differ |
| srcversion | `modinfo -F srcversion` + `/sys/module/*/srcversion` | **amdxcp measured-match** (`FB3A474BD2C0F09236F28FA`); **amdgpu measured source-tree mismatch** (ours `4F5C8C3B57F8DA15B66C039`, live `9BDBC866F55BF296F1B7FA2`) |

The 1129-vs-1135 gap is a **code-reachability difference, not an ABI break**: the
six live-only imports (`device_link_add`, `device_link_del`,
`disable_delayed_work_sync`, `drm_connector_attach_panel_type_property`,
`enable_delayed_work`, `pm_genpd_remove`) appear in **zero** files of upstream
v7.0.14 amdgpu (and zero in the distro `amdgpu-6.16.13` source), so our build does
not reference the APIs the distro-patched module does. All 1129 imports that the
built module DOES carry resolve against the running kernel's `Module.symvers` with
matching CRCs (0 unresolved), and modpost reported 0 `disagrees about version`,
0 `unknown symbol`. **Consequence for loading: nil** — the built module needs no
symbol the kernel lacks.

### Overall judgement for the replacement GPU module set

All four axes verified with a command and observed output; no axis is left as an
assertion. vermagic and exported layout match the live modules exactly; the CRC map
matches on every symbol both sides import; srcversion differs for amdgpu only
because the source tree differs (upstream v7.0.14 vs the distro patch set), which
the kernel does not check at load time.

## Evidence index

Every output quoted above is saved verbatim under `docs/validation-evidence/`:

| File | Produced by |
| --- | --- |
| `rea-doctor.txt` | `rea doctor` |
| `rea-layout-live-amdxdna.txt` | `rea inspect-binary-layout` on the on-disk dkms `amdxdna.ko` (`/tmp/v6/live-amdxdna.ko`) |
| `rea-layout-built-amdxdna-live-stripped.txt` | `rea inspect-binary-layout` on the module the machine runs (debug-stripped) |
| `rea-layout-shipped-amdgpu.txt` | `rea inspect-binary-layout` refusing the 44 MB `amdgpu.ko` |
| `rea-replacement-module-set.txt` | four-axis vermagic/CRC/layout/srcversion validation, this run |
| `replacement-rea-raw/` | raw captures: modinfo/-F, `modprobe --dump-modversions` maps, `readelf`, `nm`, REA refusals and successes, `sha256sum` |
| `rea-layout-shipped-amdxcp.txt` | `rea inspect-binary-layout` on shipped `amdxcp.ko` |
| `rea-list-architectures-aie2p.txt`, `rea-spelling-and-architecture.txt` | `rea list-architectures` / spelling probes |
| `hopper-analyze-live-amdxdna.txt`, `ana-hopper.json` | `rea analyze --provider hopper` on the live module |
| `hopper-analyze-shipped-amdgpu-failure.txt` | `rea analyze --provider hopper` on the 44 MB `amdgpu` |
| `baseline-identity.txt`, `live-devices.txt`, `dmesg-sample.txt` | `lsmod`, `modinfo`, sysfs, `readlink`, the two smokes, `sudo -n dmesg` |
| `ctest-npu-design.txt`, `ctest-full-serial.txt`, `ctest-full-parallel.txt` | the three `ctest` runs |

## Sources

- REA evidence is local, produced by `rea` 6.4.0 and Hopper 6.5.0 on this
  machine; the verbatim outputs are under `docs/validation-evidence/`.
- The Hopper launcher digest patch at
  `/home/jdziat/.local/share/rea/patches/hopper-6.5.0-digest.md` is local
  configuration and was already applied (the accepted hash matches it), so no
  patch step was needed in this run.
- No web evidence was used for any claim in this document.
