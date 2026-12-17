# Architecture Overview

`amdoss` is organized into four clean, layered components with minimal coupling so applications can link only what they need.

## 1. Userspace Runtime Libraries

| Library | CMake Target | Public Headers | Responsibilities |
| --- | --- | --- | --- |
| `libamdoss_kfd` | `amdoss::kfd` | `include/amdoss/kfd.h` | Direct `/dev/kfd` ABI: process VM binding (`ACQUIRE_VM`), topology-derived CWSR sizing (Linux 6.x & 7.x), coalescing GPUVM VA allocator, user-mode HSA signals, zero-syscall sync/async AQL compute queues, multi-arch scratch SRD (GFX9/10/11/12), and SDMA user queues. |
| `libamdoss_gpu` | `amdoss::gpu` | `include/amdoss/gpu.h` | Direct AMDGPU DRM render-node ABI: device discovery, coalescing VA allocator, GTT/VRAM/VRAM-device buffers, DMA-BUF export/import, persistent DRM context + batched SDMA 6.0 copy/fill IBs, AMDHSA ELF64 loader + MessagePack metadata parser, persistent mapped kernarg ring, and hybrid KFD AQL / GFX11 PM4 kernel launching. |
| `libamdoss_npu` | `amdoss::npu` | `include/amdoss/npu.h`, `npu_*.h` | Direct `/dev/accel/accel*` AMDXDNA ABI: SHMEM/DEVICE/DEVICE_HEAP/COMMAND BOs, DMA-BUF export/import, hardware contexts, KMQ CU configuration, `ERT_START_NPU` & `ERT_CMD_CHAIN` packet builders, DDR patch resolution, timeline syncobj waits, telemetry/status queries, plus the full AIE2P compiler pipeline. |
| `libamdoss_hetero` | `amdoss::hetero` | `include/amdoss/hetero.h` | Unified CPU + GPU + NPU abstraction: single zero-copy DMA-BUF buffer handles mapped into host, GPU VM, and NPU PASID spaces simultaneously, plus asynchronous NPU submission designed to overlap with `amdoss_gpu_launch_kernel_async()`. |
| `libamdoss_asm` | `amdoss::asm` | `include/amdoss/asm.h`, `codeobj.h` | Table-driven GFX11 ISA assembler (SOP/VOP/VOP3/VOP3P/DPP/WMMA/SMEM/FLAT/MUBUF/DS) and AMDHSA ELF64 + MessagePack code-object writer. |

## 2. Kernel Dispatch Fast Paths

```text
amdoss_gpu_launch_kernel[_async]()
  ├─ Copy kernargs into persistent mapped 256 KiB kernarg ring (0 syscalls)
  ├─ If /dev/kfd available (default for GFX11/GFX12/GFX9 & scratch):
  │    └─ Write 64-byte AQL packet into ring + sfence + BAR2 doorbell (0 syscalls)
  │       ├─ async: return immediately (optional AQL barrier bit)
  │       └─ sync:  adaptive spin-yield on coherent 64-byte user signal (~4.5 us)
  └─ Fallback (GFX11 non-scratch without /dev/kfd):
       └─ Write PM4 compute preamble into persistent mapped IB + cached DRM ctx (~15 us)
```

## 3. Standalone Compiler Toolchains

See [kernel-toolchain.md](kernel-toolchain.md) for the complete ISA, directive, hazard-checking, and CMake integration reference.

- **GPU pipeline:** `.amdoss.s` → `amdoss-as` → `.co` (ELF64 `ET_DYN` with `.rodata` 64-byte kernel descriptors, `.text` padded with `s_code_end`, and `NT_AMDGPU_METADATA` MessagePack note).
- **NPU pipeline:** `placed.mlir` → `amdoss-npu-irgen` (object-FIFO lowering + pathfinder routing + per-core `--symbols`) → `amdoss-aie2p-as` (`--check` / `--schedule`) → `amdoss-npu-cdo` → `amdoss-npu-pdi` + `amdoss-npu-runtime` → `amdoss-npu-insts`.

## 4. Kernel Drivers (`driver/`)

- `driver/amdxdna/`: Out-of-tree XDNA NPU driver (`amdoss.ko`) built via `tools/build-npu-module.sh` against the running kernel's headers. See [../driver/PROVENANCE.md](../driver/PROVENANCE.md).
- `driver/amdoss_gpu/`: Experimental headless GPU driver prototype (`amdoss_gpu.ko`) with a host-shimmed unit-test harness (`driver/amdoss_gpu/shim/`, `tests/drv-gpu-*.c`).
