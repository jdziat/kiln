# PLAN

Status snapshot, 2026-10-14. Work is paused here on request. The active goal
(self-contained, feature-complete, LLM-capable GPU/NPU driver) is not finished.

## Where things stand

- Repository is clean; HEAD is `e563954`. No uncommitted changes.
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

The review is not yet clean because the reviewer backend is unavailable:

- The configured OpenRouter reviewer returns HTTP 402 (out of credits).
- A local Anthropic-compatible endpoint exists in `~/.zshrc`
  (`ANTHROPIC_BASE_URL=http://192.168.56.4:44444`) and answers without a key,
  but nitpick ignores `base_url` unless `NITPICK_TRUST_CONFIG_ENDPOINTS=1`
  and `allow_private_endpoint: true` are both set; the last attempt failed
  config validation before reviewing anything.

Next attempt should add `allow_private_endpoint: true` to
`/tmp/amdoss-nitpick-local.yaml` and rerun with
`NITPICK_TRUST_CONFIG_ENDPOINTS=1`. If that still fails, the blocker is
external and only the reviewer account/endpoint can clear it.

## Remaining work toward the goal

- Finish the clean `nitpick review` for the two commits above.
- GPU gaps: kernarg construction is limited to global-buffer and by-value
  arguments; scratch memory, private segment buffers and preloaded kernarg are
  refused with `-ENOTSUP`; only GFX11 is validated; private/persistent queues
  and the scratch base beyond the amdgpu compute CS path are outstanding.
- NPU: finish multi-core LLM-oriented designs (the LLM matmul currently runs a
  single in-tree design); extend coverage beyond the one unverified
  instruction-stream case (SwiGLU 11264 has no vendor stream to diff).
- Continue the REA-driven recovery of any remaining undocumented interfaces,
  ABIs, encodings and firmware protocols, validating each with a clean review.

## Useful commands

```sh
cmake -S . -B build && cmake --build build -j8
ctest --test-dir build -j4
build/amdoss-npu-run --help
ctest --test-dir build -R 'npu-design-|npu-run-cli' -V
```

