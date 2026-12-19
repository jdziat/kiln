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

## 2. End-to-End LLM Inference (`AMDOSS0` Backend in `llama.cpp`)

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
