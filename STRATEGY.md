# Strategy

_Last updated: 2026-12-19_

## Problem
Writing custom AMD GPU (RDNA3.5 GFX11 & Instinct CDNA3 GFX942) and XDNA2 NPU (AIE2P) kernels on Linux currently forces teams to choose between two bad options: pull 10–15 GB of fragile, distro-locked ROCm + XRT + LLVM + MLIR-AIE stacks with 0.5–2 s compile times, or hand-write raw ISA assembly by hand for every kernel.

## Approach
Build a cohesive, zero-dependency pure-C11 stack (~2–3 MB total) that owns the complete path from structured kernel source to Linux hardware doorbells. On top of `libamdoss_gpu`, `libamdoss_kfd`, `libamdoss_npu`, `libamdoss_hetero`, and the in-repo GFX11 + GFX942 + AIE2P assemblers, add a cleanroom typed SSA IR and kernel compiler (`libamdoss_ir`, `amdoss-cc`, and Python `@amdoss.kernel`) that explicitly distinguishes scalar (`uniform`) from lane (`lane`) values, enforces structured control flow, and targets GFX11 GPUs, Instinct CDNA3 (`gfx942`) GPUs, and AIE2P NPUs in sub-millisecond compile times with zero LLVM, ROCm, XRT, or MLIR-AIE dependencies.

## Users
- **Primary:** Systems, inference-engine, and ML compiler engineers targeting AMD RDNA3/3.5 APUs (Strix Halo), AMD Instinct CDNA3 data-center GPUs (MI300X/MI325X), and XDNA2 NPUs who need fast JIT compilation, predictable register/occupancy control, and zero vendor SDK bloat.
- **Secondary:** Embedded/containerized Linux developers and researchers needing portable GPU + NPU compute and telemetry across mainline Linux 6.x/7.x kernels.

## Success Metrics
- **Compile speed:** `< 1 ms` end-to-end compile from kernel DSL to loadable GFX11 `.co` ELF64 (`amdoss-cc` / `libamdoss_ir`).
- **GPU code quality on Strix Halo (`gfx1151`):** Compiled `vadd`, `matvec`, `rmsnorm`, `softmax`, and `wmma` kernels match CPU references bit-for-bit/within FP tolerances and stay within `<= 15%` of hand-written `.amdoss.s` performance (and `0` static GFX11 hazard errors).
- **NPU end-to-end compilation on Strix Halo (`XDNA2`):** Same IR lowers to hazard-free AIE2P VLIW bundles + placed MLIR + PDI + `insts.bin` and passes element-for-element numerical verification on `/dev/accel/accel0` for scalar int32, vector bf16, and matvec kernels.
- **Footprint & CI hygiene:** Strict C11 (`-Wall -Wextra -Wpedantic -Werror`), zero external runtime dependencies, 100% pass across `gcc-release`, `clang-release`, `gcc-shared`, `gcc-asan-ubsan`, and `nitpick deep-review`.

## Active Tracks
- **Layer 1: Cleanroom SSA IR + GFX11 Backend (`libamdoss_ir`)**: typed SSA IR (`u8`/`i8`/`u64`/`i64`/`f32x4`/`u32x4`/`f32x8`/`f16x16`), structured EXEC masking, SGPR/VGPR 1/2/4/8-reg tuple allocator, FIFO `vmcnt(N)` scoreboard, 64-bit VADDR, `dot2`/`dot4`/f16+bf16 WMMA, static hazard checker, and in-memory ELF64 assembly _(status: implemented and validated on Strix Halo)_
- **Layer 2: Kernel DSL (`amdoss-cc`), CMake (`amdoss_compile_kernel`), & Python `@amdoss.kernel`**: cleanroom textual `.amdoss.k` compiler CLI (`unroll(N)`, `columns(N)`), CMake macro, and zero-dependency Python stdlib-AST JIT with `shared()` LDS, closure constants, CO caching, async/graph replay _(status: implemented and validated on Strix Halo)_
- **Layer 3: Multi-Column AIE2P NPU Backend (`libamdoss_ir` NPU target)**: 1/2/4/8-column placed MLIR (`npu2_1col`..`npu2`), software-pipelined unroll-by-2 VLIW `matvec_bf16`, per-column zero-hazard verification via `amdoss_aie2p_check`, and multi-core PDI + `insts.bin` emission _(status: implemented and validated on Strix Halo)_
- **Layer 4: AMD Instinct CDNA3 (`gfx942`) & Multi-GPU XGMI Stack**: cleanroom GFX942 table-driven assembler (`src/asm_gfx9.c`), CDNA3 ELF64/AccVGPR descriptor writer, wave64 IR compiler with Matrix Core MFMA (`f16`/`bf16`), CDNA3 static hazard checker (MFMA/DLOP/VALUTrans), SDMA 4.4.2, and multi-GPU XGMI P2P + cross-GPU compute _(status: implemented and validated live on 2× AMD Instinct MI325X)_

## Non-Goals
- Full ISO C, C++, OpenCL, or HIP/CUDA source compatibility.
- Arbitrary unstructured `goto` CFGs, recursion, function pointers, or general pointer-alias analysis.
- Replacing LLVM for general-purpose CPU compilation or graphics shader pipelines (MIMG/export/SDWA).
