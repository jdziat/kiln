# Hardware Validation

Live hardware validation was performed across five silicon platforms spanning AMD and NVIDIA:

1. **AMD Ryzen AI Max+ 395 (Strix Halo):**
   - **GPU:** Radeon 8060S (`1002:1586`, `gfx1151`), 40 CUs @ 2900 MHz
   - **NPU:** AMD XDNA2 (`1022:17f0`, AIE2P `8×6` array), firmware `1.1.2.65` and `1.5.5.391`
   - **Memory & OS:** 128 GB unified LPDDR5X-8000, Linux `6.17.0-14-generic` and `7.0.0-30-generic`
2. **AMD Radeon AI PRO R9700 (RDNA4):**
   - **GPU:** `1002:7551` (`gfx1201`), 64 CUs @ 2350 MHz, 32 GiB VRAM, SDMA 7.0, Linux DRM `3.64`
3. **2× AMD Instinct MI325X (CDNA3):**
   - **GPUs:** `2×` AMD Instinct MI325X (`1002:74a5`, `gfx942`), 304 CUs / 8 XCCs @ 2100 MHz each, SDMA 4.4.2, 14 XGMI SDMA engines
   - **Memory & Interconnect:** `256 GiB` CPU-visible large-BAR HBM3E per GPU (`512 GiB` total), direct XGMI P2P hive (`64,000 MB/s` topology link)
   - **OS:** Ubuntu 24.04 / Linux DRM `3.64` (zero ROCm/LLVM runtime dependencies)
4. **NVIDIA DGX Spark (GB10 Grace Blackwell Superchip):**
   - **GPU:** NVIDIA GB10 (`10de:2e12`, `sm_121` / `sm_121a`), 48 SMs / 4 GPCs, Zero-FB unified memory
   - **CPU, Memory & OS:** 20-core `aarch64` Grace CPU, 128 GB unified LPDDR5X (`124,608 MiB` usable), Ubuntu 24.04 ARM64 (`7.0.0-1025-nvidia`), Driver `595.99.02` (zero `libcuda.so`, zero CUDA Toolkit)
5. **1× & 2× NVIDIA RTX PRO 6000 Blackwell (Workstation & Server Edition):**
   - **GPUs:** Workstation (`10de:2bb1`, Driver `610.43.02`) and 2× Server (`10de:2bb5`, Driver `610.57.04`), `sm_120`, 188 SMs / 12 GPCs, `97,887 MiB` GDDR7 VRAM each, UVM PCIe P2P enabled (zero `libcuda.so`, zero NCCL)

Hardware-dependent tests return CTest's skip code (`77`) when no matching GPU, multi-GPU pair, or XDNA NPU is present, so the offline compiler, ABI, and driver-logic tests run cleanly in CI on any Linux host.

## 1. In-Tree NPU Design Matrix

Every NPU hardware test runs an image built from source in this repository under `tests/npu_designs/<design>` (`kiln-aie2p-as` → `kiln-npu-cdo` → `kiln-npu-pdi` + `kiln-npu-runtime` → `kiln-npu-insts`). The `npu-design-*` CTests require all 15 PDIs and 11 instruction streams to match the reference fixtures byte for byte, and live tests run with `KILN_TEST_REQUIRE_GENERATED=1` so builds never silently fall back to prebuilt fixtures.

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
| **GPU DRM & SDMA** | `gpu-smoke`, `gpu-fill`, `gpu-dispatch` | Firmware/IP/sensor queries (including headless compute-only Instinct GPUs), batched SDMA 4.x & 6.0 `CONSTANT_FILL` & linear copy with sentinel guards, GFX11 PM4 compute fallback |
| **Instinct CDNA3 & XGMI** | `asm-gfx9-encode`, `ir-gfx9-hazard`, `ir-gfx9-live`, `gpu-xgmi-p2p` | 232/232 byte-exact `gfx942` encodings vs `llvm-mc`, wave64 `vadd`, `q8_matvec` (`load4`+`v_dot4_i32_i8`), 2D 8×8 `softmax64` (`u64` VADDR), asymmetric Matrix Core `MFMA 16×16×16 f16`/`bf16` (AccVGPRs + LDS), `49.03 GB/s` XGMI HBM3E→HBM3E P2P, and live 2× GPU cross-GPU compute kernel (GPU0 wave64 reading GPU1 HBM3E) |
| **GPU KFD AQL & Graphs** | `gpu-kfd-queue`, `gpu-kfd-dispatch`, `gpu-kfd-scratch`, `gpu-kfd-sdma`, `gpu-async`, `gpu-graph` | Zero-syscall sync/async/chained AQL dispatch, 296 B/thread private scratch execution, KFD SDMA user queue, persistent-pool graph capture & replay |
| **AMDHSA Code Objects** | `gpu-kernel`, `gpu-multi-kernel`, `gpu-local-kernel`, `gpu-grid2d`, `gpu-matvec`, `gpu-code-object-v4`, `gpu-code-object-v5`, `gpu-scratch-guard` | ELF64 v4/v5 loading, MessagePack kernarg packing, LDS sizing, 2D grids, oversized-workgroup `-EINVAL`, PM4 scratch `-ENOTSUP` guard |
| **Zero-Copy DMA-BUF** | `gpu-npu-dmabuf`, `gpu-npu-pipeline`, `hetero-pipeline` | Bidirectional GPU↔NPU DMA-BUF export/import (`AMDGPU` + `AMDXDNA` PASID), zero-copy GPU→NPU→GPU compute, concurrent async overlap |
| **NPU Execution & Chaining** | `npu-smoke`, `npu-passthrough`, `npu-gemm`, `npu-rmsnorm`, `npu-softmax`, `npu-rope`, `npu-swiglu`, `npu-whole-array*`, `npu-gemm-4096`, `npu-llm-matmul-bf16` | Single- and 8-column execution, DDR patch resolution, ERT state 4 completion, host reference verification |
| **NPU Pipelining & Fusion** | `npu-pipeline`, `npu-cmd-chain`, `npu-layer-chain`, `npu-attention-chain`, `npu-attention-full`, `npu-parallel`, `npu-debug-buffer` | Multi-command queueing, multi-CU `ERT_CMD_CHAIN` fusion (RMSNorm→Softmax, QK→Softmax→PV), concurrent hardware contexts, debug BO attach/detach |
| **NPU Hang Recovery (opt-in)** | `npu-recovery` (`-DKILN_ENABLE_HANG_RECOVERY_TEST=ON`) | Deliberate ERT state 8 firmware timeout followed by context teardown and clean recovery on a fresh context |
| **NVIDIA Blackwell & DGX Spark** | `nv-qmd-abi`, `nv-cubin-parse`, `ir-ptx-validate`, `nv-spark-live`, `ops-compile`, `ops-live`, `ops-v3-live`, `ops-train-e2e`, `coll-live`, `coll-ipc`, `coll-rdma`, `gpu-fill`, `smi-cli` | Direct NVRM/UVM/QMDv5 runtime (R580/R595/R610+, fork-safe, tracked 4×1 MiB scratch ring, persistent SHA-256 CUBIN disk cache `64.1×` warm startup), `80/80` `libkiln_ops` Blackwell PTX 8.8 kernels verified live (`ops-live` 29/29, `ops-v3-live` 9/9, `ops-train-e2e` 3/3 bit-identical Phase 1/2/3 training+QAT+RLVR, `kiln-nv-shootout verify` 19/19), Copy Engine DMA copy/fill, `libkiln_ir`→PTX→CUBIN→QMDv5 dispatch, hardware-chained `dependent_qmd0` graph replay, Python `@kiln.kernel` live execution, forked multi-process `coll-ipc`, and 2× RTX PRO 6000 UVM PCIe P2P collectives (`AllReduce` F32/BF16, `ReduceScatter`, `AllGather`, `EP AllToAll-v`) |
| **CLIs & Driver Logic** | `smi-cli`, `npu-run-cli`, `drv-gpu-*` | Live `kiln-smi` / `kiln-npu-run` execution; host-shimmed unit tests for `driver/kiln_gpu/` |

## 3. Silicon & Kernel ABI Invariants

Findings verified directly against live Strix Halo hardware and Linux kernel sources:

- **KFD AQL control block (`amd_queue_t`):** The 256-byte control block places `write_dispatch_id` at offset `56`, `read_dispatch_id` at `128`, `compute_tmpring_size` at `140`, scratch SRD at `144`, and `queue_properties` at `180`; the CP derives the block base from `read_ptr - 128`. `amd_signal_t.value` sits at offset `8` (`kind` is at offset `0`).
- **CDNA3 (`gfx942`) silicon hazards & ABI invariants (verified live on MI325X):**
  - **DLOP (`v_dot*`) RAW hazard:** `v_dot4_i32_i8`, `v_dot4_u32_u8`, and `v_dot2_f32_f16` require **3 wait states (`s_nop 2`)** before a subsequent VALU instruction reads `vdst` (`s_nop 0` and `s_nop 1` read stale VGPR values on MI325X silicon).
  - **`VALUTransUseHazard`:** Transcendental VALU ops (`v_rcp_f32`, `v_rsq_f32`, `v_exp_f32`, `v_log_f32`, `v_sqrt_f32`) require **1 wait state (`s_nop 0`)** before a subsequent non-trans VALU reads `vdst` (without it, 16/64 lanes read stale values).
  - **Packed `v0` workitem IDs:** Like GFX11, CDNA3 `gfx942` packs 2D/3D workitem IDs into `v0` (`[9:0]=x`, `[19:10]=y`, `[29:20]=z`); `v1` is not initialized to `lane_id.y`.
  - **Per-process KFD VM binding & VA partitioning:** Linux `amdkfd` permits one `/dev/kfd` fd per process and binds `AMDKFD_IOC_ACQUIRE_VM` once per `mm`; `libkiln_kfd` shares `/dev/kfd`, tracks per-GPU VM bindings, and partitions GPUVM VA into 16 GiB slots per `(gpu, handle)` so multi-GPU XGMI peer maps never collide.
- **SDMA 6.0 `CONSTANT_FILL`:** `fillsize` must be `2` (32-bit dword fill) and the count field is `byte_count - 1`, capped at 4 MiB per packet.
- **AMDXDNA SHMEM alignment & PASID addresses:** Host heap VMAs must be aligned to a 64 MiB boundary (otherwise `aie2_hwctx_start` fails with `-EINVAL`/`-EIO`). Fresh SHMEM and imported DMA-BUF BOs return `UINT64_MAX` for `xdna_addr` until `mmap()` establishes a process virtual address under PASID, so `libkiln_npu` re-queries `AMDXDNA_GET_BO_INFO` after mapping.
- **Stock `amdxdna` 2.23.0 driver quirks:**
  - `user_start_col` is ignored on AIE2 runqueues in stock 2.23.0 (all single-column contexts share one partition); `driver/amdxdna/` fixes this in `aie2_ctx_runqueue.c`.
  - `DRM_AMDXDNA_QUERY_TELEMETRY` requires `CAP_SYS_ADMIN` in stock 2.23.0; `driver/amdxdna/` makes read-only telemetry configurable via `allow_unpriv_telemetry=1`.
  - `DRM_AMDXDNA_QUERY_AIE_STATUS` reports `cols_filled = 0xffffffff` when an idle context has `num_col = 0` due to `GENMASK` underflow in the kernel driver; callers must not interpret that sentinel as 32 active columns.
  - `DRM_IOCTL_AMDXDNA_SET_STATE` (preemption toggles and firmware log/trace enable) requires `DRM_ROOT_ONLY`.

- **NVIDIA Open GPU Kernel Modules & Blackwell (`sm_120` / `sm_121`) ABI invariants (verified live on GB10 R595 & RTX PRO 6000 R610):**
  - **`NVA06C_CTRL_CMD_GPFIFO_SCHEDULE` (`0xa06c0101`):** `NVA06F_CTRL_GPFIFO_SCHEDULE_PARAMS` is strictly **3 bytes** (`bEnable`, `bSkipSubmit`, `bSkipEnable`); passing 4 bytes returns `NV_ERR_INVALID_ARGUMENT` (`0x1f`).
  - **`NV_CHANNEL_ALLOC_PARAMS` R580/R595 vs R610+:** R580–R595 expects 368 bytes; R610+ (`610.x`/`615.x`/`620.x`) inserts `uint32_t hHandleVASpace` immediately after `hVASpace` (376 bytes). `src/gpu_nv.c` auto-selects based on `driver_major >= 600` with fallback.
  - **Active TPC/SM count:** `NV2080_CTRL_GR_INFO_INDEX_SHADER_PIPE_SUB_COUNT` (`0x09`) returns active TPC count (`24 × 2 = 48 SMs` on GB10; `94 × 2 = 188 SMs` on RTX PRO 6000), whereas `SHADER_PIPE_COUNT` (`0x07`) returns GPC count (`4` / `12`).
  - **Blackwell `QMDV05_00` & `cbuf0`:** 384-byte `QMDV05_00` with `cbuf0` driver parameter block (`dwords 188..191` = shared/local window VAs, `dword 223 = 0xfffdc0`). Barriered launches must use `NVC6C0_INVALIDATE_SHADER_CACHES` (`0x021C`, with hardware WFI + `FLUSH_DATA`) rather than `_NO_WFI` (`0x1698`) so back-to-back async dispatches observe monotonic timeline semaphore writes and prior global stores.
  - **Container-aware `/dev/nvidia*` discovery:** `NV_ESC_CARD_INFO` on `/dev/nvidiactl` lists all host GPUs even inside multi-tenant containers with only a subset mounted (e.g., `/dev/nvidia2`, `/dev/nvidia3`); `kiln_nv_enumerate()` and `kiln_nv_open(NULL, ...)` filter via `access("/dev/nvidiaN", R_OK | W_OK) == 0`.
  - **PTX 8.8 Blackwell syntax:** Labels cannot begin with `.` (`$L...`), `mma.sync` A/B fragment registers require `.reg .b32`, and Blackwell `e2m1x2` MXFP4 `cvt.rn.satfinite.e2m1x2.f32` / `cvt.rn.f16x2.e2m1x2` use `.reg .b8` directly.
  - **Cross-process NVRM object IPC & Linux DMA-BUF export:** `NV0000_CTRL_CMD_OS_UNIX_EXPORT_OBJECTS_TO_FD` (`0x3d0b`) requires a freshly opened `/dev/nvidiactl` fd passed in `params.fd` (passing `-1` returns `NV_ERR_INVALID_PARAMETER` `0x3b`); the receiving process imports via `GET_EXPORT_OBJECT_INFO` (`0x3d08`) + `IMPORT_OBJECTS_FROM_FD` (`0x3d0c`), allocating a cached peer `NV01_DEVICE_0` + `UVM_ENABLE_PEER_ACCESS` when `deviceInstance != nv->device_instance`. Genuine Linux `dma-buf` fds for GPUDirect RDMA (`ibv_reg_dmabuf_mr`) are exported via `NV_ESC_EXPORT_TO_DMABUF_FD` (`217`) on `/dev/nvidia<N>`.
  - **UVM channel/VASpace teardown & P0/PCIe Gen5 perf boost:** `kiln_nv_close()` must call `UVM_UNREGISTER_CHANNEL`, `UVM_UNREGISTER_GPU_VASPACE`, and `UVM_UNREGISTER_GPU` so a process can close and re-open the same GPU cleanly. Issuing `NV2080_CTRL_CMD_PERF_BOOST` (`0x2080200A`, `CMD_BOOST_TO_MAX | CUDA_YES`) on first active channel creation (and `CMD_CLEAR` on close) lifts idle GPUs from P8/PCIe Gen1 (~3 GB/s) to P0/PCIe Gen5 (`37.38 GB/s` 2× P2P AllReduce) while keeping passive `kiln-smi` telemetry at idle P8.
  - **Concurrent `barrier=0` QMD semaphore ordering:** `kiln_nv_launch_kernel_async(..., barrier=0)` omits per-QMD `release_sem` and defers a single `HOST_SEM_RELEASE_WFI` to `kiln_nv_flush()` / `kiln_nv_wait_idle()` so concurrent CTAs can never overwrite `compute_timeline` out of order.

See [Benchmarks](benchmarks.md) for measured latency, bandwidth, and end-to-end throughput numbers on this platform.
