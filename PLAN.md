# PLAN

Status snapshot, 2026-10-14. The active goal (self-contained, feature-complete,
LLM-capable GPU/NPU driver) is not finished.

## Where things stand

- The clean rebuild below was measured at `57e687e` on branch `kfd-aql`. An
  earlier draft pinned it to `2775968`; that commit sits on a separate task
  lineage (merge-base `d735a56`) and is not an ancestor of `57e687e`, so it
  never carried this working copy's test run. Every commit after the
  measurement point touches only plan documents and stray-file cleanup. Stray
  files, as `git status --porcelain` now shows them: none. `PLAN.md` and
  `PLAN-review.md` are the plan document and its review record, both tracked;
  two superseded drafts - `PLAN.md.yours` and the merge by-product
  `PLAN.md.yours.yours` - were dealt with at the person's call: `PLAN.md.yours`
  was first untracked (`git rm --cached`, no working-copy delete) and then both
  draft files were removed; and `.furrow/` is harness-generated state (`family-id`/`workspace-id`) now
  covered by `.gitignore`, so it no longer shows as dirty.
- `cmake -S . -B build && cmake --build build -j8 && ctest --test-dir build -j4`
  passed 95 of 95 tests at `57e687e` **while a GPU was bound**; the figures in
  this paragraph, and the "95 of 95 with zero skips" claims below (the
  "review round 2" bullet and the `ctest -R gpu-` paragraph), are historical. Re-measured 2026-10-14 23:47 UTC on this node: **101 tests total,
  83 passed, 18 skipped (all `gpu-*`, exit 77 because no GPU is bound — the
  stock `amdgpu` is stuck in `Unloading` after a 22:15 kernel oops), 0 failed**
  (`bash tools/verify-baseline.sh` → 101/101 "passed" counting skips). The two
  counts differ because the suite grew from 95 to 101 tests after `57e687e`: the NPU tests ran against `/dev/accel/accel0` (PCI 0000:c6:00.1,
  AIE 8x6, fw 1.1.2) and the GPU tests against the render node
  `/dev/dri/renderD128` (`amdoss_gpu_open(NULL)` resolves it through
  `/dev/dri/by-path/pci-0000:c5:00.0-render` - no test opens `card0`).
- Every NPU hardware test image is now built from in-repo sources. The last four
  embedded vendor byte arrays (GEMM, Passthrough, RMSNorm, Softmax) were
  converted; the design sources live under `tests/npu_designs/<design>/`, and
  the `npu-design-*` tests require each rebuilt PDI and instruction stream to
  match the checked-in vendor fixture byte for byte.
- `amdoss-npu-run` is a new installed CLI that loads a PDI plus instruction
  stream, binds file-backed DDR buffers, submits one command and checks outputs.
  A hardware test (`npu-run-cli`) exercises it over 16 MiB passthrough buffers.

## Completed in this stretch

- `505d86d` Build the remaining NPU test images in-tree (GEMM, Passthrough,
  RMSNorm, Softmax). Passthrough is DMA-only, so `amdoss_add_npu_kernel` now
  accepts designs with no compute cores; the 64x64x64 GEMM project was
  regenerated once to reproduce the original bytes exactly.
- `e563954` Add a command-line NPU runner and harden fixture loading. Includes
  explicit `--no-cores` CDO handling, `TILE` tied to `CORE`, a resource lock
  for the CLI hardware test, and consistent skip/cleanup when generated
  fixtures are missing or malformed.

## Clean nitpick review: DONE

The review round is closed, verdict recorded in `PLAN-review.md`. Two rounds ran
against `505d86d..HEAD`; every finding is either fixed here or refuted with a
command. The last round read 37 files and raised one warning (the `npu-run-cli`
skip, refuted below) and one info (the tightened `--elfs` contract, now
documented). Note when re-running: `claude-haiku-5-5` refuses `temperature`, so
triage must use a model that accepts it.

Earlier in the same review, against `cf06bbf..working tree`, these findings were
produced and fixed:

- fixture-load failure paths leaked buffers and one returned 1 instead of
  skipping;
- attention tests loaded fixtures after a possible `goto`;
- GEMM and Passthrough tests accepted misaligned instruction streams;
- the DMA-only change had dropped the `TILE` without `CORE` validation.

The local reviewer works now. What unblocked it: `allow_private_endpoint: true`
on each of the three model blocks plus `NITPICK_TRUST_CONFIG_ENDPOINTS=1`, with
`base_url: http://192.168.56.4:44444` and `provider: anthropic`. Two further
engine notes found while getting a clean run: drop `temperature` (the endpoint
rejects it as deprecated, which had been failing the triage stage), and keep the
review scoped to the commits (`-base <c>~1 -head <c>`) because `review.ignore`
does not cover generated `.mlir`/`.s`.

Findings fixed in this stretch:

- `tools/amdoss_npu_run.c`: a truncated `expect=` file passed because the
  comparison accepted any length `<=` the buffer. `expect=` is now exactly the
  buffer size, and the intentional prefix case (the CLI test compares a 16 MiB
  output copy against the PDI) has its own explicit `expect_prefix=`, documented
  in `docs/kernel-toolchain.md`.
- `cmake/amdossKernel.cmake`: a design with no `CORE`/`CORES` built silently.
  It now needs an explicit `DMA_ONLY`; the design loop derives that from an empty
  `AMDOSS_DESIGN_CORES`, and the module header, argument synopsis and
  `docs/kernel-toolchain.md` all document it.

## Remaining work toward the goal

The implementation plan for these items, with the files each touches and one
acceptance command per item, is `PLAN-implementation.md`.

The driver-level goal — a loadable replacement kernel driver for both the GPU
and the NPU, which is what this project is for — is planned separately in
`PLAN-driver.md`. That document sets everything below as the acceptance
harness rather than the deliverable.

- DONE: clean `nitpick review`. Verdict and disposition in `PLAN-review.md`,
  section "Review round 2". The reviewer endpoint answers; the findings it raised
  in both rounds are fixed or refuted, and `ctest` then read 95 of 95 with no
  skips (historical: measured against a bound GPU; see the 2026-10-14 re-measurement
  in the bullet above — 101 total / 83 passed / 18 skipped / 0 failed).
- RESOLVED: SwiGLU hang artifact loss. The design registry keyed both `swiglu`
  and `swiglu_hang` to the one 8192 design, so the published
  `npu_swiglu_hang.pdi`/`.insts.bin` were byte-identical to the healthy image
  (`ac951e7f…` / `59e27c65…`) and `npu_swiglu_hang.insts.bin` was missing from
  `tests/fixtures/`. Fix: `tests/npu_designs/swiglu_hang/` is now its own design
  (the 11264/1408 vendor input, the vendor core listing, and a `VENDOR` note),
  the registry keys it as `swiglu_hang=npu_swiglu_hang`, and the vendor stream
  is restored and pinned at `tests/fixtures/npu_swiglu_hang.insts.bin`
  (`eca55607…`, from `ae0aeb0`). Proof: with the vendor stream moved aside, a
  rebuild of the in-tree design regenerates `eca55607…` byte for byte, and the
  new `npu-design-npu_swiglu_hang-insts.bin` test fails if the stream drifts.
  `npu-design-npu_swiglu_hang-pdi` keeps checking the PDI against the vendor
  file. With `-DAMDOSS_ENABLE_HANG_RECOVERY_TEST=ON`, `ctest -R npu-recovery`
  passes on `/dev/accel/accel0` (6.1 s: the 30 s timeout fires, the command
  reports the hang, and recovery proceeds).
- GPU gaps, split by path. DONE: a kernel that needs a private (scratch)
  segment now runs through `amdoss_gpu_launch_kernel`. The launcher lazily
  creates one KFD AQL queue bound to the device's own render fd
  (`amdoss_gpu_fd`) and caches it on the `amdoss_gpu` object, then routes
  scratch, flat-scratch, preloaded-kernarg and wider user-SGPR kernels through
  `amdoss_kfd_dispatch`; render-node buffers are addressable there because KFD
  and the CS allocator share one process VM, so no copy is needed. `-ENOTSUP`
  now means only that KFD is unavailable (no `/dev/kfd`, open fails, or no
  queue can be created), not that a kernel has a private segment.
  `tests/gpu_scratch_guard.c` was a regression test for the old refusal (it
  asserted `-ENOTSUP`); it now dispatches `scratch.co` through
  `amdoss_gpu_launch_kernel` and checks every output against the CPU model
  `gpu_kfd_scratch.c` uses, and still exits 77 only when no accelerator or KFD
  node is usable. The CS path (`amdoss_gpu_dispatch`) still serves the kernels
  it can program; its kernarg construction covers global-buffer and by-value
  arguments. Still open: only GFX11 targets are validated, and private/persistent
  queues and any scratch use outside this launcher path are outstanding.
  `ctest -R gpu-` passed 17 of 17 on the GPU render node
  (`/dev/dri/renderD128`) **while a GPU was bound** — re-measured 2026-10-14 23:47 UTC
  with nothing bound: `gpu-` is 23 tests, 5 passed / 18 skipped / 0 failed; the full
  suite is 101 total / 83 passed / 18 skipped / 0 failed. The "zero skips" line holds
  only on a bound GPU, which this node currently is not.
- NPU: the named instruction-stream coverage gap is closed. The 11264-wide
  SwiGLU stream now has a reference - the restored vendor stream, which the
  in-tree design regenerates byte for byte, checked by
  `npu-design-npu_swiglu_hang-insts.bin`. Multi-core LLM-oriented designs are
  now CLOSED: each of the 32-core LLM-layer designs has a hardware run on
  `/dev/accel/accel0` in this tree - `npu-llm-matmul-bf16` ("512x512x512 LLM bf16
  matmul on 8 NPU columns matched the bf16 accumulation model bit for bit"),
  `npu-gemm-4096`, `npu-whole-array-bf16-rect`, `npu-attention-chain` and
  `npu-attention-full`. `ctest -R 'npu-attention|npu-llm|npu-whole-array-bf16-rect|npu-gemm-4096'`
  passes 5 of 5. Whether a further LLM-layer design is worth adding is a scope
  question, not a known gap.
- REA-driven recovery: SETTLED - the answer is the in-repo chain, not the
  toolkit. This is a decision with evidence, not an open item.
  Evidence, all from `rea` v6.4.0 as configured on this machine:
  (a) `rea capabilities` lists 18 operations whose target surface is native-app
  analysis (Mach-O, LLDB, JEB, Electron/JS bundles) and reports
  `analysis_provider_binding: null` with exactly three provider candidates -
  `ghidra` (Ghidra), `hopper` (Hopper Disassembler), `ida` (IDA Pro MCP
  adapter). None is architecture-specific and none understands AIE2P.
  (b) `rea list-architectures tests/fixtures/aie2p/swiglu_8x/core_0_2.elf`
  fails `code: target_unavailable`, `reason: unsupported ELF architecture`;
  `rea analyze` on the same ELF says the same, and on
  `tests/fixtures/aie2p/enc_corpus.tsv` says `unsupported binary format`.
  So the blocker is architecture/provider support, not installation: `rea doctor`
  is healthy, but its only native engines are Ghidra (`missing_analysis_engine`,
  `GHIDRA_INSTALL_DIR` unset) and IDA (not registered), and neither would learn
  AIE2P by being installed. No AIE2P-capable provider is available to bring in.
  What occupies the recovery role instead, and already covers the shipped
  encodings: the in-repo import chain (`tools/npu/import_design.py`) plus the
  byte-for-byte `npu-design-*` guards, which reproduce every vendor PDI, every
  core ELF listing in `tests/npu_designs/*/core_0.s` and (as of the SwiGLU hang
  repair above) the one stream that had no reference, from in-repo sources
  alone. Limits, stated plainly: this chain recovers the encodings this repo
  already ships as fixtures; it is not a general AIE2P disassembler, and an
  artifact with no in-repo reference (a new vendor blob) would still need an
  external AIE2P tool. The toolkit would be the right reach if one were ever
  available and pointed at AIE2P.

## Useful commands

```sh
cmake -S . -B build && cmake --build build -j8
ctest --test-dir build -j4
build/amdoss-npu-run --help
ctest --test-dir build -R 'npu-design-|npu-run-cli' -V
```


## Review findings from the last round, and their disposition

The local `nitpick review` of `505d86d..HEAD` reported no warning and three info
items; two were real and are recorded here as work, not dropped. Both are fixed:

Both of the fixture findings below are FIXED as of `6471441`; the rule now
holds across the whole NPU suite, not just the five files named here. Exit 77
means "no usable accelerator" and nothing else: in the twelve tests that loaded
fixtures before opening the accelerator the two checks were reordered so the
open failure is what skips, and once the accelerator is open a missing, empty or
misaligned `.pdi`/`.insts.bin` fails with exit 1 and a `FAIL:` diagnostic.
`cmake/npuFixtureFailGuard.cmake` registers `npu-fixture-missing-fails` and
`npu-fixture-missing-fails-swiglu`, which assert the direction that applies to
the machine (fail with an accelerator, skip without one).

<details><summary>original findings (closed)</summary>

- `tests/npu_gemm.c`, `npu_passthrough.c`, `npu_rmsnorm.c`,
  `npu_layer_chain.c`, `npu_softmax.c`: a generated fixture that is present but
  malformed (`insts_size % 4`) still exits 77, the same code as "no NPU", so
  end-to-end coverage can vanish silently. Only a missing file should skip; a
  malformed one should fail with 1.
- The same three tests let a missing `.pdi` skip on a machine with a working NPU.

</details>

The DMA_ONLY finding is fixed: an empty `AMDOSS_DESIGN_CORES` now needs a
`# DMA-only design` marker in the design's `cores.cmake` to configure
(`CMakeLists.txt`), so a wrong variable name in a normal design fails the
configure instead of building as a compute-less image.
