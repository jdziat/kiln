<p align="center"><img src="website/assets/logo.svg" width="112" alt="amdoss"></p>

# amdoss

[![CI](https://github.com/jdziat/amd-gpu-npu-oss/actions/workflows/ci.yml/badge.svg)](https://github.com/jdziat/amd-gpu-npu-oss/actions/workflows/ci.yml)
[![Docs](https://github.com/jdziat/amd-gpu-npu-oss/actions/workflows/pages.yml/badge.svg)](https://jdziat.github.io/amd-gpu-npu-oss/)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](https://github.com/jdziat/amd-gpu-npu-oss/blob/main/LICENSE)

**A lightweight, zero-dependency open-source C11 runtime, standalone GPU/NPU compiler toolchain, and kernel driver suite for AMD GPUs and AMD XDNA NPUs on Linux.**

Documentation: <https://jdziat.github.io/amd-gpu-npu-oss/>

`amdoss` replaces gigabytes of fragmented, distro-locked vendor software (**ROCm/ROCr + XRT + MLIR-AIE + `rocm-smi` + `xrt-smi`**) with a single cohesive C11 stack (~2 MB built) that talks directly to Linux AMDGPU DRM, KFD AQL/SDMA user queues, and AMDXDNA accelerator UAPIs — with **zero LLVM, ROCm, XRT, or MLIR-AIE runtime dependencies**.

> **Scope note:** Live hardware validation covers **AMD Ryzen AI Max+ 395 (Strix Halo: `gfx1151` + XDNA2 AIE2P)** on Linux 6.17 and 7.0 and **2× AMD Instinct MI325X (CDNA3 `gfx942` + XGMI)** with zero ROCm/HIP/RCCL dependencies. `amdoss` includes low-level GFX11, CDNA3 (`gfx942`), and AIE2P assemblers (`amdoss-as`, `amdoss-aie2p-as`), a cleanroom typed-SSA kernel compiler (`libamdoss_ir`, `amdoss-cc`, and Python `@amdoss.kernel`), and CDNA3 XGMI collective + training primitive libraries (`libamdoss_coll`, `libamdoss_ops`) — it is not a general-purpose C/C++/HIP compiler. The `llama.cpp` `AMDOSS0` benchmark below comes from an external integration consuming `libamdoss_gpu` and `libamdoss_asm`.

## Why `amdoss` vs. AMD's Official Stack?

| Dimension | Official AMD Stack (`ROCm` + `XRT` + `MLIR-AIE`) | `amdoss` |
| --- | --- | --- |
| **Install footprint** | ~10–15 GB across separate ROCm, XRT, and MLIR-AIE stacks | **~2 MB** pure C11 libraries + 13 standalone CLIs |
| **GPU + NPU integration** | Separate runtimes, separate buffers, host-staged copies | **Unified `amdoss_hetero` API**: zero-copy DMA-BUF shared memory + concurrent async GPU & NPU execution |
| **Kernel compilation** | Heavy `clang`/`ld.lld`/LLVM-AIE/MLIR-AIE pipelines (~0.5–2 s) | **Cleanroom `libamdoss_ir` / `amdoss-cc` / `@amdoss.kernel`** (<0.5 ms GFX11/CDNA3 ELF64, in-memory AIE2P PDI+`insts.bin`) + GFX11, GFX942 & AIE2P assemblers (**42.55 µs** raw asm build) |
| **GPU dispatch & replay** | HIP/ROCr runtime layers (~5–20 µs) | **2.15 µs/kernel** chained async AQL (465k dispatches/s), **`amdoss_gpu_graph`** single-packet `PM4_IB` replay (**0.19 µs/kernel** serialized on MI325X) |
| **Multi-GPU collectives** | RCCL + ROCm stack | **Direct XGMI P2P (`libamdoss_coll`)**: single-process & cross-process KFD dma-buf `AllReduce` (**47.7 GB/s**), `AllGather` (**95.6 GB/s**), `ReduceScatter` (**82.5 GB/s**), `EP AllToAll-v` (**36.4 GB/s**) |
| **Distro / kernel portability** | Tightly coupled to specific Ubuntu LTS + ROCm kernel versions | Standard Linux UAPI (`amdgpu`, `/dev/kfd`, `amdxdna`); works on Linux 6.x & 7.x across distros and containers |
| **Telemetry CLI** | Separate `rocm-smi` (Python) + `xrt-smi` (root required for telemetry) | Single instant-startup **`amdoss-smi`** (`--json` + live AIE column map) |
| **AIE2 NPU driver (`driver/amdxdna`)** | Ignores `user_start_col` on AIE2; telemetry locked behind `CAP_SYS_ADMIN` | Honors `user_start_col` placement hints on AIE2 + configurable unprivileged telemetry (`allow_unpriv_telemetry=1`) |

## Measured Performance on Strix Halo (Ryzen AI Max+ 395)

Measured on **AMD Ryzen AI Max+ 395** (Radeon 8060S `1002:1586`, 40 CUs @ 2900 MHz + XDNA2 NPU `1022:17f0`, 8×6 AIE2P array, 128 GB unified LPDDR5X-8000, Linux `6.17.0-14-generic`):

### Runtime & Compiler Microbenchmarks (`amdoss-bench --iters 1000`)

| Benchmark | Measured Result | Notes |
| --- | --- | --- |
| In-memory GFX11 assemble + ELF64 code object | **42.55 µs** | 1,608 B loadable `.co`, zero external tools |
| GPU synchronous dispatch (KFD AQL) | **4.51 µs** mean (p50 `4.48 µs`, p99 `4.92 µs`) | Zero syscalls on dispatch hot path |
| GPU chained async dispatch (512 kernels) | **2.15 µs / kernel** (**465,000 dispatches/s**) | Hardware AQL barrier ordering + single `wait_idle` |
| GPU synchronous dispatch (DRM PM4 CS) | **15.28 µs** mean | Cached persistent DRM context + mapped IB |
| GPU SDMA 64 MiB linear copy (batched IB) | **73.98 GB/s** (`0.91 ms`) | Multi-packet single IB |
| NPU 16 MiB DMA passthrough (1 column) | **8.66 GB/s** (`1.94 ms`) | Zero-copy GPU↔NPU DMA-BUF |
| NPU 8-column bf16 GEMM (`512³`) | **1.41 TFLOPS** (`190.03 µs`) | Built entirely from in-repo AIE2P toolchain |

### End-to-End LLM Inference (`AMDOSS0` Backend, `-fa 1 -ngl 99 -p 512 -n 32 -r 5`)

| Model | Size | `pp512` | `tg32` (`-p 0` peak) |
| --- | ---: | ---: | ---: |
| **Qwen3.5-35B-A3B `Q8_0`** | 34.36 GiB | **1,210.7 t/s** | **48.5 t/s** (`50.5 t/s`) |

### 2× AMD Instinct MI325X (`gfx942` CDNA3 + XGMI, Zero ROCm/RCCL)

| Benchmark | Measured Result | Notes |
| --- | --- | --- |
| `PM4_IB` graph replay (`barrier=3` / `barrier=1`) | **0.191 µs** / **0.653 µs** per kernel | Single-packet AQL `PM4_IB` (8.06× / 2.36× vs `hipGraphLaunch`) |
| Dense FP8 / 2:4 Sparse FP8 GEMM (`v_mfma` / `v_smfmac`) | **1,116.7 TF/s** / **1,251.2 eff TF/s** | `4096³` fused Bias+SiLU (`libamdoss_ops`, up to **1,648.8 eff TF/s** on `8192³`) |
| Cross-process XGMI IPC `AllGather` / `ReduceScatter` | **95.64 GB/s** (64 MiB) / **82.48 GB/s** (16 MiB) | KFD dma-buf IPC (`libamdoss_coll`), zero RCCL |
| XGMI P2P `AllReduce` (single-process / cross-process) | **47.69 GB/s** / **47.00 GB/s** (64 MiB) | ~97% of link, bit-identical deterministic rank order |

See [Benchmarks](docs/benchmarks.md) for full Strix Halo and MI325X methodology, baselines, and training primitives.

## Quick Start

```sh
# Build & test (static release)
cmake --preset release
cmake --build --preset release -j$(nproc)
ctest --test-dir build --output-on-failure -j4

# Unified GPU + NPU telemetry and reproducible benchmarks
./build/amdoss-smi
./build/amdoss-bench --iters 1000 --fixtures build/fixtures
```

Tests that require live GPU or NPU hardware return CTest's skip code (`77`) when the device is absent, so the offline compiler, ABI, and driver-logic suite builds and passes on any Linux host without AMD hardware.

### Zero-Copy Heterogeneous GPU + NPU in C

```c
#include <amdoss/hetero.h>

amdoss_hetero *ctx = NULL;
amdoss_hetero_open(&ctx, NULL, NULL, AMDOSS_HETERO_REQUIRE_BOTH);

// One zero-copy buffer addressable by CPU, GPU shaders, and NPU AIE2P cores
amdoss_hetero_buffer *in = NULL, *out = NULL;
amdoss_hetero_buffer_alloc(ctx, 4096, AMDOSS_HETERO_BUF_SHARED, &in);
amdoss_hetero_buffer_alloc(ctx, 4096, AMDOSS_HETERO_BUF_SHARED, &out);

// Overlap asynchronous NPU execution with GPU AQL kernels
uint64_t npu_seq = 0;
amdoss_hetero_buffer *bufs[] = { in, out };
amdoss_hetero_npu_submit(ctx, prog, bufs, 2, &npu_seq);
amdoss_gpu_launch_kernel_async(amdoss_hetero_gpu(ctx), gpu_co, &gpu_kern, 1);

amdoss_hetero_npu_wait(ctx, prog, npu_seq, 10000);
amdoss_gpu_wait_idle(amdoss_hetero_gpu(ctx), 10000);
```

## Documentation

| Page | What it covers |
| --- | --- |
| [Getting Started](docs/getting-started.md) | Prerequisites, CMake presets, building, testing, and CMake/`pkg-config` integration |
| [Architecture Overview](docs/architecture.md) | Layered libraries, zero-syscall AQL & graph replay fast paths, and unified memory model |
| [Runtime & Graph API](docs/runtime-api.md) | C11 API guide for `libamdoss_gpu`, `amdoss_gpu_graph`, `libamdoss_kfd`, `libamdoss_npu`, and `libamdoss_hetero` |
| [CDNA3 Training & Collectives](docs/training-primitives.md) | Direct XGMI P2P & cross-process IPC collectives (`libamdoss_coll`) and 67 CDNA3 training/QAT/RLVR primitives (`libamdoss_ops`) |
| [Kernel Toolchain](docs/kernel-toolchain.md) | Cleanroom multi-target compiler (`libamdoss_ir`, `amdoss-cc`), GFX11/GFX942 assemblers (`amdoss-as`), and AIE2P NPU pipeline |
| [CLI Reference](docs/cli-reference.md) | All 13 standalone CLIs (`amdoss-cc`, `amdoss-smi`, `amdoss-bench`, `amdoss-as`, and NPU toolchain) |
| [Python Bindings](docs/python-bindings.md) | Zero-dependency `ctypes` bindings, `@amdoss.kernel` JIT decorator, and unified GPU+NPU buffers |
| [Benchmarks](docs/benchmarks.md) | Strix Halo microbenchmarks and end-to-end LLM inference numbers |
| [Hardware Validation](docs/hardware-validation.md) | Live device bring-up notes and complete hardware test coverage |
| [Kernel Drivers](docs/drivers.md) | Stock `amdgpu`/`amdxdna` vs. `driver/amdxdna/` (`amdoss.ko`) and `driver/amdoss_gpu/` |
| [Vendored UAPI Headers](docs/vendored-uapi.md) | Provenance and licensing of pinned Linux kernel UAPI headers |
| [Security Policy](SECURITY.md) | Vulnerability disclosure and scope |
| [Contributing](CONTRIBUTING.md) | Design principles, presets, Conventional Commits, and PR expectations |

## License

- Userspace libraries, compiler toolchains, CLIs, Python bindings, tests, and `driver/amdoss_gpu/`: **MIT** ([LICENSE](LICENSE)).
- Vendored Linux kernel UAPI headers under `include/amdoss/uapi/`: **GPL-2.0 WITH Linux-syscall-note** (see [docs/vendored-uapi.md](docs/vendored-uapi.md)).
- `driver/amdxdna/` and `driver/vendor/amdxdna/`: **GPL-2.0** (matching upstream Linux `amdxdna`).
