# Getting Started

Build `kiln`, verify your AMD GPU and XDNA NPU with `kiln-smi`, and run the offline or live-hardware test suite in under two minutes — with zero ROCm, XRT, LLVM, or MLIR-AIE installation required.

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

`kiln` ships four CMake presets in [CMakePresets.json](../CMakePresets.json):

| Preset | Build directory | Output | Intended use |
| --- | --- | --- | --- |
| `release` | `build/` | Static libraries (`libkiln_*.a`) + 12 CLIs | Default optimized build and CTest suite |
| `shared` | `build-shared/` | Shared libraries (`libkiln_*.so`) + 12 CLIs | Python `ctypes` bindings and dynamic linking |
| `debug` | `build-debug/` | Unoptimized build with full debug symbols | GDB/LLDB debugging |
| `asan` | `build-asan/` | AddressSanitizer + UndefinedBehaviorSanitizer | Memory safety and UB verification |

Configure, compile, and run the test suite:

```sh
git clone https://github.com/jdziat/kiln.git
cd kiln

cmake --preset release
cmake --build --preset release -j$(nproc)
ctest --test-dir build --output-on-failure -j4
```

:::note[Offline vs. Live-Hardware Tests]
Tests that require a live AMD GPU or XDNA NPU return CTest's skip code (`77`) when the device node is absent. The compiler, ELF/PDI packer, ABI, and host-shimmed kernel-driver logic tests run and pass on any Linux machine without AMD hardware.
:::

## Verify Your Hardware

Run `kiln-smi` to inspect GPU identity, compute/SDMA IP versions, KFD GFX target, VRAM/GTT totals, live sensors, and XDNA NPU AIE array status in one command:

```sh
./build/kiln-smi
./build/kiln-smi --json
```

Run the reproducible microbenchmark suite (GFX11 assembly, KFD AQL sync and chained async dispatch, DRM PM4 CS, SDMA 6.0 copy, and NPU DMA/bf16 GEMM):

```sh
./build/kiln-bench --iters 1000 --fixtures build/fixtures
```

## Install and Consume from CMake or `pkg-config`

Install libraries, public headers, CMake package metadata, `pkg-config` file, and all 12 CLI tools:

```sh
cmake --preset shared
cmake --build --preset shared -j$(nproc)
cmake --install build-shared --prefix /usr/local
```

### CMake (`find_package`)

`find_package(kiln REQUIRED)` exports the namespaced targets `kiln::gpu`, `kiln::kfd`, `kiln::npu`, `kiln::hetero`, and `kiln::asm`, along with the `kiln_add_gpu_kernel()` and `kiln_add_npu_kernel()` CMake helpers:

```cmake
cmake_minimum_required(VERSION 3.21)
project(my_kiln_app C)

find_package(kiln REQUIRED)

add_executable(my_app main.c)
target_link_libraries(my_app PRIVATE kiln::hetero kiln::asm)
```

For in-tree embedding (such as the `KILN0` backend in `llama.cpp`), you can also consume the repository directly via `add_subdirectory()` without a prior install step.

### `pkg-config`

```sh
cc -std=c11 app.c $(pkg-config --cflags --libs kiln) -o app
```
