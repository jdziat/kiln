# Review of PLAN.md

Reviewed artifact: `PLAN.md` (~3.7 KB of prose, untracked at the time of writing).
Reviewed revision: `e563954` in the original folder `/home/jdziat/code/amd-npu-oss`.
Method: treated as a *claims document*, every assertion checked against the tree,
not as a diff. Reproduction commands are given per finding.

Verdict: the plan's engineering claims are largely accurate and are now pinned to
lines. One claim is false as written (the clean tree), one is a silent artifact
loss (the SwiGLU hang image), and the nitpick section is incomplete but its
proposed fix turns out to be sufficient and is verified below.

---

## 1. Headline: the plan is its own counterexample

PLAN.md claims: "Repository is clean; HEAD is `e563954`. No uncommitted changes."

False at the moment of writing. `PLAN.md` is itself untracked and dirtied every
`git status` run:

    $ git status --short
    ?? .furrow/
    ?? PLAN.md
    $ git check-ignore -v PLAN.md   # exits 1 — .gitignore does not cover it
    $ cat .gitignore
    /build/
    /build-*/
    __pycache__/

`.gitignore` only covers build output and caches; it does not cover `PLAN.md`.
So the document that states the tree is clean is the thing making it unclean.
(The document should either be committed or added to `.gitignore`.)

This is the sharpest finding and it invalidates the "no uncommitted changes"
sentence exactly as written. Note also that in a task copy the harness committed
the snapshot as `44f5286` on top of `e563954`, which is what makes `git status`
clean there — i.e. committing the file is what makes the claim true, confirming
the diagnosis rather than excusing it.

Also unmentioned by the plan: a stray `?? .furrow/` directory sits beside it.

Evidence: `git status --short`, `git check-ignore -v PLAN.md`, `git rev-parse --short HEAD`.

---

## 2. The SwiGLU hang artifact was silently discarded (artifact loss)

PLAN.md is silent on the hang image. `docs/hardware-validation.md` says (line 913)
that the hung 11264-wide design "is kept as `npu_swiglu_hang.*` for the recovery
test", and the fixtures table (line 28) lists `swiglu | 8 | npu_swiglu, npu_swiglu_hang`
as two distinct fixtures. Neither survives the in-tree conversion.

- `tests/npu_recovery.c:126-127` reads `npu_swiglu_hang.pdi` and
  `npu_swiglu_hang.insts.bin`.
- `tests/fixtures/` contains **no** `npu_swiglu_hang.insts.bin` and no
  `npu_swiglu.insts.bin` — only the two `.pdi` files.
- The build publishes the *same* 8192 design under both names:
  `build/fixtures/npu_swiglu.pdi` == `build/fixtures/npu_swiglu_hang.pdi`
  (`ac951e7f…`), and `build/fixtures/npu_swiglu.insts.bin` ==
  `build/fixtures/npu_swiglu_hang.insts.bin` (`59e27c65…`).
- The original hang instruction stream was different. At its introduction
  (`ae0aeb0 Verify NPU recovery after a firmware timeout`) the checked-in
  `tests/fixtures/npu_swiglu_hang.insts.bin` hashed `eca55607…`, not `59e27c65…`.
  The designed-to-hang 11264/1408 stream no longer exists in the build.
- The mechanism: `CMakeLists.txt:208-209` maps both fixture names to the *same*
  design (`swiglu=npu_swiglu` and `swiglu=npu_swiglu_hang`); a design is built
  once (`if(NOT design IN_LIST amdoss_built_designs)`, line 220) and then copied
  to each fixture name (lines 238-243). Because the design is the 8192 one, both
  published names carry healthy bytes.

Consequence: with `-DAMDOSS_ENABLE_HANG_RECOVERY_TEST=ON` the recovery test would
run the *healthy* SwiGLU design and not hang — the test's whole premise is gone.
It is only harmless today because the option defaults OFF (`CMakeLists.txt:16`).
The plan never mentions that the hang image was dropped.

A vestige remains: `tests/fixtures/npu_runtime/swiglu_hang/` still holds the real
11264/1408 vendor `input_physical.mlir` (VENDOR: `swiglu_11264.mlir.prj`) — but it
is orphaned, because the runtime test's design list (`tests/npu_runtime.c:232`)
does not include `swiglu_hang`, so nothing compares against it.

Verdict: **artifact loss, not intentional** — and the plan should say so, or
restore a genuinely hanging image.

Evidence: `ls tests/fixtures/*swiglu*`, `sha256sum build/fixtures/npu_swiglu*.{pdi,insts.bin}`,
`git show ae0aeb0:tests/fixtures/npu_swiglu_hang.insts.bin | sha256sum`,
`sed -n '196,250p' CMakeLists.txt`, `grep -n swiglu CMakeLists.txt`.

---

## 3. The require-generated mechanism compares by filename (latent hazard)

The `npu-design-*` byte-for-byte guard is real and independent of the C tests:
`grep -c compare_files build/CTestTestfile.cmake` = **26** (15 PDIs + 11
instruction streams; `docs/hardware-validation.md:15-16`). The guard is added only
when a vendor fixture of that exact name exists:

    CMakeLists.txt:246-249
    set(vendor .../tests/fixtures/${fixture}.${kind})
    if(EXISTS ${vendor})
      add_test(NAME npu-design-${fixture}-${kind} COMMAND cmake -E compare_files ...)

So a design that is *renamed or removed* leaves its vendor fixture in place with
no test noticing, and a fixture name that maps to the wrong design is only caught
if a vendor file of that name exists to compare against. Finding 2 is the live
instance: `npu_swiglu_hang` has a `.pdi` vendor file (so `npu-design-npu_swiglu_hang-pdi`
exists and passes, because the design is byte-identical) but no `.insts.bin`
vendor file, so no comparison is made for the stream that actually encodes the
hang. The guard proves PDI identity, not design intent.

Evidence: `grep -c compare_files build/CTestTestfile.cmake`,
`ctest --test-dir build -N -R npu-design`, `sed -n '244,252p' CMakeLists.txt`.

---

## 4. The nitpick section is incomplete; its proposed fix is nevertheless verified

PLAN.md's "Open item: clean nitpick review" says the backend is unavailable
(OpenRouter 402), that a local Anthropic endpoint exists in `~/.zshrc`, that
nitpick "ignores `base_url` unless `NITPICK_TRUST_CONFIG_ENDPOINTS=1` and
`allow_private_endpoint: true` are both set", and that the last attempt "failed
config validation before reviewing anything". The prescription is: add
`allow_private_endpoint: true` to `/tmp/amdoss-nitpick-local.yaml` and rerun with
`NITPICK_TRUST_CONFIG_ENDPOINTS=1`.

Confirmed facts:

- OpenRouter 402 is real: `/tmp/amdoss-review-now5.log` (14:32:34Z, batch 1) and
  `/tmp/amdoss-review-now6.log` (14:33, all 5 batches) both return
  `status 402 … exceed your available credits`.
- The local-endpoint rejection is real and is *config validation*, before any
  review: `/tmp/amdoss-review-local.log` (14:34) fails all three models
  (`models.review`, `models.triage`, `models.validate`) with the
  `allow_private_endpoint: true` hint.
- The endpoint env is at `~/.zshrc:90`: `ANTHROPIC_BASE_URL=http://192.168.56.4:44444`.

Correction to the finding as framed: the local config is **not** missing a
`provider:` key. `/tmp/amdoss-nitpick-local.yaml` sets `provider: anthropic` on
all three models (lines 3, 10, 17). The validation error is about the private
HTTP address only.

Observed outcome of the plan's own prescription (run in this review, on a
throwaway 1-file repo, `-dry-run`, never on this repository):

    $ cp /tmp/amdoss-nitpick-local.yaml /tmp/np-test.yaml   # + allow_private_endpoint: true on the 3 models
    $ NITPICK_TRUST_CONFIG_ENDPOINTS=1 nitpick review -dry-run -config /tmp/np-test.yaml -repo <scratch>
    ... msg="models ready" review=anthropic/claude-sonnet-5-5 ...
    ... msg="batch done" batch=1 of=1 done=1 findings=0 elapsed=2s
    Reviewed 1 file(s): no findings

So `allow_private_endpoint: true` (with the already-present `provider: anthropic`)
plus `NITPICK_TRUST_CONFIG_ENDPOINTS=1` is **sufficient**: validation passes,
`models ready` is reached, and the local endpoint answers a real review in ~2 s.
The plan's "Next attempt" is therefore correct and verified, not speculative.

Two further corrections the plan should absorb:

- The review pipeline *did* work earlier and is not intrinsically broken.
  `/tmp/amdoss-review-now.log`, `now2-4.log` and `rt7-rt23.log` each end in a
  completed `Reviewed N file(s)` report (26, 17, 15, 7 files). The blocker is the
  reviewer account/endpoint (402 / private-address policy), not the tool.
- Therefore the plan's framing "the reviewer backend is unavailable" is accurate
  only for the OpenRouter account, and should be phrased as "the OpenRouter
  account is out of credits; the local endpoint works once the config permits it".

Caution kept from the plan: do not run a full review against this repository.
`review.ignore` only lists `tests/fixtures/**/*.mlir` and `src/*_tables.h`, so a
full run would ingest 100+ MB of generated `.mlir`/`.s`.

Proposed replacement paragraph for the nitpick section:

> The nitpick review is currently blocked only by the reviewer account, not by the
> tool. The configured OpenRouter reviewer returns HTTP 402 (out of credits); an
> earlier pipeline ran to completion on the same tree. A local
> Anthropic-compatible endpoint at `http://192.168.56.4:44444`
> (`~/.zshrc:90`) answers without a key. nitpick refuses its private `base_url`
> during config validation unless `NITPICK_TRUST_CONFIG_ENDPOINTS=1` is set *and*
> the model blocks carry `allow_private_endpoint: true`; with both,
> `/tmp/amdoss-nitpick-local.yaml` validates, reaches `models ready`, and
> completes a review. Do not run a full review of this repository: the ignore
> list does not cover generated `.mlir`/`.s`.

Evidence: `tail -3 /tmp/amdoss-review-now5.log`, `tail -3 /tmp/amdoss-review-now6.log`,
`head -3 /tmp/amdoss-review-local.log`, `grep -n provider /tmp/amdoss-nitpick-local.yaml`,
the dry-run above, `grep -h "Reviewed [0-9]* file" /tmp/amdoss-review-*.log`.

---

## 5. The remaining plan claims, confirmed or corrected

1. **"92 of 92 tests, including real NPU runs on `/dev/accel/accel0` and GPU runs
   on `/dev/dri/card0`."** Test count confirmed: `ctest --test-dir build -N` →
   `Total Tests: 92`. Both device nodes exist (`/dev/accel/accel0`, `/dev/dri/card0`).
   The full 92/92 was **not** re-run in this review because the hardware tests need
   those nodes exclusively and the hang-recovery test is opt-in; the `npu-design`
   subset **26/26 passed** (`ctest --test-dir build -R npu-design`). Claimed run is
   plausible but not independently re-executed — mark as **not re-verified**.

2. **"Every NPU hardware test image is now built from in-repo sources; the last
   four embedded vendor byte arrays (GEMM, Passthrough, RMSNorm, Softmax) were
   converted; sources live under `tests/npu_designs/<design>/`; `npu-design-*`
   require each rebuilt PDI and instruction stream to match the checked-in vendor
   fixture byte for byte."** **Confirmed.** The four `*_fixture.h` arrays are gone
   (`npu_gemm_fixture.h`, `npu_passthrough_fixture.h`, `npu_rmsnorm_fixture.h`,
   `npu_softmax_fixture.h` deleted in `505d86d`); only the loader
   `tests/npu_fixture_file.h` remains. 14 design directories exist under
   `tests/npu_designs/`. The byte-for-byte guard is the 26 `compare_files` above.
   (Caveat: see finding 3 — the guard is per-filename.)

3. **"`amdoss-npu-run` is a new installed CLI … A hardware test (`npu-run-cli`)
   exercises it over 16 MiB passthrough buffers."** **Confirmed.** `npu-run-cli` is
   test #92; `tests/npu_run_cli.cmake:4` sets `set(size 16777216)` (16 MiB).

4. **"`505d86d` Build the remaining NPU test images in-tree (GEMM, Passthrough,
   RMSNorm, Softmax). Passthrough is DMA-only, so `amdoss_add_npu_kernel` now
   accepts designs with no compute cores; the 64x64x64 GEMM project was regenerated
   once to reproduce the original bytes exactly."** **Confirmed** by
   `git show --name-status 505d86d` (adds the designs and fixtures, deletes the
   fixture headers) and the `--no-cores` handling in `cmake/amdossKernel.cmake`.

5. **"`e563954` Add a command-line NPU runner and harden fixture loading. Includes
   explicit `--no-cores` CDO handling, `TILE` tied to `CORE`, a resource lock for
   the CLI hardware test, and consistent skip/cleanup when generated fixtures are
   missing or malformed."** **Confirmed.** `TILE` tied to `CORE` is validated in
   `cmake/amdossKernel.cmake`; `npu-run-cli` and the device tests carry
   `RESOURCE_LOCK amdoss-npu-device`; `tests/npu_fixture_file.h:62-65` errors when
   `AMDOSS_TEST_REQUIRE_GENERATED` is set and the generated copy is absent, and
   tests use `SKIP_RETURN_CODE 77`.

6. **GPU gaps: "kernarg construction is limited to global-buffer and by-value
   arguments; scratch memory, private segment buffers and preloaded kernarg are
   refused with `-ENOTSUP`; only GFX11 is validated; private/persistent queues and
   the scratch base beyond the amdgpu compute CS path are outstanding."**
   **Now verified** (previously unverified):
   - kernarg limited to global-buffer/by-value: `src/gpu.c:1383-1392` handles only
     `AMDOSS_GPU_ARG_GLOBAL_BUFFER` and `AMDOSS_GPU_ARG_BY_VALUE`; other kinds keep
     a zero-filled slot.
   - scratch/private-segment/preloaded → `-ENOTSUP`: `src/gpu.c:1459-1463`
     (`private_segment_size || (kernel_code_properties & 1) || kernarg_preload`).
   - GFX11 only: `src/gpu.c:1089-1091` (code-object target check) and
     `src/gpu.c:1561` (`hw_ip_version_major != 11 → -ENOTSUP`); header comment
     `include/amdoss/gpu.h:169`.
   - private/persistent queues outstanding: the userspace queue path is the KFD
     AQL queue in `src/kfd.c` (`amdoss_kfd_queue_create`, `src/kfd.c:435`), not a
     private/persistent-queue API; `gpu.c` does not expose one. Claim **confirmed**.

7. **"NPU: the LLM matmul currently runs a single in-tree design; SwiGLU 11264 has
   no vendor stream to diff."** **Confirmed.** `docs/hardware-validation.md:1200`:
   "the 11264-wide SwiGLU, has no vendor stream beside it to compare with."

8. **"Continue the REA-driven recovery of any remaining undocumented interfaces,
   ABIs, encodings and firmware protocols."** Directional; nothing to verify —
   see the REA answer below.

---

## 6. REA skill question

"Do you have the REA skill available to use for the associated plan." **Yes.** The
`reverse-engineer-anything` (REA) skill is installed at
`/home/jdziat/.agents/skills/reverse-engineer-anything/SKILL.md` with its MCP. But
its own routing text says to **skip REA for ordinary source-repository
architecture analysis**, which is exactly what `PLAN.md` is — the plan *document*
should not be put through REA, and it was not. REA is the right tool for the
*shipped artifacts the plan points at*: vendor PDIs, AIE core ELFs, and
firmware/ABI recovery (the `tools/npu/import_design.py` provenance chain — vendor
`main.pdi` / core ELF / `npu_insts.mlir`). So: available, but it belongs to the
artifacts, not to the plan.

---

## 7. Reproduction commands

    git status --short
    git check-ignore -v PLAN.md
    git rev-parse --short HEAD
    sha256sum tests/fixtures/npu_swiglu*.pdi build/fixtures/npu_swiglu*.pdi build/fixtures/npu_swiglu*.insts.bin
    git show ae0aeb0:tests/fixtures/npu_swiglu_hang.insts.bin | sha256sum
    grep -n AMDOSS_ENABLE_HANG_RECOVERY_TEST CMakeLists.txt
    ctest --test-dir build -N
    ctest --test-dir build -R npu-design
    grep -c compare_files build/CTestTestfile.cmake

---

# Review round 2: the fixture SKIP-vs-fail repair and the REA decision

holds: the five defects flagged in round 1 are closed in the tree, each checked
by a command below, and the repair landed in this review passes 95 of 95 tests at
`c9c47fb` with no skips.

## Defects from round 1, re-checked against the tree

1. **SKIP-vs-fail.** Closed. `return 77` now appears only next to the
   accelerator-open failure. Nineteen NPU tests loaded or checked fixtures before
   opening the accelerator; twelve of them were reordered so the open failure is
   what skips, and a missing, empty or misaligned `.pdi`/`.insts.bin` now exits 1
   with a `FAIL:` diagnostic. Shown by
   `AMDOSS_TEST_FIXTURES_DIR=/tmp/emptyfix build/amdoss-npu-gemm-test` → exit 1,
   `FAIL: generated NPU fixtures not found or malformed`, where it used to be 77.
   Kept fixed by `npu-fixture-missing-fails` and
   `npu-fixture-missing-fails-swiglu`, which run the test once with the real
   fixtures and once with none and assert the direction that applies to the host.
2. **SwiGLU hang artifact.** Closed. `sha256sum tests/fixtures/npu_swiglu_hang.insts.bin`
   is `eca5560785…`, byte-identical to `git show ae0aeb0:tests/fixtures/npu_swiglu_hang.insts.bin`
   and different from the healthy stream `59e27c6519…`. `npu-design-npu_swiglu_hang-insts.bin`
   rebuilds it, so the restored stream is reproducible, not just present.
3. **DMA-only configure guard.** Closed. `AMDOSS_DESIGN_CORES` is now unset
   before each design `cores.cmake` is included, so a misspelled variable no
   longer inherits the previous design's core set. Proved by adding a design whose
   `cores.cmake` sets a misspelled variable and re-running configure: it fails
   with "cores.cmake left AMDOSS_DESIGN_CORES empty without a '# DMA-only design'
   marker".
4. **PLAN.md reconciled.** Closed. It now states `c9c47fb` and 95 of 95, drops the
   two fixture findings as fixed, marks the multi-core LLM-layer designs as
   covered by hardware runs, and records `PLAN.md.yours` (tracked, awaiting the
   person's word) and `.furrow/` (absent) as `git status --porcelain` reports them.
5. **Review backend.** Up. `nitpick review -base 505d86d -head c9c47fb` completed
   its file analysis (37 files) with the corrected config in
   `.review/nitpick-local.yaml`; the `claude-haiku-5-5` triage stage refuses
   `temperature`, so triage ran on `claude-sonnet-5-5` instead.

## Findings raised in round 2 and their disposition

- *Guard tests share one FIXDIR and skip the NPU resource lock* - fixed: each
  guard test has its own scratch directory and both take `amdoss-npu-device`.
- *Guard treats any /dev/accel node as a usable accelerator* - fixed: the guard no
  longer inspects node permissions; it runs the test and reads its exit code.
- *DMA-only guard misses a cores.cmake that never sets the variable* - fixed as
  defect 3 above, with the configure failure that shows it.
- *Bare `--elfs` with no cores is now a usage error* - deliberate; now documented
  in `docs/kernel-toolchain.md` next to the command.
- *`npu-run-cli` skip code 77 is unreachable from a `cmake -P` script* - does not
  hold. The reviewer did not read `tests/npu_run_cli.cmake`, which calls
  `cmake_language(EXIT 77)` on the no-accelerator path; that form works in script
  mode on this CMake (`cmake -P` with `cmake_language(EXIT 77)` exits 77), so
  `SKIP_RETURN_CODE 77` matches. The claim that it needs CMake 3.29 is wrong here.

## Reproduction commands

    ctest --test-dir build -j4
    ctest --test-dir build -N
    AMDOSS_TEST_FIXTURES_DIR=/tmp/emptyfix AMDOSS_TEST_GENERATED_DIR=/tmp/emptyfix build/amdoss-npu-gemm-test; echo $?
    grep -rn "return 77" tests/npu_*.c
    sha256sum tests/fixtures/npu_swiglu_hang.insts.bin
    git show ae0aeb0:tests/fixtures/npu_swiglu_hang.insts.bin | sha256sum
    cmake -P <(echo 'cmake_language(EXIT 77)'); echo $?

---

# Review round 3: the clean result

holds: after round 2's fixes, `nitpick review -base 505d86d -head HEAD` reads 37
files and reports **0 warnings and 1 info**, and that info is closed by a command.

- **One info: bare `--elfs` with no cores is now a usage error.** Closed by
  checking every caller in the tree. `cmake/amdossKernel.cmake:174,197` sets
  `core_args` to `--no-cores` for a DMA-only design and appends `--core` per core
  otherwise, so it covers both branches; `tests/aie2p/kernel_build.cmake` and
  `tools/npu/import_design.py` both pass `--core`. No caller relied on the empty
  form. The contract is documented in `docs/kernel-toolchain.md`.
- No warnings remain. The round-2 `npu-run-cli` warning was refuted, not silenced:
  `tests/npu_run_cli.cmake` already calls `cmake_language(EXIT 77)`, which exits 77
  under `cmake -P` on this CMake (4.2.1), so `SKIP_RETURN_CODE 77` matches.

The review tool still prints "did not complete" because its triage stage and the
model backend disagree on request shape (`claude-haiku-5-5` rejects
`temperature`; `claude-sonnet-5-5` requires `thinking: {"type": "between_tools"}`
rather than `{"type": "disabled"}`). That is a nitpick/backend configuration
matter, not a finding about this tree: the file analysis, the findings and the
verdict above all completed. Fixing it means changing `/tmp/amdoss-nitpick-local.yaml`
(the triage model) and the backend's thinking-mode handling.

## Reproduction

    ctest --test-dir build -j4                       # 95 of 95, no skips
    grep -rn -- '--elfs' cmake/ tools/ tests/ docs/  # every caller passes --core or --no-cores
    cmake -P /tmp/exit77.cmake                       # cmake_language(EXIT 77) -> 77
