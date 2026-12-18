# Benchmarks

All numbers on this page were measured directly on **AMD Ryzen AI Max+ 395 (Strix Halo)** hardware:

- **GPU:** Radeon 8060S (`1002:1586`, `gfx1151`), 40 CUs @ 2900 MHz, 32 MiB MALL (Infinity Cache)
- **NPU:** AMD XDNA2 (`1022:17f0`), 8×6 AIE2P array, 50 TOPS peak
- **CPU & Memory:** 16-core / 32-thread Zen 5 (AVX-512), 128 GB unified LPDDR5X-8000 (256 GB/s theoretical peak, ~215 GB/s sustained GPU copy)
- **OS:** Linux `6.17.0-14-generic`

## 1. Runtime & Compiler Microbenchmarks (`amdoss-bench`)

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

## 2. End-to-End LLM Inference (`AMDOSS0` Backend in Salamander)

To validate `amdoss` on real production workloads, the `AMDOSS0` ggml backend builds 133 GFX11 kernels entirely through `libamdoss_asm`, stores weights and KV cache zero-copy in `AMDOSS_GPU_HEAP_GTT`, and replays decode graphs through `amdoss_gpu_graph`.

Measured on Strix Halo (`gmtek-002`) with `salamander-bench -fa 1 -ngl 99 -p 512 -n 32 -r 5` (standalone cold-KV `-p 0 -n 32` peak `tg32` in parentheses):

| Model | Size | Baseline `pp512` | Optimized `pp512` | Gain | Baseline `tg32` | Optimized `tg32` | Gain |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| **Zaya 1.5 FLUTE4B `max-q4k`** | 6.15 GiB | — | **2,415.0 t/s** | — | — | **112.6 t/s** (`114.7`) | — |
| **Zaya 1.5 FLUTE4B `fast-q6k`** | 6.33 GiB | — | **2,428.5 t/s** | — | — | **105.9 t/s** (`109.1`) | — |
| **Zaya 1.5 FLUTE4B `rlvr`** | 6.70 GiB | 1,576.0 t/s | **2,459.9 t/s** | **1.56×** | 65.5 t/s | **101.7 t/s** (`105.5`) | **1.55×–1.61×** |
| **Qwen3.5-35B-A3B `Q8_0`** | 34.36 GiB | 560.0 t/s | **1,210.7 t/s** | **2.16×** | 46.6 t/s | **48.5 t/s** (`50.5`) | **1.04×–1.08×** |
| **Qwen4-35B-A3B `modelD` (QTIP2B)** | 20.55 GiB | 378.0 t/s | **805.5 t/s** | **2.13×** | 38.9 t/s | **39.2 t/s** (`42.7`) | **1.01×–1.10×** |
| **Inkling2-Mini-v3 `BitCos`** | 8.99 GiB | 330.0 t/s | **522.3 t/s** (`555.2`*) | **1.58×–1.68×** | 22.2 t/s | **22.8 t/s** (`23.8`) | **1.03×–1.07×** |

*\*Standalone `-p 512 -n 0` prefill peak on Inkling2 was `555.2 t/s`.*

### What Drove the Gains

1. **AQL Graph Capture & Replay (`amdoss_gpu_graph`):** Capturing decode graphs (734 launches/token on Zaya, 1,342 on Qwen3.5, 4,889 on Inkling2) into a persistent GPU kernarg pool with immediate first-packet doorbell kick cut CPU enqueue overhead to `~120–330 µs/token`.
2. **GFX11 FP16 WMMA MoE Prefill (`t32`):** Parallel 256-thread hardware-LDS-atomic MoE planning (`moe_plan_t32`) paired with `64×32×64` FP16 WMMA kernels for `QTIP2B`, `Q4_K`, `Q8_0`, and `BitCos` delivered **1.6×–2.2×** prompt-processing speedups across all MoE architectures.
3. **Zero-LDS Wave32 Decode Kernels & Mega-Fusions:** Replacing LDS LUTs with bank-conflict-free `ds_bpermute_b32`, batching parallel SpQR CSR and bias bursts, fusing `ROPE(K)` and `QKV4`, and collapsing super-expert blends drove `lm_head` to **198 GB/s** and Qwen3.5 `Q8_0` decode to **~182 GB/s** end-to-end effective LPDDR5X bandwidth.

### Unified Memory Findings on Strix Halo

- **Where zero-copy unified GTT wins:** Holding weights, KV cache, and activations directly in `AMDOSS_GPU_HEAP_GTT` eliminates all host-device staging copies, PCIe transfers, and VRAM capacity walls (allowing 34+ GiB models to run natively on a single iGPU).
- **Where mid-graph CPU+GPU splitting loses:** We explicitly benchmarked splitting prefill tokens concurrently across the 16 Zen 5 AVX-512 CPU cores (`VDPBF16PS` / AVX-512 FMA / `TZCNT` BitCos) and GFX1151 GPU WMMA over coherent GTT. On both Inkling2 (`555 → 158 t/s`) and Qwen3.5 `Q8_0` (`1,216 → 786 t/s`), mid-graph splitting regressed significantly because draining the async GPU queue per layer introduces idle bubbles and both engines contend for the same 256 GB/s LPDDR5X bus while GPU WMMA delivers ~25× higher compute throughput per layer. Keeping compute graphs purely on GPU over zero-copy GTT is strictly faster.

See [Hardware Validation](hardware-validation.md) for the complete device bring-up and test matrix across CTest targets.
