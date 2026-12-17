# amdoss

**A lightweight, zero-dependency open-source C11 runtime, standalone GPU/NPU compiler toolchain, and kernel driver suite for AMD GPUs and AMD XDNA NPUs on Linux.**

`amdoss` replaces gigabytes of fragmented, distro-locked vendor software (**ROCm/ROCr + XRT + MLIR-AIE + `rocm-smi` + `xrt-smi`**) with a single cohesive C11 stack (~2 MB built) that talks directly to Linux AMDGPU DRM, KFD AQL/SDMA user queues, and AMDXDNA accelerator UAPIs — with **zero LLVM, ROCm, XRT, or MLIR-AIE runtime dependencies**.

## Why `amdoss` vs. AMD's Official Stack?

| Dimension | Official AMD Stack (`ROCm` + `XRT` + `MLIR-AIE`) | `amdoss` |
| --- | --- | --- |
| **Install footprint** | ~10–15 GB across separate ROCm, XRT, and MLIR-AIE stacks | **~2 MB** pure C11 libraries + 12 standalone CLIs |
| **GPU + NPU integration** | Separate runtimes, separate buffers, host-staged copies | **Unified `amdoss_hetero` API**: zero-copy DMA-BUF shared memory + concurrent async GPU & NPU execution |
| **Kernel compilation** | Heavy `clang`/`ld.lld`/LLVM-AIE/MLIR-AIE pipelines (~0.5–2 s) | **In-repo GFX11 & AIE2P assemblers, router, CDO/PDI packers** (**42.5 µs** in-memory GFX11 ELF64 build) |
| **GPU dispatch latency** | HIP/ROCr runtime layers (~5–20 µs) | **2.15 µs/kernel** chained async AQL (465k dispatches/s), **4.51 µs** sync AQL (zero syscalls on hot path) |
| **Distro / kernel portability** | Tightly coupled to specific Ubuntu LTS + ROCm kernel versions | Standard Linux UAPI (`amdgpu`, `/dev/kfd`, `amdxdna`); works on Linux 6.x & 7.x across distros and containers |
| **Telemetry CLI** | Separate `rocm-smi` (Python) + `xrt-smi` (root required for telemetry) | Single instant-startup **`amdoss-smi`** (`--json` + live AIE column map) |
| **AIE2 NPU driver (`driver/amdxdna`)** | Ignores `user_start_col` on AIE2; telemetry locked behind `CAP_SYS_ADMIN` | Honors `user_start_col` placement hints on AIE2 + configurable unprivileged telemetry (`allow_unpriv_telemetry=1`) |

## Measured Performance on Strix Halo (Ryzen AI Max+ 395)

Measured with `amdoss-bench --iters 1000` on **AMD Ryzen AI Max+ 395** (Radeon 8060S `1002:1586`, 40 CUs @ 2900 MHz + XDNA2 NPU `1022:17f0`, 8×6 AIE2P array, 128 GB LPDDR5X, Linux `6.17.0-14-generic`):

| Benchmark | Measured Result | Notes |
| --- | --- | --- |
| In-memory GFX11 assemble + ELF64 code object | **42.55 µs** | 1,608 B loadable `.co`, zero external tools |
| GPU synchronous dispatch (KFD AQL) | **4.51 µs** mean (p50 `4.48 µs`, p99 `4.92 µs`) | Zero syscalls on dispatch hot path |
| GPU chained async dispatch (512 kernels) | **2.15 µs / kernel** (**465,000 dispatches/s**) | Hardware AQL barrier ordering + single `wait_idle` |
| GPU synchronous dispatch (DRM PM4 CS) | **15.28 µs** mean | Cached persistent DRM context + mapped IB |
| GPU SDMA 64 MiB linear copy (batched IB) | **73.98 GB/s** (`0.91 ms`) | Multi-packet single IB |
| NPU 16 MiB DMA passthrough (1 column) | **8.66 GB/s** (`1.94 ms`) | Zero-copy GPU↔NPU DMA-BUF |
| NPU 8-column bf16 GEMM (`512³`) | **1.41 TFLOPS** (`190.03 µs`) | Built entirely from in-repo AIE2P toolchain |

## Architecture

```text
+-----------------------------------------------------------------------------+
|  Applications & CLIs: amdoss-smi | amdoss-bench | amdoss-npu-run | Python   |
+-----------------------------------------------------------------------------+
|  Unified Heterogeneous Runtime (libamdoss_hetero)                           |
|  Zero-copy DMA-BUF buffers (CPU/GPU/NPU) + concurrent async orchestration   |
+----------------------------------+------------------------------------------+
|  GPU & KFD Runtime               |  XDNA NPU Runtime                        |
|  - libamdoss_gpu (DRM + PM4/SDMA)|  - libamdoss_npu (AMDXDNA EXEC_CMD,      |
|  - libamdoss_kfd (AQL/SDMA user  |    ERT_CMD_CHAIN, DDR patcher, telemetry)|
|    queues, signals, multi-arch:  |                                          |
|    GFX11, GFX12 RDNA4, GFX9 CDNA)|                                          |
+----------------------------------+------------------------------------------+
|  Standalone Compiler Toolchains (zero LLVM / ROCm / MLIR-AIE required)      |
|  - GPU: amdoss-as (libamdoss_asm) -> AMDHSA ELF64 .co + MessagePack meta    |
|  - NPU: amdoss-npu-irgen -> amdoss-aie2p-as (--check / --schedule)          |
|         -> amdoss-npu-cdo -> amdoss-npu-pdi -> amdoss-npu-runtime/insts     |
+-----------------------------------------------------------------------------+
|  Linux Kernel UAPI / Optional Out-of-Tree Drivers (driver/)                 |
|  - Stock amdgpu + /dev/kfd + amdxdna (or upgraded driver/amdxdna module)    |
+-----------------------------------------------------------------------------+
```

See [docs/architecture.md](docs/architecture.md) for module boundaries and [docs/kernel-toolchain.md](docs/kernel-toolchain.md) for the complete GPU and NPU compiler pipeline.

## Quick Start

### Build and Test

```sh
# Release build (static)
cmake --preset release
cmake --build --preset release -j$(nproc)
ctest --test-dir build --output-on-failure -j4
```

Tests that require live GPU or NPU hardware return CTest's skip code (`77`) when the device is absent, so the offline compiler, ABI, and driver-logic suite builds and passes on any Linux host without AMD hardware. Hardware tests require access to `/dev/dri/renderD*`, `/dev/kfd`, and `/dev/accel/accel*` (typically membership in the `render` group).

Additional CMake presets in [CMakePresets.json](CMakePresets.json):
- `shared` — builds shared libraries (`libamdoss_*.so`) for Python bindings and dynamic linking
- `debug` — unoptimized debug symbols
- `asan` — AddressSanitizer + UndefinedBehaviorSanitizer

### Unified Telemetry & Benchmarks

```sh
# Inspect GPU + NPU identity, clocks, sensors, memory, and live AIE column map
./build/amdoss-smi
./build/amdoss-smi --json

# Run GPU AQL/PM4/SDMA and zero-copy NPU benchmarks
./build/amdoss-bench --iters 1000 --fixtures build/fixtures
```

### Zero-Copy Heterogeneous GPU + NPU in C

```c
#include <amdoss/hetero.h>

amdoss_hetero *ctx = NULL;
amdoss_hetero_open(&ctx, NULL, NULL, AMDOSS_HETERO_REQUIRE_BOTH);

// One zero-copy buffer addressable by CPU, GPU shaders, and NPU AIE2P cores
amdoss_hetero_buffer *in = NULL, *out = NULL;
amdoss_hetero_buffer_alloc(ctx, 4096, AMDOSS_HETERO_BUF_SHARED, &in);
amdoss_hetero_buffer_alloc(ctx, 4096, AMDOSS_HETERO_BUF_SHARED, &out);

// Launch NPU program asynchronously while overlapping GPU AQL kernels
uint64_t npu_seq = 0;
amdoss_hetero_buffer *bufs[] = { in, out };
amdoss_hetero_npu_submit(ctx, prog, bufs, 2, &npu_seq);
amdoss_gpu_launch_kernel_async(amdoss_hetero_gpu(ctx), gpu_co, &gpu_kern, 1);

amdoss_hetero_npu_wait(ctx, prog, npu_seq, 10000);
amdoss_gpu_wait_idle(amdoss_hetero_gpu(ctx), 10000);
```

See [tests/hetero_pipeline.c](tests/hetero_pipeline.c) for the complete zero-copy GPU → NPU → GPU + concurrent execution test.

### Python Bindings (Zero Dependencies)

```sh
cmake --preset shared && cmake --build --preset shared -j$(nproc)
PYTHONPATH=python AMDOSS_LIB_DIR=$PWD/build-shared python3 -c "
import amdoss
co = amdoss.assemble_gpu('.target gfx1151\n.kernel k\n  .vgprs 8\n  .sgprs 8\n  .kernarg_size 8\n  s_endpgm\n.end_kernel\n')
print('Assembled AMDHSA ELF64 in memory:', len(co), 'bytes')
"
```

Installable with `pip install -e python/`.

### Consuming `amdoss` from CMake or `pkg-config`

```sh
cmake --install build-shared --prefix /usr/local
```

In CMake (`find_package(amdoss REQUIRED)` also exports `amdoss_add_gpu_kernel()` and `amdoss_add_npu_kernel()`):
```cmake
find_package(amdoss REQUIRED)
target_link_libraries(my_app PRIVATE amdoss::hetero amdoss::asm)
```

Or with `pkg-config`:
```sh
cc app.c $(pkg-config --cflags --libs amdoss) -o app
```

## Standalone Kernel Toolchains

All 12 installed CLI tools build from pure C11 with zero LLVM, Clang, or MLIR-AIE dependencies:

| Tool | Purpose |
| --- | --- |
| `amdoss-as` | Assemble GFX11 `.amdoss.s` directly into loadable AMDHSA ELF64 `.co` objects |
| `amdoss-aie2p-as` | Assemble AIE2P NPU core ELFs with static hazard checking (`--check`) and automatic NOP scheduling (`--schedule`) |
| `amdoss-aie2p-objdump` | Round-trip AIE2P disassembler and binary hazard checker |
| `amdoss-npu-irgen` | Lower placed object-FIFO MLIR into physical locks, buffers, DMA BDs, and pathfinder routes |
| `amdoss-npu-cdo` | Emit AIE2P `elfs`, `init`, and `enable` CDO v2 configuration binaries |
| `amdoss-npu-pdi` | Pack CDOs into firmware-loadable PDI images |
| `amdoss-npu-runtime` / `amdoss-npu-insts` | Compile runtime DMA tasks into XAie `insts.bin` streams |
| `amdoss-npu-dump` | Decode and diff PDI/CDO images |
| `amdoss-npu-run` | Run any compiled PDI + `insts.bin` from the command line with I/O checks |
| `amdoss-smi` | Unified GPU + NPU telemetry and AIE column map (`--json` supported) |
| `amdoss-bench` | Reproducible latency and throughput benchmark suite |

## Hardware Workload Coverage

Verified end-to-end on Strix Halo (104/104 CTests passing on GCC, Clang 18, and ASan+UBSan):
- **GPU compute & DMA:** PM4 compute dispatch, zero-syscall KFD AQL sync & chained async dispatch, scratch/private memory, LDS, 2D grids, matrix-vector multiply, batched SDMA 6.0 copy & fill, KFD SDMA user queues, and multi-arch ELF64 code-object loading (GFX11, GFX12 RDNA4, GFX9 CDNA).
- **NPU compute & LLM layers:** 16 MiB DMA passthrough, int16 64³ GEMM, int8 256³ & 4096³ whole-array GEMM (Freivalds verified), bf16 whole-array & rectangular GEMM, 512³ bf16 LLM matmul, RMSNorm, Softmax, RoPE, LLaMA SwiGLU, custom from-scratch AIE2P assembly kernels (`bf16_square_add`, `matvec_bf16`, 2-core shared-memory pipeline), fused hardware `ERT_CMD_CHAIN` attention blocks (`QK^T -> Softmax -> PV`), multi-context concurrency, debug buffers, and opt-in hang recovery (`-DAMDOSS_ENABLE_HANG_RECOVERY_TEST=ON`).
- **Heterogeneous GPU + NPU:** Bidirectional zero-copy DMA-BUF sharing (`gpu-npu-dmabuf`, `gpu-npu-pipeline`, `hetero-pipeline`) and overlapped async GPU+NPU execution.

## Kernel Drivers (`driver/`)

`amdoss` userspace runs out of the box on stock mainline `amdgpu` and `amdxdna` drivers. The repository also includes two out-of-tree kernel modules:

- **`driver/amdxdna/` (`amdoss.ko`):** Out-of-tree NPU replacement driver based on upstream XRT 2.23.0 `amdxdna` (`558f164`), extended with AIE2 `user_start_col` partition-placement honoring (`aie2_ctx_runqueue.c`), configurable unprivileged read-only telemetry (`allow_unpriv_telemetry=1` in `aie2_pci.c`), and a safe module identity node (`amdoss_identity.c`). Build against running kernel headers with `bash tools/build-npu-module.sh` (see [driver/PROVENANCE.md](driver/PROVENANCE.md)).
- **`driver/amdoss_gpu/` (`amdoss_gpu.ko`):** Experimental headless GPU bring-up skeleton (PCI probe, BAR mapping, IP discovery, GMC/GFX state, DRM render node, and KFD character device with host-shimmed unit tests `drv-gpu-*`). Build with `bash tools/build-gpu-module.sh`. It does **not** yet implement full PSP/SMU/MEC/MES firmware loading or GPUVM page tables and is not intended to replace `amdgpu` on a live display GPU.

## License

- Userspace libraries, compiler toolchains, CLIs, Python bindings, tests, and `driver/amdoss_gpu/`: **MIT** ([LICENSE](LICENSE)).
- Vendored Linux kernel UAPI headers under `include/amdoss/uapi/`: **GPL-2.0 WITH Linux-syscall-note** (see [docs/vendored-uapi.md](docs/vendored-uapi.md)).
- `driver/amdxdna/` and `driver/vendor/amdxdna/`: **GPL-2.0** (matching upstream Linux `amdxdna`).
