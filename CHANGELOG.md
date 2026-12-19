# Changelog

All notable changes to `amdoss` are documented in this file.

## [Unreleased]

### Added
- **Cleanroom multi-target kernel compiler (`libamdoss_ir`, `amdoss-cc`, `@amdoss.kernel`):** Pure-C11 typed-SSA IR (`include/amdoss/ir.h`), SSA optimizer (`src/ir_opt.c`), GFX11 GPU backend + static GFX11 hazard checker (`src/ir_gfx11.c`, `src/ir_gfx11_hazard.c`), `.amdoss.k` DSL parser (`src/ir_parse.c`), `amdoss-cc` CLI (`tools/amdoss_cc.c`), zero-dependency Python `@amdoss.kernel` JIT + `Hetero.run_gpu()` (`python/amdoss/kernel.py`, `python/amdoss/__init__.py`), and AIE2P NPU backend (`src/ir_aie2p.c`) lowering statically shaped kernels to placed MLIR, VLIW-bundled hazard-free AIE2P assembly, and in-memory PDI + `insts.bin`. Validated live on Strix Halo GFX1151 GPU (`vadd`, `matvec` at `1.13x` of hand-written assembly, `rmsnorm`, `softmax`, `wmma_f32_16x16x16`, divergent CF + `break`/`continue`, `bf16` RNE, 2D workgroups, differential PRNG) and XDNA2 AIE2P NPU (`i32` `x*x+7`, 32-lane `bf16` `x*x+x`, `bf16` `256x64` matvec).
- **AQL graph capture and replay (`amdoss_gpu_graph`):** Capture repeated GPU kernel sequences into a persistent kernarg buffer and replay via `amdoss_kfd_dispatch_batch()` with immediate first-packet doorbell kick and zero syscalls (`tests/gpu_graph.c`).
- **Documentation site:** Added Astro + Starlight GitHub Pages site (`website/`), API/CLI/Python/benchmark/driver guides, and GitHub community templates.

### Fixed
- **GPU JIT VA / SQC I-cache aliasing (`src/gpu.c`):** Switched `gpu_va_alloc` to a next-fit cursor so back-to-back JIT `amdoss_gpu_code_object_load`/`free` cycles never reuse a recently executed VA with stale GFX11 SQC instruction cache lines.
- **Python ctypes `_CoDiag.text` ABI mismatch (`python/amdoss/__init__.py`):** Fixed `_CoDiag.text` from 128 bytes to 96 bytes matching `include/amdoss/codeobj.h`, exposed byte-oriented `HeteroBuffer.view` for `.cast(...)`, and replaced `libc.free()` with `amdoss_ir_free()`.
- **ASan/LeakSanitizer skip paths:** Freed pre-allocated test buffers on early hardware-skip (`exit 77`) and file-read error paths across `tests/npu_{rmsnorm,softmax}.c` and `tests/gpu_{kernel,multi_kernel,matvec}.c`.

## [0.2.0] - 2026-12-16

### Added
- **Unified heterogeneous runtime (`amdoss_hetero`):** Single C API ([include/amdoss/hetero.h](include/amdoss/hetero.h)) providing zero-copy DMA-BUF buffers shared across CPU, AMD GPU, and XDNA NPU plus concurrent GPU+NPU execution (`hetero-pipeline` CTest).
- **Zero-syscall async GPU execution:** `amdoss_kfd_signal_*`, `amdoss_kfd_dispatch_async`, `amdoss_kfd_queue_wait_idle`, `amdoss_gpu_launch_kernel_async`, and `amdoss_gpu_wait_idle` backed by persistent KFD AQL queues and a mapped kernarg ring (~2.15 us/kernel chained async, ~4.5 us sync on Strix Halo).
- **Multi-architecture GPU code-object support:** Added GFX12 (RDNA4 `gfx1200`/`gfx1201`), GFX11.5 (`gfx1152`/`gfx1153`), and GFX9 (CDNA `gfx908`/`gfx90a`/`gfx942`/`gfx950`) target recognition and scratch SRD configuration over KFD AQL, plus `AMDOSS_GPU_HEAP_VRAM_DEVICE` for discrete GPUs.
- **`amdoss-smi` CLI:** Unified GPU + XDNA NPU telemetry and AIE column-map tool with `--json` output.
- **`amdoss-bench` CLI:** Reproducible latency and throughput benchmark suite covering in-memory GFX11 assembly, AQL/PM4 dispatch, batched SDMA, and zero-copy NPU GEMM/DMA.
- **Automatic AIE2P pipeline hazard scheduling (`amdoss-aie2p-as --schedule`):** Automatically inserts NOP bundles to resolve straight-line RAW/WAW register hazards.
- **Zero-dependency Python bindings (`python/amdoss`):** `ctypes` wrapper exposing `assemble_gpu()` and `Hetero` zero-copy GPU+NPU buffers.
- **NPU kernel driver (`driver/amdxdna`) upgrades:** Honored `user_start_col` placement hints on AIE2 runqueues (`aie2_ctx_runqueue.c`) and added configurable unprivileged read-only telemetry (`allow_unpriv_telemetry=1` in `aie2_pci.c`).
- **Packaging & CI:** Added `CMakePresets.json` (`release`, `shared`, `debug`, `asan`), `pkg-config` (`amdoss.pc`), `.github/workflows/ci.yml`, and `CONTRIBUTING.md`.

### Fixed
- **Linux <= 6.17 KFD compatibility:** Dynamically derive CWSR and control-stack sizes from KFD topology when `cwsr_size` is absent from sysfs, fixing all KFD tests on Ubuntu 24.04 HWE / Linux 6.17 kernels.
- **KFD SDMA corruption & latency:** Moved SDMA completion fence to a separate cache line (no longer aliasing `wptr_mem`), fixed ring wraparound packet splitting, added multi-chunk >4 MiB support, and replaced 1 ms `nanosleep` polling with adaptive spin-yield.
- **GPU VA leak & CS bugs:** Replaced monotonic bump VA allocators in `src/gpu.c` and `src/kfd.c` with coalescing free-list allocators; fixed relative `AMDGPU_WAIT_CS` timeout; fixed wave64 VGPR granule and 64-buffer off-by-one; batched `amdoss_gpu_copy` and `amdoss_gpu_fill` into multi-packet IBs over persistent DRM contexts.
- **Kernel driver safety (`driver/amdoss_gpu`, `driver/amdxdna`):** Wired GFX init, KFD chrdev bind/unbind, `.mmap`, and memory reset into probe/remove; fixed `MAP_MEMORY_TO_GPU` handle lookup, per-client queue isolation, IOMMU `dma_mmap_coherent`, `AMDGPU_INFO_VRAM_GTT` struct layout, and removed VFS sysfs read inside `amdoss_identity.c`.

## [0.1.0] - 2026-10-16

### Added
- Initial pure-C11 AMDGPU DRM/KFD and AMDXDNA userspace libraries, standalone GFX11 and AIE2P kernel toolchains, zero-copy DMA-BUF interop, and out-of-tree kernel module scaffolding.
