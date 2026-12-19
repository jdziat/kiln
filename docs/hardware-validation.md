# Hardware Validation

Live hardware validation was performed on **AMD Ryzen AI Max+ 395 (Strix Halo)**:

- **GPU:** Radeon 8060S (`1002:1586`, `gfx1151`), 40 CUs @ 2900 MHz
- **NPU:** AMD XDNA2 (`1022:17f0`, AIE2P `8×6` array), firmware `1.1.2.65` and `1.5.5.391`
- **Memory & OS:** 128 GB unified LPDDR5X-8000, Linux `6.17.0-14-generic` and `7.0.0-30-generic`

Hardware-dependent tests return CTest's skip code (`77`) when no AMD GPU or XDNA NPU is present, so the offline compiler, ABI, and driver-logic tests run cleanly in CI on any Linux host.

## 1. In-Tree NPU Design Matrix

Every NPU hardware test runs an image built from source in this repository under `tests/npu_designs/<design>` (`amdoss-aie2p-as` → `amdoss-npu-cdo` → `amdoss-npu-pdi` + `amdoss-npu-runtime` → `amdoss-npu-insts`). The `npu-design-*` CTests require all 15 PDIs and 11 instruction streams to match the reference fixtures byte for byte, and live tests run with `AMDOSS_TEST_REQUIRE_GENERATED=1` so builds never silently fall back to prebuilt fixtures.

| Design | Cores | Coverage |
| --- | ---: | --- |
| `llm_matmul_bf16` | 32 | `512×512×512` bf16 GEMM (bit-exact against tiled bf16 accumulation model) |
| `gemm_4096_i8` | 32 | `4096³` int8 GEMM (verified via Freivalds' algorithm + 4,096 exact samples) |
| `attn_qk_bf16`, `attn_pv_bf16` | 32 each | Fused single-head attention block (`QKᵀ` → softmax → `PV` in one `ERT_CMD_CHAIN`) |
| `whole_array_bf16_rect` | 32 | `512×2048×1024` rectangular bf16 GEMM on 8 columns |
| `whole_array_bf16`, `whole_array_i8` | 16 each | `256³` multi-column bf16 and int8 GEMM |
| `swiglu` | 8 | 8,192-element bf16 SwiGLU activation (+ `swiglu_hang` for optional hang recovery) |
| `rmsnorm` | 8 | `128×1024` bf16 RMSNorm (standalone and chained into softmax) |
| `softmax` | 4 | `64×1024` bf16 row-wise softmax |
| `rope_bf16` | 4 | `128×1024` bf16 RoPE (standalone and pipelined on one context) |
| `gemm` | 1 | `64×64×64` int16 single-core GEMM |
| `vector_add` | 1 | 1,024-element vector-scalar add (standalone, concurrent contexts, and GPU↔NPU pipeline) |
| `passthrough` | 0 | 16 MiB DMA passthrough (`npu-passthrough`, `npu-run-cli`) |

From-scratch AIE2P assembly kernels under `tests/aie2p/` (`vector_scalar_add3.s`, `square_plus7.s`, `pipeline_stage{1,2}.s`, `bf16_square_add.s`, `matvec_bf16.s`) are compiled end-to-end without LLVM-AIE or MLIR-AIE and verified element-by-element on hardware.

## 2. Live Hardware Test Coverage

| Area | CTest Targets | Verified Behavior |
| --- | --- | --- |
| **GPU DRM & SDMA** | `gpu-smoke`, `gpu-fill`, `gpu-dispatch` | Firmware/IP/sensor queries, batched SDMA 6.0 `CONSTANT_FILL` & linear copy with sentinel guards, PM4 compute fallback |
| **GPU KFD AQL & Graphs** | `gpu-kfd-queue`, `gpu-kfd-dispatch`, `gpu-kfd-scratch`, `gpu-kfd-sdma`, `gpu-async`, `gpu-graph` | Zero-syscall sync/async/chained AQL dispatch, 296 B/thread private scratch execution, KFD SDMA user queue, persistent-pool graph capture & replay |
| **AMDHSA Code Objects** | `gpu-kernel`, `gpu-multi-kernel`, `gpu-local-kernel`, `gpu-grid2d`, `gpu-matvec`, `gpu-code-object-v4`, `gpu-code-object-v5`, `gpu-scratch-guard` | ELF64 v4/v5 loading, MessagePack kernarg packing, LDS sizing, 2D grids, oversized-workgroup `-EINVAL`, PM4 scratch `-ENOTSUP` guard |
| **Zero-Copy DMA-BUF** | `gpu-npu-dmabuf`, `gpu-npu-pipeline`, `hetero-pipeline` | Bidirectional GPU↔NPU DMA-BUF export/import (`AMDGPU` + `AMDXDNA` PASID), zero-copy GPU→NPU→GPU compute, concurrent async overlap |
| **NPU Execution & Chaining** | `npu-smoke`, `npu-passthrough`, `npu-gemm`, `npu-rmsnorm`, `npu-softmax`, `npu-rope`, `npu-swiglu`, `npu-whole-array*`, `npu-gemm-4096`, `npu-llm-matmul-bf16` | Single- and 8-column execution, DDR patch resolution, ERT state 4 completion, host reference verification |
| **NPU Pipelining & Fusion** | `npu-pipeline`, `npu-cmd-chain`, `npu-layer-chain`, `npu-attention-chain`, `npu-attention-full`, `npu-parallel`, `npu-debug-buffer` | Multi-command queueing, multi-CU `ERT_CMD_CHAIN` fusion (RMSNorm→Softmax, QK→Softmax→PV), concurrent hardware contexts, debug BO attach/detach |
| **NPU Hang Recovery (opt-in)** | `npu-recovery` (`-DAMDOSS_ENABLE_HANG_RECOVERY_TEST=ON`) | Deliberate ERT state 8 firmware timeout followed by context teardown and clean recovery on a fresh context |
| **CLIs & Driver Logic** | `smi-cli`, `npu-run-cli`, `drv-gpu-*` | Live `amdoss-smi` / `amdoss-npu-run` execution; host-shimmed unit tests for `driver/amdoss_gpu/` |

## 3. Silicon & Kernel ABI Invariants

Findings verified directly against live Strix Halo hardware and Linux kernel sources:

- **KFD AQL control block (`amd_queue_t`):** The 256-byte control block places `write_dispatch_id` at offset `56`, `read_dispatch_id` at `128`, `compute_tmpring_size` at `140`, scratch SRD at `144`, and `queue_properties` at `180`; the CP derives the block base from `read_ptr - 128`. `amd_signal_t.value` sits at offset `8` (`kind` is at offset `0`).
- **SDMA 6.0 `CONSTANT_FILL`:** `fillsize` must be `2` (32-bit dword fill) and the count field is `byte_count - 1`, capped at 4 MiB per packet.
- **AMDXDNA SHMEM alignment & PASID addresses:** Host heap VMAs must be aligned to a 64 MiB boundary (otherwise `aie2_hwctx_start` fails with `-EINVAL`/`-EIO`). Fresh SHMEM and imported DMA-BUF BOs return `UINT64_MAX` for `xdna_addr` until `mmap()` establishes a process virtual address under PASID, so `libamdoss_npu` re-queries `AMDXDNA_GET_BO_INFO` after mapping.
- **Stock `amdxdna` 2.23.0 driver quirks:**
  - `user_start_col` is ignored on AIE2 runqueues in stock 2.23.0 (all single-column contexts share one partition); `driver/amdxdna/` fixes this in `aie2_ctx_runqueue.c`.
  - `DRM_AMDXDNA_QUERY_TELEMETRY` requires `CAP_SYS_ADMIN` in stock 2.23.0; `driver/amdxdna/` makes read-only telemetry configurable via `allow_unpriv_telemetry=1`.
  - `DRM_AMDXDNA_QUERY_AIE_STATUS` reports `cols_filled = 0xffffffff` when an idle context has `num_col = 0` due to `GENMASK` underflow in the kernel driver; callers must not interpret that sentinel as 32 active columns.
  - `DRM_IOCTL_AMDXDNA_SET_STATE` (preemption toggles and firmware log/trace enable) requires `DRM_ROOT_ONLY`.

See [Benchmarks](benchmarks.md) for measured latency, bandwidth, and end-to-end throughput numbers on this platform.
