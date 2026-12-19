# Benchmarks

All numbers on this page were measured directly on AMD hardware:

- **AMD Ryzen AI Max+ 395 (Strix Halo):** Radeon 8060S (`1002:1586`, `gfx1151`, 40 CUs @ 2900 MHz, 32 MiB MALL), AMD XDNA2 (`1022:17f0`, 8×6 AIE2P array, 50 TOPS), 16C/32T Zen 5, 128 GB unified LPDDR5X-8000, Linux `6.17.0-14-generic`
- **2× AMD Instinct MI325X (CDNA3):** `2× 1002:74a5` (`gfx942`, 304 CUs / 8 XCCs @ 2100 MHz each), `512 GiB` total HBM3E (`256 GiB` CPU-visible large-BAR per GPU), `64 GB/s` direct XGMI P2P interconnect, Linux DRM `3.64`

## 1. Runtime & Compiler Microbenchmarks (`amdoss-bench`)

### Strix Halo (`gfx1151` + XDNA2)

Measured with `./build/amdoss-bench --iters 1000 --fixtures build/fixtures`:

| Benchmark | Measured Result | Notes |
| --- | --- | --- |
| In-memory GFX11 assemble + ELF64 code object | **42.55 µs** | 1,608 B loadable `.co`, zero external tools |
| GPU synchronous dispatch (KFD AQL) | **4.51 µs** mean (p50 `4.48 µs`, p99 `4.92 µs`) | Zero syscalls on dispatch hot path |
| GPU chained async dispatch (512 kernels) | **2.15 µs / kernel** (**465,000 dispatches/s**) | Hardware AQL barrier ordering + single `wait_idle` |
| GPU synchronous dispatch (DRM PM4 CS) | **15.28 µs** mean | Cached persistent DRM context + mapped IB |
| GPU SDMA 64 MiB linear copy (batched IB) | **73.98 GB/s** (`0.91 ms`) | Multi-packet single IB |
| NPU 16 MiB DMA passthrough (1 column) | **8.66 GB/s** (`1.94 ms`) | Zero-copy GPU↔NPU DMA-BUF |
| NPU 8-column bf16 GEMM (`512³`) | **1.41 TFLOPS** (`190.03 µs`) | Built entirely from in-repo AIE2P toolchain |

### 2× AMD Instinct MI325X (`gfx942`, CDNA3)

Measured with `./build/amdoss-bench` and `./build/amdoss-gpu-xgmi-p2p-test`:

| Benchmark | Measured Result | Notes |
| --- | --- | --- |
| In-memory GFX942 assemble + ELF64 code object | **46.08 µs** | 1,608 B loadable `.co`, zero external tools |
| GPU synchronous dispatch (KFD AQL) | **8.74 µs** mean (p50 `8.65 µs`, p99 `10.99 µs`) | Zero syscalls on dispatch hot path |
| GPU chained async dispatch (512 kernels) | **2.33 µs / kernel** (**429,000 dispatches/s**) | Hardware AQL barrier ordering + single `wait_idle` |
| GPU SDMA 4.4.2 64 MiB HBM3E copy (batched IB) | **56.67 GB/s** (`1.18 ms`) | Single-engine SDMA linear copy |
| 2× GPU XGMI SDMA P2P 64 MiB HBM3E→HBM3E copy | **49.03 GB/s** | Direct GPU0→GPU1 peer-mapped HBM over `KFD_IOC_QUEUE_TYPE_SDMA_XGMI` |

## 2. Head-to-Head CDNA3 Benchmark: `amdoss` vs Stock ROCm 7.14 / PyTorch 2.12 (MI325X)

Measured back-to-back on the exact same **AMD Instinct MI325X** (`gfx942`, 304 CUs / 8 XCCs, 256 GiB HBM3E, 256 MiB Infinity Cache / MALL) against stock **ROCm `7.14.60850` / PyTorch `2.12.0+rocm7.14.0` / `hipcc` (AMD Clang 23) / `torch.compile` (Triton) / `rocBLAS`**. Every `amdoss` kernel is assembled and static hazard-checked in-memory by `libamdoss_asm` / `libamdoss_ir` with zero LLVM/ROCm/HIP runtime dependencies and verified against CPU references on live silicon:

| Workload (`gfx942`, MI325X) | Stock ROCm / PyTorch Best | `amdoss` (Pure C11) | Speedup |
| --- | ---: | ---: | ---: |
| **Cold JIT compile (`RMSNorm`)** | `353,000 µs` (`hipcc -O3 --genco`, 10,128 B) | **`161.65 µs`** (2,384 B ELF64) | **2,184×** |
| **Sync kernel launch (`noop`)** | `11.48 µs` (`hipLaunchKernel`) | **`9.01 µs`** (KFD AQL) | **1.27×** |
| **RMSNorm `[4096, 4096]` f32** | `124.68 µs` eager / `44.64 µs` `F.rms_norm` / `36.15 µs` `torch.compile` | **`29.49 µs`** (**4,551 GB/s**) | **1.23× vs `torch.compile`** (`4.23×` eager, `1.51×` `F.rms_norm`) |
| **RMSNorm `[8192, 4096]` f32** | `226.45 µs` eager / `88.58 µs` `F.rms_norm` / `61.31 µs` `torch.compile` | **`59.76 µs`** (**4,493 GB/s**) | **1.03× vs `torch.compile`** (`3.79×` eager, `1.48×` `F.rms_norm`) |
| **Softmax `[4096, 4096]` f32** | `38.85 µs` `F.softmax` / `52.18 µs` `torch.compile` | **`28.39 µs`** (**4,728 GB/s**) | **1.37× vs `F.softmax`** (`1.84×` `torch.compile`) |
| **Softmax `[8192, 4096]` f32** | `72.98 µs` `F.softmax` / `100.40 µs` `torch.compile` | **`58.90 µs`** (**4,558 GB/s**) | **1.24× vs `F.softmax`** (`1.70×` `torch.compile`) |
| **FP16 GEMV `8192×8192`** | `40.36 µs` `torch.matmul` / `39.24 µs` `F.linear` (rocBLAS) | **`29.57 µs`** (**4,541 GB/s**) | **1.33× vs `F.linear`** (`1.36×` `torch.matmul`) |
| **FP16 GEMV `4096×14336`** | `38.94 µs` `torch.matmul` / `28.39 µs` `F.linear` (rocBLAS) | **`26.11 µs`** (**4,501 GB/s**) | **1.09× vs `F.linear`** (`1.49×` `torch.matmul`) |
| **Q8 Int8 GEMV `8192×8192`** | `39.24 µs` (FP16 rocBLAS; no native PyTorch W8A8 GEMV) | **`10.16 µs`** (**6,610 GB/s**) | **3.86× vs FP16 rocBLAS** |
| **Q8 Int8 GEMV `4096×14336`** | `28.39 µs` (FP16 rocBLAS) | **`8.63 µs`** (**6,808 GB/s**) | **3.29× vs FP16 rocBLAS** |
| **256 MiB HBM3E STREAM copy** | `131.04 µs` `hipMemcpyAsync` / `119.86 µs` PyTorch `.copy_()` | **`106.73 µs`** (**5,030 GB/s**) | **1.12× vs PyTorch** (`1.23×` `hipMemcpyAsync`) |
| **512-kernel empty graph replay** | **`790.87 µs`** (`1.545 µs/k`, `hipGraph`) / `874.41 µs` (`CUDAGraph`) | `1,091.83 µs` (`2.132 µs/k`, AQL ring) | `0.72×` (MEC AQL packet rate vs HIP PM4 IB) |

### What Drove the CDNA3 Gains

1. **VRAM Kernarg Ring & Graph Pool (`src/gpu.c`):** Placing `gpu->kernarg_ring` and `graph->ka_bo` in CPU-visible HBM3E (`AMDOSS_GPU_HEAP_VRAM` with automatic `GTT` fallback) eliminated 8-XCC PCIe kernarg fan-out reads, cutting ~3.5–5.5 µs off every kernel dispatch and pushing effective bandwidth by +15–30% across the board.
2. **CDNA3 `nt` Streaming + L1/MALL Residency:** Marking streaming matrices/activations (`W` in GEMV, `X`/`Y` in RMSNorm/Softmax/STREAM) with `nt` avoids polluting the 32 KiB L1 vector caches so shared vectors (`X` in GEMV, `w` in RMSNorm) stay 100% L1-resident while still hitting the MI325X's 256 MiB Infinity Cache (MALL) — driving Q8 GEMV to **6.61–6.81 TB/s** and 256 MiB STREAM copy to **5.03 TB/s**.
3. **Zero-LDS DPP Wave64 Reductions & Interleaved DLOP Software Pipelining:** Replacing 6-stage `ds_bpermute_b32` with 6-stage `v_{add,max}_f32_dpp` + `v_readlane_b32`, keeping VGPR budgets at `24–32` (maximum 32 waves/CU occupancy), double-buffering `global_load_dwordx4` with `s_waitcnt vmcnt(2|3)`, and interleaving 4 independent `v_dot2_f32_f16` / `v_dot4_i32_i8` accumulators hides 100% of CDNA3's 3-cycle DLOP latency with zero `s_nop` stalls inside the inner loop.
4. **Empty-Kernel Graph Replay Tradeoff:** Stock `hipGraphLaunch` (`1.545 µs/kernel`) replays a pre-built PM4 indirect buffer directly, whereas `amdoss_gpu_graph_replay` submits standard 64-byte AQL packets through the MEC AQL ring (`2.132 µs/kernel`, `2.59 µs` total CPU submit time for 512 kernels). For compute kernels (8–60+ µs each), `amdoss` leads end-to-end.

## 3. End-to-End LLM Inference (`AMDOSS0` Backend in `llama.cpp`)

To validate `amdoss` on real production workloads, the `AMDOSS0` ggml backend builds its GFX11 kernels entirely through `libamdoss_asm`, stores weights and KV cache zero-copy in `AMDOSS_GPU_HEAP_GTT`, and replays decode graphs through `amdoss_gpu_graph`.

Measured on Strix Halo (Radeon 8060S, 128 GB unified LPDDR5X-8000) with `llama-bench -fa 1 -ngl 99 -p 512 -n 32 -r 5` (standalone cold-KV `-p 0 -n 32` peak `tg32` in parentheses):

| Model | Size | Baseline `pp512` | Optimized `pp512` | Gain | Baseline `tg32` | Optimized `tg32` | Gain |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| **Qwen3.5-35B-A3B `Q8_0`** | 34.36 GiB | 560.0 t/s | **1,210.7 t/s** | **2.16×** | 46.6 t/s | **48.5 t/s** (`50.5`) | **1.04×–1.08×** |

### What Drove the Gains

1. **AQL Graph Capture & Replay (`amdoss_gpu_graph`):** Capturing decode graphs (1,342 launches/token on Qwen3.5-35B-A3B) into a persistent GPU kernarg pool with immediate first-packet doorbell kick cut CPU enqueue overhead to `~120–330 µs/token`.
2. **GFX11 FP16 WMMA MoE Prefill (`t32`):** Parallel 256-thread hardware-LDS-atomic MoE planning paired with `64×32×64` FP16 WMMA kernels delivered a **2.16×** prompt-processing speedup on `Q8_0` MoE prefill.
3. **Zero-LDS Wave32 Decode Kernels & Fusions:** Replacing LDS LUTs with bank-conflict-free `ds_bpermute_b32` and fusing attention/norm epilogues drove `Q8_0` decode to **~182 GB/s** end-to-end effective LPDDR5X bandwidth.

### Unified Memory Findings on Strix Halo

- **Where zero-copy unified GTT wins:** Holding weights, KV cache, and activations directly in `AMDOSS_GPU_HEAP_GTT` eliminates all host-device staging copies, PCIe transfers, and VRAM capacity walls (allowing 34+ GiB models to run natively on a single iGPU).
- **Where mid-graph CPU+GPU splitting loses:** We explicitly benchmarked splitting prefill tokens concurrently across the 16 Zen 5 AVX-512 CPU cores and GFX1151 GPU WMMA over coherent GTT. On Qwen3.5-35B-A3B `Q8_0` (`1,216 → 786 t/s`), mid-graph splitting regressed significantly because draining the async GPU queue per layer introduces idle bubbles and both engines contend for the same 256 GB/s LPDDR5X bus while GPU WMMA delivers ~25× higher compute throughput per layer. Keeping compute graphs purely on GPU over zero-copy GTT is strictly faster.

See [Hardware Validation](hardware-validation.md) for the complete device bring-up and test matrix across CTest targets.
