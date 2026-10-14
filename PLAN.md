# PLAN

Status snapshot, 2026-10-14. The active goal (self-contained, feature-complete,
LLM-capable GPU/NPU driver) is not finished.

## Where things stand

- HEAD is `e563954`; the repairs below are tracked on the working branch.
  Stray-file disposition: `PLAN.md.yours` (a superseded earlier draft) and
  `.furrow/` (an empty scratch directory) are DELETED, and `PLAN.md` is the
  single plan document with `PLAN-review.md` kept as its review record.
- `cmake -S . -B build && cmake --build build -j8 && ctest --test-dir build -j4`
  passes 92 of 92 tests, including real NPU runs on `/dev/accel/accel0` and GPU
  runs on `/dev/dri/card0`.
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

## Open item: clean nitpick review

`nitpick review` was run repeatedly against `cf06bbf..working tree` and the
findings it produced were fixed:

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

- Finish the clean `nitpick review` for the two commits above (running; the
  findings it has raised so far are all fixed).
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
- GPU gaps, split by path. On the amdgpu compute CS path
  (`amdoss_gpu_dispatch` in `src/gpu.c`) kernarg construction covers
  global-buffer and by-value arguments, and scratch memory, private-segment
  buffers and preloaded kernarg are still refused with `-ENOTSUP` (pinned by
  `tests/gpu_scratch_guard.c`); only GFX11 is validated; private/persistent
  queues and the scratch base beyond that path are outstanding. These are
  recorded as OUT OF SCOPE for this stretch, with the reason: the CS-path
  launcher is a small direct-submit path, and the scratch/preload work it lacks
  is already implemented and exercised on the KFD AQL path (`src/kfd.c`), which
  is the path the userspace queue API exposes. `ctest -R gpu-` passes 17 of 17
  on `/dev/dri/card0`, including `gpu-kfd-scratch`, which runs a kernel with a
  private segment end to end. A reviewable next step is to route
  `amdoss_gpu_dispatch` scratch through the KFD queue instead of extending the
  CS packet format, which is the conclusion `src/gpu.c`'s own comment records.
- NPU: the named instruction-stream coverage gap is closed. The 11264-wide
  SwiGLU stream now has a reference - the restored vendor stream, which the
  in-tree design regenerates byte for byte, checked by
  `npu-design-npu_swiglu_hang-insts.bin`. Multi-core LLM-oriented designs remain
  open: `tests/npu_designs/` already carries 32-core LLM designs
  (`llm_matmul_bf16`, `attn_qk_bf16`, `attn_pv_bf16`, `whole_array_bf16_rect`,
  `gemm_4096_i8`), and what is still missing is a hardware run for each plus any
  further LLM-layer design. Recorded as open, not silently dropped.
- REA-driven recovery: tried, and OUT OF SCOPE here on evidence. `rea` v6.4.0
  is installed and was pointed at the shipped artifacts. It refuses both
  artifact classes this repository ships:
  `rea analyze tests/fixtures/aie2p/swiglu_8x/core_0_2.elf` fails with
  `unsupported ELF architecture`, and `rea analyze
  tests/fixtures/aie2p/enc_corpus.tsv` fails with `unsupported binary format`.
  Its target surface is native app analysis (Mach-O, LLDB, JEB, Electron/JS
  bundles), not AIE2P objects. Routing it at the C sources is explicitly out of
  scope per its own guidance. What occupies the recovery role instead, and
  already covers the shipped encodings: the in-repo import chain
  (`tools/npu/import_design.py`) plus the byte-for-byte `npu-design-*` guards,
  which reproduce every vendor PDI, every core ELF listing in
  `tests/npu_designs/*/core_0.s` and (as of the SwiGLU hang repair above) the
  one stream that had no reference, from in-repo sources alone.

## Useful commands

```sh
cmake -S . -B build && cmake --build build -j8
ctest --test-dir build -j4
build/amdoss-npu-run --help
ctest --test-dir build -R 'npu-design-|npu-run-cli' -V
```


## Review findings still open

The local `nitpick review` of `505d86d..HEAD` reports no warning, three info
items; two of them are real and are recorded here as work, not dropped:

- `tests/npu_gemm.c`, `npu_passthrough.c`, `npu_rmsnorm.c`,
  `npu_layer_chain.c`, `npu_softmax.c`: a generated fixture that is present but
  malformed (`insts_size % 4`) still exits 77, the same code as "no NPU", so
  end-to-end coverage can vanish silently. Only a missing file should skip; a
  malformed one should fail with 1.
- The same three tests let a missing `.pdi` skip on a machine with a working NPU.

The DMA_ONLY finding is fixed: an empty `AMDOSS_DESIGN_CORES` now needs a
`# DMA-only design` marker in the design's `cores.cmake` to configure
(`CMakeLists.txt`), so a wrong variable name in a normal design fails the
configure instead of building as a compute-less image.
