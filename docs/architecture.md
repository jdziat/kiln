# Architecture Overview

`kiln` is organized into eight layered pure-C11 libraries, cleanroom compiler backends (AMD GFX11/GFX12/GFX942, NVIDIA Blackwell PTX 8.8 `sm_121`/`sm_120`, and AMD AIE2P NPU), and two optional out-of-tree Linux kernel modules. Each library has minimal coupling so applications link only the layers they need.

## 1. Layered System Diagram

```text
+-----------------------------------------------------------------------------+
|  Applications & CLIs: kiln-smi | kiln-bench | kiln-npu-run | Python   |
+-----------------------------------------------------------------------------+
|  Unified Heterogeneous Runtime (libkiln_hetero)                           |
|  Zero-copy DMA-BUF buffers (CPU/GPU/NPU) + concurrent async orchestration   |
+----------------------------------+------------------------------------------+
|  GPU & KFD Runtime               |  XDNA NPU Runtime                        |
|  - libkiln_gpu (DRM, PM4/SDMA, |  - libkiln_npu (AMDXDNA EXEC_CMD,      |
|    AMDHSA ELF64 loader, AQL      |    ERT_CMD_CHAIN, DDR patcher,           |
|    graph capture & replay)       |    timeline syncobjs, telemetry)         |
|  - libkiln_kfd (AQL/SDMA user  |                                          |
|    queues, HSA signals, multi-   |                                          |
|    arch GFX9/10/11/12 scratch)   |                                          |
+----------------------------------+------------------------------------------+
|  Standalone Compiler Toolchains (zero LLVM / ROCm / MLIR-AIE required)      |
|  - GPU: kiln-as (libkiln_asm) -> AMDHSA ELF64 .co + MessagePack meta    |
|  - NPU: kiln-npu-irgen -> kiln-aie2p-as (--check / --schedule)          |
|         -> kiln-npu-cdo -> kiln-npu-pdi -> kiln-npu-runtime/insts     |
+-----------------------------------------------------------------------------+
|  Linux Kernel UAPI / Optional Out-of-Tree Drivers (driver/)                 |
|  - Stock amdgpu + /dev/kfd + amdxdna (or upgraded driver/amdxdna module)    |
+-----------------------------------------------------------------------------+
```

## 2. Userspace Runtime Libraries

| Library | CMake Target | Public Headers | Responsibilities |
| --- | --- | --- | --- |
| `libkiln_kfd` | `kiln::kfd` | `include/kiln/kfd.h` | Direct `/dev/kfd` ABI: shared per-process `/dev/kfd` fd & multi-GPU `ACQUIRE_VM`, topology-derived CWSR & multi-XCC scratch sizing (Linux 6.x & 7.x), partitioned GPUVM VA allocator, `EXT_COHERENT` HBM/VRAM + XGMI peer mapping, user-mode HSA signals, zero-syscall sync/async/batch AQL compute queues, multi-arch scratch SRD (GFX9/10/11/12), and SDMA / `SDMA_XGMI` user queues. |
| `libkiln_gpu` | `kiln::gpu` | `include/kiln/gpu.h`, `nv.h` | Multi-vendor GPU runtime: direct AMDGPU DRM/KFD (GFX11/GFX12/GFX9, SDMA 4.x/6.0/7.0, AMDHSA ELF64, `PM4_IB` graphs) AND direct NVIDIA NVRM/UVM/QMDv5 (`src/gpu_nv.c`, `src/nv_qmd.c`, `src/codeobj_nv.c` for DGX Spark GB10 `sm_121` & Blackwell RTX PRO 6000 `sm_120`, BAR0 usermode doorbells, `dependent_qmd0` QMDv5 graphs, Copy Engine DMA, UVM P2P peer mapping, zero `libcuda.so`). |
| `libkiln_coll` | `kiln::coll` | `include/kiln/coll.h` | Multi-GPU & multi-node collectives: direct AMD XGMI P2P + cross-process KFD dma-buf IPC, multi-GPU NVIDIA UVM P2P + Blackwell PTX reductions, and multi-node ConnectX-7 RDMA/RoCEv2 RC QP transport via `dlopen("libibverbs.so.1")` with TCP fallback (`kiln_coll_net_*`). |
| `libkiln_ops` | `kiln::ops` | `include/kiln/ops.h` | 78 cleanroom training, inference, QAT, and RLVR primitives implemented for both AMD Instinct CDNA3 (`gfx942`) and NVIDIA Blackwell (`sm_121a`/`sm_120a` PTX 8.8, including Tensor Core `mma.sync` and native `e2m1x2` MXFP4). |
| `libkiln_npu` | `kiln::npu` | `include/kiln/npu.h`, `npu_*.h` | Direct `/dev/accel/accel*` AMDXDNA ABI: SHMEM/DEVICE/DEVICE\_HEAP/COMMAND BOs, DMA-BUF export/import, hardware contexts, KMQ CU configuration, `ERT_START_NPU` & `ERT_CMD_CHAIN` packet builders, DDR patch resolution, timeline syncobj waits, telemetry/status queries, plus the full AIE2P compiler pipeline. |
| `libkiln_hetero` | `kiln::hetero` | `include/kiln/hetero.h` | Unified CPU + GPU + NPU abstraction: single zero-copy DMA-BUF buffer handles mapped into host, GPU VM, and NPU PASID spaces simultaneously, plus asynchronous NPU submission designed to overlap with `kiln_gpu_launch_kernel_async()`. |
| `libkiln_asm` | `kiln::asm` | `include/kiln/asm.h`, `codeobj.h` | Table-driven GFX11 (RDNA3/3.5) and GFX942 (CDNA3 / Instinct MI300X/MI325X, including MFMA & AccVGPRs) ISA assemblers and AMDHSA ELF64 + MessagePack code-object writer. |
| `libkiln_ir` | `kiln::ir` | `include/kiln/ir.h` | Cleanroom typed-SSA multi-target kernel compiler lowering `.kiln.k` and Python `@kiln.kernel` directly to GFX11 (wave32 + WMMA), GFX942 (wave64 + CDNA3 Matrix Core MFMA + AccVGPRs), and multi-column AIE2P NPU (`npu2_1col`..`npu2`) with static hazard verification. |

## 3. Kernel Dispatch and Graph Replay Fast Paths

```text
kiln_gpu_launch_kernel[_async]()
  ├─ Copy kernargs into persistent mapped kernarg ring (0 syscalls)
  ├─ If graph capture active: append pre-validated descriptor + kernarg bytes
  ├─ If /dev/kfd available (default for GFX11/GFX12/GFX9 & scratch):
  │    └─ Write 64-byte AQL packet into ring + sfence + BAR2 doorbell (0 syscalls)
  │       ├─ async: return immediately (configurable AQL barrier & acquire scope)
  │       └─ sync:  adaptive spin-yield on coherent 64-byte user signal (~4.5 us)
  └─ Fallback (GFX11 non-scratch without /dev/kfd):
       └─ Write PM4 compute preamble into persistent mapped IB + cached DRM ctx (~15 us)

kiln_gpu_graph_replay()
  └─ Copy pre-built 64-byte AQL packets pointing to persistent GPU kernarg buffer
     directly into KFD ring via kiln_kfd_dispatch_batch() with immediate
     first-packet doorbell kick + batched trailing doorbells (0 syscalls, 0 kernarg copies)
```

On repeated compute graphs such as autoregressive LLM decode (700–4,900 dispatches per token), `kiln_gpu_graph` eliminates per-launch argument packing, validation, and kernarg ring copies while letting the GPU start executing the first packet before the CPU finishes writing the rest of the batch.

## 4. Unified Memory & Zero-Copy Sharing

On unified-memory APUs such as Ryzen AI Max+ 395 (Strix Halo, 128 GB LPDDR5X):

- **`KILN_GPU_HEAP_GTT`** allocates CPU-visible, GPU-accessible system memory directly in unified RAM with zero staging copies. Host writes and logits readbacks are direct pointer accesses once synchronized.
- **`KILN_HETERO_BUF_SHARED`** allocates a GPU GTT buffer, exports a Linux DMA-BUF file descriptor via `kiln_gpu_buffer_export_dmabuf()`, and imports it into the XDNA NPU PASID address space via `kiln_npu_buffer_import_fd()`. One physical allocation is simultaneously addressable by CPU virtual pointers, GPU shaders, and NPU AIE2P DMA engines.

## 5. Standalone Compiler Toolchains

See [Kernel Toolchain](kernel-toolchain.md) for the complete ISA, directive, hazard-checking, and CMake integration reference.

- **GPU pipeline:** `.kiln.s` → `kiln-as` → `.co` (ELF64 `ET_DYN` with `.rodata` 64-byte kernel descriptors, `.text` padded with `s_code_end`, and `NT_AMDGPU_METADATA` MessagePack note).
- **NPU pipeline:** `placed.mlir` → `kiln-npu-irgen` (object-FIFO lowering + pathfinder routing + per-core `--symbols`) → `kiln-aie2p-as` (`--check` / `--schedule`) → `kiln-npu-cdo` → `kiln-npu-pdi` + `kiln-npu-runtime` → `kiln-npu-insts`.

## 6. Kernel Drivers (`driver/`)

See [Kernel Drivers](drivers.md) for full details and build instructions.

- `driver/amdxdna/`: Out-of-tree XDNA NPU driver (`kiln.ko`) built via `tools/build-npu-module.sh` against the running kernel's headers. See [PROVENANCE.md](../driver/PROVENANCE.md).
- `driver/kiln_gpu/`: Experimental headless GPU driver prototype (`kiln_gpu.ko`) with a host-shimmed unit-test harness (`driver/kiln_gpu/shim/`, `tests/drv-gpu-*.c`).
