# Getting Started

Build `amdoss`, verify your AMD GPU and XDNA NPU with `amdoss-smi`, and run the offline or live-hardware test suite in under two minutes — with zero ROCm, XRT, LLVM, or MLIR-AIE installation required.

## Prerequisites

- **OS:** Linux (x86\_64 or aarch64), kernel 6.x or 7.x
- **Compiler:** C11 compiler (`gcc` 11+ or `clang` 16+)
- **Build system:** `cmake` 3.21+, `ninja` (or `make`), `pkg-config`
- **Libraries:** `libdrm-dev` / `libdrm-amdgpu` (for AMDGPU DRM render-node queries and BO management)
- **Hardware access (optional):** read/write access to `/dev/dri/renderD*`, `/dev/kfd`, and `/dev/accel/accel*` for live GPU and NPU tests

On Debian/Ubuntu:

```sh
sudo apt-get update
sudo apt-get install -y build-essential cmake ninja-build pkg-config libdrm-dev
```

Ensure your user belongs to the `render` (and `video` if required by your distro) group so render nodes and `/dev/kfd` can be opened without `sudo`:

```sh
sudo usermod -aG render,video "$USER"
```

## Build from Source

`amdoss` ships four CMake presets in [CMakePresets.json](../CMakePresets.json):

| Preset | Build directory | Output | Intended use |
| --- | --- | --- | --- |
| `release` | `build/` | Static libraries (`libamdoss_*.a`) + 12 CLIs | Default optimized build and CTest suite |
| `shared` | `build-shared/` | Shared libraries (`libamdoss_*.so`) + 12 CLIs | Python `ctypes` bindings and dynamic linking |
| `debug` | `build-debug/` | Unoptimized build with full debug symbols | GDB/LLDB debugging |
| `asan` | `build-asan/` | AddressSanitizer + UndefinedBehaviorSanitizer | Memory safety and UB verification |

Configure, compile, and run the test suite:

```sh
git clone https://github.com/jdziat/amd-gpu-npu-oss.git
cd amd-gpu-npu-oss

cmake --preset release
cmake --build --preset release -j$(nproc)
ctest --test-dir build --output-on-failure -j4
```

:::note[Offline vs. Live-Hardware Tests]
Tests that require a live AMD GPU or XDNA NPU return CTest's skip code (`77`) when the device node is absent. The compiler, ELF/PDI packer, ABI, and host-shimmed kernel-driver logic tests run and pass on any Linux machine without AMD hardware.
:::

## Verify Your Hardware

Run `amdoss-smi` to inspect GPU identity, compute/SDMA IP versions, KFD GFX target, VRAM/GTT totals, live sensors, and XDNA NPU AIE array status in one command:

```sh
./build/amdoss-smi
./build/amdoss-smi --json
```

Run the reproducible microbenchmark suite (GFX11 assembly, KFD AQL sync and chained async dispatch, DRM PM4 CS, SDMA 6.0 copy, and NPU DMA/bf16 GEMM):

```sh
./build/amdoss-bench --iters 1000 --fixtures build/fixtures
```

## Install and Consume from CMake or `pkg-config`

Install libraries, public headers, CMake package metadata, `pkg-config` file, and all 12 CLI tools:

```sh
cmake --preset shared
cmake --build --preset shared -j$(nproc)
cmake --install build-shared --prefix /usr/local
```

### CMake (`find_package`)

`find_package(amdoss REQUIRED)` exports the namespaced targets `amdoss::gpu`, `amdoss::kfd`, `amdoss::npu`, `amdoss::hetero`, and `amdoss::asm`, along with the `amdoss_add_gpu_kernel()` and `amdoss_add_npu_kernel()` CMake helpers:

```cmake
cmake_minimum_required(VERSION 3.21)
project(my_amdoss_app C)

find_package(amdoss REQUIRED)

add_executable(my_app main.c)
target_link_libraries(my_app PRIVATE amdoss::hetero amdoss::asm)
```

For in-tree embedding (such as the `AMDOSS0` backend in `llama.cpp`), you can also consume the repository directly via `add_subdirectory()` without a prior install step.

### `pkg-config`

```sh
cc -std=c11 app.c $(pkg-config --cflags --libs amdoss) -o app
```

## Next Steps

- Read [Architecture Overview](architecture.md) to see how the DRM, KFD AQL, AMDXDNA, and compiler layers fit together.
- Dive into [Runtime & Graph API](runtime-api.md) for C11 examples covering async AQL dispatch, `amdoss_gpu_graph` replay, and zero-copy GPU+NPU pipelines.
- Explore [Kernel Toolchain](kernel-toolchain.md) to write and assemble custom GFX11 GPU and AIE2P NPU kernels with zero external compilers.
- Check [Python Bindings](python-bindings.md) to call `amdoss` directly from Python with zero third-party packages.
