# Architecture Overview

`amdoss` is organized into six layered pure-C11 libraries, three standalone compiler toolchains (GFX11, GFX942, and AIE2P), and two optional out-of-tree Linux kernel modules. Each library has minimal coupling so applications link only the layers they need.

## 1. Layered System Diagram

```text
+-----------------------------------------------------------------------------+
|  Applications & CLIs: amdoss-smi | amdoss-bench | amdoss-npu-run | Python   |
+-----------------------------------------------------------------------------+
|  Unified Heterogeneous Runtime (libamdoss_hetero)                           |
|  Zero-copy DMA-BUF buffers (CPU/GPU/NPU) + concurrent async orchestration   |
+----------------------------------+------------------------------------------+
|  GPU & KFD Runtime               |  XDNA NPU Runtime                        |
|  - libamdoss_gpu (DRM, PM4/SDMA, |  - libamdoss_npu (AMDXDNA EXEC_CMD,      |
|    AMDHSA ELF64 loader, AQL      |    ERT_CMD_CHAIN, DDR patcher,           |
|    graph capture & replay)       |    timeline syncobjs, telemetry)         |
|  - libamdoss_kfd (AQL/SDMA user  |                                          |
|    queues, HSA signals, multi-   |                                          |
|    arch GFX9/10/11/12 scratch)   |                                          |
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

## 2. Userspace Runtime Libraries

| Library | CMake Target | Public Headers | Responsibilities |
| --- | --- | --- | --- |
| `libamdoss_kfd` | `amdoss::kfd` | `include/amdoss/kfd.h` | Direct `/dev/kfd` ABI: shared per-process `/dev/kfd` fd & multi-GPU `ACQUIRE_VM`, topology-derived CWSR & multi-XCC scratch sizing (Linux 6.x & 7.x), partitioned GPUVM VA allocator, `EXT_COHERENT` HBM/VRAM + XGMI peer mapping, user-mode HSA signals, zero-syscall sync/async/batch AQL compute queues, multi-arch scratch SRD (GFX9/10/11/12), and SDMA / `SDMA_XGMI` user queues. |
| `libamdoss_gpu` | `amdoss::gpu` | `include/amdoss/gpu.h` | Direct AMDGPU DRM render-node ABI: multi-GPU device enumeration, coalescing VA allocator, GTT/VRAM/VRAM-device buffers, DMA-BUF export/import, persistent DRM context + batched SDMA 4.x & 6.0 copy/fill IBs, AMDHSA ELF64 loader (with ISA-major validation & unified CDNA3 AccVGPR decoding) + MessagePack metadata parser, persistent mapped kernarg ring, hybrid KFD AQL / GFX11 PM4 launching, and `amdoss_gpu_graph` capture & replay. |
| `libamdoss_npu` | `amdoss::npu` | `include/amdoss/npu.h`, `npu_*.h` | Direct `/dev/accel/accel*` AMDXDNA ABI: SHMEM/DEVICE/DEVICE\_HEAP/COMMAND BOs, DMA-BUF export/import, hardware contexts, KMQ CU configuration, `ERT_START_NPU` & `ERT_CMD_CHAIN` packet builders, DDR patch resolution, timeline syncobj waits, telemetry/status queries, plus the full AIE2P compiler pipeline. |
| `libamdoss_hetero` | `amdoss::hetero` | `include/amdoss/hetero.h` | Unified CPU + GPU + NPU abstraction: single zero-copy DMA-BUF buffer handles mapped into host, GPU VM, and NPU PASID spaces simultaneously, plus asynchronous NPU submission designed to overlap with `amdoss_gpu_launch_kernel_async()`. |
| `libamdoss_asm` | `amdoss::asm` | `include/amdoss/asm.h`, `codeobj.h` | Table-driven GFX11 (RDNA3/3.5) and GFX942 (CDNA3 / Instinct MI300X/MI325X, including MFMA & AccVGPRs) ISA assemblers and AMDHSA ELF64 + MessagePack code-object writer. |
| `libamdoss_ir` | `amdoss::ir` | `include/amdoss/ir.h` | Cleanroom typed-SSA multi-target kernel compiler lowering `.amdoss.k` and Python `@amdoss.kernel` directly to GFX11 (wave32 + WMMA), GFX942 (wave64 + CDNA3 Matrix Core MFMA + AccVGPRs), and multi-column AIE2P NPU (`npu2_1col`..`npu2`) with static hazard verification. |

## 3. Kernel Dispatch and Graph Replay Fast Paths

```text
amdoss_gpu_launch_kernel[_async]()
  ├─ Copy kernargs into persistent mapped kernarg ring (0 syscalls)
  ├─ If graph capture active: append pre-validated descriptor + kernarg bytes
  ├─ If /dev/kfd available (default for GFX11/GFX12/GFX9 & scratch):
  │    └─ Write 64-byte AQL packet into ring + sfence + BAR2 doorbell (0 syscalls)
  │       ├─ async: return immediately (configurable AQL barrier & acquire scope)
  │       └─ sync:  adaptive spin-yield on coherent 64-byte user signal (~4.5 us)
  └─ Fallback (GFX11 non-scratch without /dev/kfd):
       └─ Write PM4 compute preamble into persistent mapped IB + cached DRM ctx (~15 us)

amdoss_gpu_graph_replay()
  └─ Copy pre-built 64-byte AQL packets pointing to persistent GPU kernarg buffer
     directly into KFD ring via amdoss_kfd_dispatch_batch() with immediate
     first-packet doorbell kick + batched trailing doorbells (0 syscalls, 0 kernarg copies)
```

On repeated compute graphs such as autoregressive LLM decode (700–4,900 dispatches per token), `amdoss_gpu_graph` eliminates per-launch argument packing, validation, and kernarg ring copies while letting the GPU start executing the first packet before the CPU finishes writing the rest of the batch.

## 4. Unified Memory & Zero-Copy Sharing

On unified-memory APUs such as Ryzen AI Max+ 395 (Strix Halo, 128 GB LPDDR5X):

- **`AMDOSS_GPU_HEAP_GTT`** allocates CPU-visible, GPU-accessible system memory directly in unified RAM with zero staging copies. Host writes and logits readbacks are direct pointer accesses once synchronized.
- **`AMDOSS_HETERO_BUF_SHARED`** allocates a GPU GTT buffer, exports a Linux DMA-BUF file descriptor via `amdoss_gpu_buffer_export_dmabuf()`, and imports it into the XDNA NPU PASID address space via `amdoss_npu_buffer_import_fd()`. One physical allocation is simultaneously addressable by CPU virtual pointers, GPU shaders, and NPU AIE2P DMA engines.

## 5. Standalone Compiler Toolchains

See [Kernel Toolchain](kernel-toolchain.md) for the complete ISA, directive, hazard-checking, and CMake integration reference.

- **GPU pipeline:** `.amdoss.s` → `amdoss-as` → `.co` (ELF64 `ET_DYN` with `.rodata` 64-byte kernel descriptors, `.text` padded with `s_code_end`, and `NT_AMDGPU_METADATA` MessagePack note).
- **NPU pipeline:** `placed.mlir` → `amdoss-npu-irgen` (object-FIFO lowering + pathfinder routing + per-core `--symbols`) → `amdoss-aie2p-as` (`--check` / `--schedule`) → `amdoss-npu-cdo` → `amdoss-npu-pdi` + `amdoss-npu-runtime` → `amdoss-npu-insts`.

## 6. Kernel Drivers (`driver/`)

See [Kernel Drivers](drivers.md) for full details and build instructions.

- `driver/amdxdna/`: Out-of-tree XDNA NPU driver (`amdoss.ko`) built via `tools/build-npu-module.sh` against the running kernel's headers. See [PROVENANCE.md](../driver/PROVENANCE.md).
- `driver/amdoss_gpu/`: Experimental headless GPU driver prototype (`amdoss_gpu.ko`) with a host-shimmed unit-test harness (`driver/amdoss_gpu/shim/`, `tests/drv-gpu-*.c`).
