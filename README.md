<p align="center"><img src="website/assets/logo.svg" width="112" alt="kiln"></p>

# kiln

[![CI](https://github.com/jdziat/kiln/actions/workflows/ci.yml/badge.svg)](https://github.com/jdziat/kiln/actions/workflows/ci.yml)
[![Docs](https://github.com/jdziat/kiln/actions/workflows/pages.yml/badge.svg)](https://jdziat.github.io/kiln/)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](https://github.com/jdziat/kiln/blob/main/LICENSE)

**A lightweight, zero-dependency open-source C11 runtime, standalone GPU/NPU compiler toolchain, and kernel driver suite for AMD GPUs, AMD XDNA NPUs, and NVIDIA Blackwell / DGX Spark platforms on Linux.**

Documentation: <https://jdziat.github.io/kiln/>

`kiln` replaces gigabytes of fragmented, distro-locked vendor software (**ROCm/ROCr + XRT + MLIR-AIE + CUDA Toolkit/NCCL + `rocm-smi`/`xrt-smi`**) with a single cohesive C11 stack (~2 MB built) that talks directly to Linux AMDGPU DRM, KFD AQL/SDMA user queues, AMDXDNA accelerator UAPIs, and NVIDIA Open GPU Kernel Module NVRM/UVM ioctls — with **zero LLVM, ROCm, XRT, MLIR-AIE, `libcuda.so`, CUDA Toolkit, or NCCL runtime dependencies**.

> **Scope note:** Live hardware validation covers **AMD Ryzen AI Max+ 395 (Strix Halo: `gfx1151` + XDNA2 AIE2P)**, **AMD Radeon AI PRO R9700 (RDNA4 `gfx1201`)**, **2× AMD Instinct MI325X (CDNA3 `gfx942` + XGMI)**, **NVIDIA DGX Spark (`GB10`, `sm_121`, `aarch64` Grace + 128 GB unified LPDDR5X)**, and **1×/2× NVIDIA RTX PRO 6000 Blackwell (`sm_120`)** with zero ROCm/HIP/RCCL/`libcuda.so`/NCCL dependencies. `kiln` includes cleanroom assemblers (`kiln-as`, `kiln-aie2p-as`), a multi-target typed-SSA kernel compiler (`libkiln_ir`, `kiln-cc`, and Python `@kiln.kernel` targeting GFX11, GFX12, GFX942, PTX 8.8 `sm_121`/`sm_120`, and AIE2P), and collective + training primitive libraries (`libkiln_coll`, `libkiln_ops`). The `llama.cpp` `KILN0` benchmark below comes from an external integration consuming `libkiln_gpu` and `libkiln_asm`.

## Why `kiln` vs. AMD's Official Stack?

| Dimension | Official AMD Stack (`ROCm` + `XRT` + `MLIR-AIE`) | `kiln` |
| --- | --- | --- |
| **Install footprint** | ~10–15 GB across separate ROCm, XRT, and MLIR-AIE stacks | **~2 MB** pure C11 libraries + 13 standalone CLIs |
| **GPU + NPU integration** | Separate runtimes, separate buffers, host-staged copies | **Unified `kiln_hetero` API**: zero-copy DMA-BUF shared memory + concurrent async GPU & NPU execution |
| **Kernel compilation** | Heavy `clang`/`ld.lld`/LLVM-AIE/MLIR-AIE pipelines (~0.5–2 s) | **Cleanroom `libkiln_ir` / `kiln-cc` / `@kiln.kernel`** (<0.5 ms GFX11/CDNA3 ELF64, in-memory AIE2P PDI+`insts.bin`) + GFX11, GFX942 & AIE2P assemblers (**42.55 µs** raw asm build) |
| **GPU dispatch & replay** | HIP/ROCr runtime layers (~5–20 µs) | **2.15 µs/kernel** chained async AQL (465k dispatches/s), **`kiln_gpu_graph`** single-packet `PM4_IB` replay (**0.19 µs/kernel** serialized on MI325X) |
| **Multi-GPU collectives** | RCCL + ROCm stack | **Direct XGMI P2P (`libkiln_coll`)**: single-process & cross-process KFD dma-buf `AllReduce` (**47.7 GB/s**), `AllGather` (**95.6 GB/s**), `ReduceScatter` (**82.5 GB/s**), `EP AllToAll-v` (**36.4 GB/s**) |
| **Distro / kernel portability** | Tightly coupled to specific Ubuntu LTS + ROCm kernel versions | Standard Linux UAPI (`amdgpu`, `/dev/kfd`, `amdxdna`); works on Linux 6.x & 7.x across distros and containers |
| **Telemetry CLI** | Separate `rocm-smi` (Python) + `xrt-smi` (root required for telemetry) | Single instant-startup **`kiln-smi`** (`--json` + live AIE column map) |
| **AIE2 NPU driver (`driver/amdxdna`)** | Ignores `user_start_col` on AIE2; telemetry locked behind `CAP_SYS_ADMIN` | Honors `user_start_col` placement hints on AIE2 + configurable unprivileged telemetry (`allow_unpriv_telemetry=1`) |

## Measured Performance on Strix Halo (Ryzen AI Max+ 395)

Measured on **AMD Ryzen AI Max+ 395** (Radeon 8060S `1002:1586`, 40 CUs @ 2900 MHz + XDNA2 NPU `1022:17f0`, 8×6 AIE2P array, 128 GB unified LPDDR5X-8000, Linux `6.17.0-14-generic`):

### Runtime & Compiler Microbenchmarks (`kiln-bench --iters 1000`)

| Benchmark | Measured Result | Notes |
| --- | --- | --- |
| In-memory GFX11 assemble + ELF64 code object | **42.55 µs** | 1,608 B loadable `.co`, zero external tools |
| GPU synchronous dispatch (KFD AQL) | **4.51 µs** mean (p50 `4.48 µs`, p99 `4.92 µs`) | Zero syscalls on dispatch hot path |
| GPU chained async dispatch (512 kernels) | **2.15 µs / kernel** (**465,000 dispatches/s**) | Hardware AQL barrier ordering + single `wait_idle` |
| GPU synchronous dispatch (DRM PM4 CS) | **15.28 µs** mean | Cached persistent DRM context + mapped IB |
| GPU SDMA 64 MiB linear copy (batched IB) | **73.98 GB/s** (`0.91 ms`) | Multi-packet single IB |
| NPU 16 MiB DMA passthrough (1 column) | **8.66 GB/s** (`1.94 ms`) | Zero-copy GPU↔NPU DMA-BUF |
| NPU 8-column bf16 GEMM (`512³`) | **1.41 TFLOPS** (`190.03 µs`) | Built entirely from in-repo AIE2P toolchain |

### End-to-End LLM Inference (`KILN0` Backend, `-fa 1 -ngl 99 -p 512 -n 32 -r 5`)

| Model | Size | `pp512` | `tg32` (`-p 0` peak) |
| --- | ---: | ---: | ---: |
| **Qwen3.5-35B-A3B `Q8_0`** | 34.36 GiB | **1,210.7 t/s** | **48.5 t/s** (`50.5 t/s`) |

### 2× AMD Instinct MI325X (`gfx942` CDNA3 + XGMI, Zero ROCm/RCCL)

| Benchmark | Measured Result | Notes |
| --- | --- | --- |
| `PM4_IB` graph replay (`barrier=3` / `barrier=1`) | **0.191 µs** / **0.653 µs** per kernel | Single-packet AQL `PM4_IB` (8.06× / 2.36× vs `hipGraphLaunch`) |
| Dense FP8 / 2:4 Sparse FP8 GEMM (`v_mfma` / `v_smfmac`) | **1,116.7 TF/s** / **1,251.2 eff TF/s** | `4096³` fused Bias+SiLU (`libkiln_ops`, up to **1,648.8 eff TF/s** on `8192³`) |
| Cross-process XGMI IPC `AllGather` / `ReduceScatter` | **95.64 GB/s** (64 MiB) / **82.48 GB/s** (16 MiB) | KFD dma-buf IPC (`libkiln_coll`), zero RCCL |
| XGMI P2P `AllReduce` (single-process / cross-process) | **47.69 GB/s** / **47.00 GB/s** (64 MiB) | ~97% of link, bit-identical deterministic rank order |

### NVIDIA DGX Spark (`GB10`, `sm_121`, `aarch64`) & RTX PRO 6000 Blackwell (`sm_120`, Zero `libcuda.so`)

| Platform | Benchmark | Measured Result | Notes |
| --- | --- | --- | --- |
| **DGX Spark GB10** (`sm_121`, 48 SMs, 128 GB unified) | Sync QMDv5 doorbell dispatch | **6.21 µs** mean (p50 `6.21 µs`, p99 `6.42 µs`) | Direct NVRM/UVM + BAR0 doorbell, zero `libcuda.so` |
| **DGX Spark GB10** (`sm_121`, Driver `595.99.02`) | QMDv5 hardware-chained graph (512 kernels) | **1.100 µs / kernel** (`563.40 µs` / graph) | Single BAR0 doorbell via `dependent_qmd0` |
| **DGX Spark GB10** (`sm_121`, `aarch64`) | Chained async dispatch (512 kernels) / Copy Engine | **2.21 µs/kernel** (452k/s) / **20.42 GB/s** | 127/127 CTests + live `@kiln.kernel` + 78 `libkiln_ops` |
| **RTX PRO 6000 Blackwell** (`sm_120`, 188 SMs, 96 GB) | Sync QMDv5 / QMDv5 graph (512k) / VRAM Copy | **10.20 µs** / **1.391 µs/k** / **74.15 GB/s** | 78/78 real PTX JIT (`sm_120a`), 2× UVM P2P collectives |

See [Benchmarks](docs/benchmarks.md) for full Strix Halo, MI325X, DGX Spark GB10, and RTX PRO 6000 methodology, baselines, and training primitives.

## Quick Start

```sh
# Build & test (static release)
cmake --preset release
cmake --build --preset release -j$(nproc)
ctest --test-dir build --output-on-failure -j4

# Unified GPU + NPU telemetry and reproducible benchmarks
./build/kiln-smi
./build/kiln-bench --iters 1000 --fixtures build/fixtures
```

Tests that require live GPU or NPU hardware return CTest's skip code (`77`) when the device is absent, so the offline compiler, ABI, and driver-logic suite builds and passes on any Linux host without AMD hardware.

### Zero-Copy Heterogeneous GPU + NPU in C

```c
#include <kiln/hetero.h>

kiln_hetero *ctx = NULL;
kiln_hetero_open(&ctx, NULL, NULL, KILN_HETERO_REQUIRE_BOTH);

// One zero-copy buffer addressable by CPU, GPU shaders, and NPU AIE2P cores
kiln_hetero_buffer *in = NULL, *out = NULL;
kiln_hetero_buffer_alloc(ctx, 4096, KILN_HETERO_BUF_SHARED, &in);
kiln_hetero_buffer_alloc(ctx, 4096, KILN_HETERO_BUF_SHARED, &out);

// Overlap asynchronous NPU execution with GPU AQL kernels
uint64_t npu_seq = 0;
kiln_hetero_buffer *bufs[] = { in, out };
kiln_hetero_npu_submit(ctx, prog, bufs, 2, &npu_seq);
kiln_gpu_launch_kernel_async(kiln_hetero_gpu(ctx), gpu_co, &gpu_kern, 1);

kiln_hetero_npu_wait(ctx, prog, npu_seq, 10000);
kiln_gpu_wait_idle(kiln_hetero_gpu(ctx), 10000);
```

## Documentation

| Page | What it covers |
| --- | --- |
| [Getting Started](docs/getting-started.md) | Prerequisites, CMake presets, building, testing, and CMake/`pkg-config` integration |
| [Architecture Overview](docs/architecture.md) | Layered libraries, zero-syscall AQL & graph replay fast paths, and unified memory model |
| [Runtime & Graph API](docs/runtime-api.md) | C11 API guide for `libkiln_gpu`, `kiln_gpu_graph`, `libkiln_kfd`, `libkiln_npu`, and `libkiln_hetero` |
| [CDNA3 Training & Collectives](docs/training-primitives.md) | Direct XGMI P2P & cross-process IPC collectives (`libkiln_coll`) and 67 CDNA3 training/QAT/RLVR primitives (`libkiln_ops`) |
| [Kernel Toolchain](docs/kernel-toolchain.md) | Cleanroom multi-target compiler (`libkiln_ir`, `kiln-cc`), GFX11/GFX942 assemblers (`kiln-as`), and AIE2P NPU pipeline |
| [CLI Reference](docs/cli-reference.md) | All 13 standalone CLIs (`kiln-cc`, `kiln-smi`, `kiln-bench`, `kiln-as`, and NPU toolchain) |
| [Python Bindings](docs/python-bindings.md) | Zero-dependency `ctypes` bindings, `@kiln.kernel` JIT decorator, and unified GPU+NPU buffers |
| [Benchmarks](docs/benchmarks.md) | Strix Halo microbenchmarks and end-to-end LLM inference numbers |
| [Hardware Validation](docs/hardware-validation.md) | Live device bring-up notes and complete hardware test coverage |
| [Kernel Drivers](docs/drivers.md) | Stock `amdgpu`/`amdxdna` vs. `driver/amdxdna/` (`kiln.ko`) and `driver/kiln_gpu/` |
| [Vendored UAPI Headers](docs/vendored-uapi.md) | Provenance and licensing of pinned Linux kernel UAPI headers |
| [Security Policy](SECURITY.md) | Vulnerability disclosure and scope |
| [Contributing](CONTRIBUTING.md) | Design principles, presets, Conventional Commits, and PR expectations |

## License

- Userspace libraries, compiler toolchains, CLIs, Python bindings, tests, and `driver/kiln_gpu/`: **MIT** ([LICENSE](LICENSE)).
- Vendored Linux kernel UAPI headers under `include/kiln/uapi/`: **GPL-2.0 WITH Linux-syscall-note** (see [docs/vendored-uapi.md](docs/vendored-uapi.md)).
- `driver/amdxdna/` and `driver/vendor/amdxdna/`: **GPL-2.0** (matching upstream Linux `amdxdna`).
