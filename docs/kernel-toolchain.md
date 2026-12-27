# Kernel Toolchain

`kiln` builds and loads AMD GFX11/GFX12 (RDNA3/3.5/4), AMD Instinct CDNA3 (`gfx942`), NVIDIA Blackwell (`sm_121`/`sm_121a`/`sm_120` via PTX 8.8), and AIE2P NPU programs without `clang`, `ld.lld`, `nvcc`, LLVM-AIE, MLIR-AIE, CUDA Toolkit, or any ROCm/XRT component.

## 0. Built-in Kernel Compiler (`libkiln_ir`, `kiln-cc`)

Built directly on top of `libkiln_asm` and `libkiln_npu`, `libkiln_ir` (`include/kiln/ir.h`) provides a pure-C11 typed-SSA kernel compiler with four layers:

| Layer | Files | Responsibility |
| --- | --- | --- |
| Layer 1: SSA IR + GFX11 Backend | `src/ir.c`, `src/ir_opt.c`, `src/ir_gfx11.c`, `src/ir_gfx11_hazard.c` | Typed SSA IR (`u8`/`i8`/`u64`/`f32x4`/`u32x4`/`f32x8`/`f16x16`, `uniform`/`lane` scopes), constant folding/FMA fusion/CSE/DCE, structured EXEC-mask CF (`if/else`, `for`/`while`, `break`/`continue`), 1/2/4/8-reg tuple allocator, FIFO `vmcnt(N)` scoreboard, 64-bit VADDR, 128-bit `load4`/`store4`, `dot2`/`dot4`, 2D/3D-safe wave reductions, `v_wmma_f32_16x16x16_{f16,bf16}`, and self-checking static GFX11 hazard verifier |
| Layer 1b: CDNA3 (`gfx942`) Wave64 Backend | `src/ir_gfx9.c`, `src/ir_gfx9_hazard.c` | Wave64 structured 64-bit EXEC CF, unified ArchVGPR + AccVGPR allocators, packed-`v0` 2D/3D workitem IDs, 64-bit VADDR, 128-bit `load4`/`store4`, `v_dot4_i32_i8`/`v_dot2_f32_f16`, 6-stage `ds_bpermute_b32` wave64 reductions, CDNA3 Matrix Core `v_mfma_f32_16x16x16_{f16,bf16_1k}` with direct AccVGPR global stores, and static CDNA3 hazard checker (MFMA, DLOP `s_nop 2`, `VALUTransUseHazard` `s_nop 0`, `VALU→SGPR→MEM`, `vmcnt`/`lgkmcnt`) |
| Layer 1c: NVIDIA Blackwell PTX 8.8 Backend | `src/ir_ptx.c`, `src/ir_ptx_validate.c` | Cleanroom lowering to PTX 8.8 (`sm_121`/`sm_121a` DGX Spark, `sm_120`/`sm_120a` RTX PRO 6000, `sm_90`/`sm_89`/`sm_80`) with shared memory, `shfl.sync.bfly` warp reductions, `dot2`/`dot4`, 128-bit `vec4`, 16×16×16 Tensor Core WMMA (`2× mma.sync.aligned.m16n8k16`), and offline static PTX validation (headers, balanced blocks, barrier divergence, `sm_120a`/`sm_121a` FP4 gating) |
| Layer 2: `.kiln.k` DSL + CLI + Python JIT | `src/ir_parse.c`, `tools/kiln_cc.c`, `cmake/kilnKernel.cmake`, `python/kiln/kernel.py` | Cleanroom kernel DSL (`unroll(N)`, `columns(N)`, `kiln-cc`), `kiln_compile_kernel()` CMake macro (GFX11, GFX942, and AIE2P), and zero-dependency stdlib-`ast` `@kiln.kernel` Python decorator (`shared()` LDS, closure constants, CO caching, async/graph replay) |
| Layer 3: AIE2P NPU Backend | `src/ir_aie2p.c` | Auto-generates 1/2/4/8-column placed `aie.device(npu2_1col|npu2_2col|npu2_4col|npu2)` MLIR with sharded DMA BDs, software-pipelined unroll-by-2 VLIW `matvec_bf16` (11.5 cyc/col, `0` hazards on every column via `kiln_aie2p_check()`), and multi-core PDI + `insts.bin` |

### Example `.kiln.k` Kernels

```c
// GFX11 GPU kernel: compiled in ~0.2 ms with 0 static hazards
kernel matvec(global const f32* a, global const f32* x, global f32* y,
              uniform u32 cols, uniform u32 rows) workgroup(64) {
  lane u32 row = workgroup_id.x * 64u + lane_id.x;
  if (row < rows) {
    lane f32 acc = 0.0f;
    lane u32 base = row * cols;
    for (uniform u32 k = 0u; k < cols; k += 1u) {
      acc += a[base + k] * x[k];
    }
    y[row] = acc;
  }
}

// AIE2P NPU 8-column kernel: compiles directly to multi-core PDI + insts.bin in memory
kernel npu_mv_8c(global const bf16* x[64 : tile 64 : depth 1],
                 global const bf16* w[131072 : tile 2048 : depth 2],
                 global bf16* y[2048 : tile 32 : depth 2]) columns(8) {
  npu_matvec_bf16(w, x, y, 2048, 64);
}
```

### Static Verification Guarantees

- **Divergent synchronization safety:** `barrier()` (including after a divergent `break` inside a uniform loop) and `wmma_f32_16x16x16[_bf16]()` inside divergent control flow are rejected statically during IR verification.
- **GFX11 hazard self-check:** Every emitted GFX11 assembly module is verified by `kiln_gfx11_check_hazards()` before assembly (FIFO `vmcnt(N)`, `lgkmcnt`, `vscnt` before `s_barrier`, `depctr_va_sdst(0)` including 2-destination carry ops, WMMA register overlap, and `.vgprs`/`.sgprs` bounds).
- **AIE2P resource & pipeline safety:** Enforces single-tile DMA limits (`<= 2` input and `<= 2` output FIFOs), `<= 63 KiB` tile RAM per column, 4-byte shard and 64-byte `bf16` tile alignment, verified register classes, and `0` pipeline hazards on every column via `kiln_aie2p_check()`.

## 1. GPU Toolchain (`libkiln_asm`, `kiln-as`)

| Component | Files | Responsibility |
| --- | --- | --- |
| Assembler | `include/kiln/asm.h`, `src/asm.c`, `src/asm_gfx9.c` | Encode GFX11 & GFX942 (CDNA3) instructions and resolve labels |
| Code-object writer | `include/kiln/codeobj.h`, `src/codeobj.c` | Wrap assembled code in a loadable AMDHSA ELF64 image (GFX11 & CDNA3 AccVGPR descriptors) |
| CLI | `tools/kiln_as.c` (`kiln-as`) | Assemble `.kiln.s` source into a `.co` code object |

`kiln_gpu_code_object_load()` reads what the writer emits: 64-byte kernel descriptors in `.rodata`, `NAME` and `NAME.kd` symbols, and an `NT_AMDGPU_METADATA` MessagePack note.

```c
int kiln_asm_encode(const char *text, uint32_t words[3]);
int kiln_asm_assemble(const char *text, unsigned char *out, size_t out_size);
int kiln_co_assemble_source(const char *source, unsigned char **out_image,
                              size_t *out_size, struct kiln_co_diag *diag);
```

### GFX11 Source Format & Directives

A source file starts with `.target`, followed by one or more `.kernel` blocks (comments start with `;` or `//`; labels end with `:`):

```asm
.target gfx1151

.kernel vadd
  .workgroup_id x
  .vgprs 6
  .sgprs 10
  .kernarg_size 28
  .max_workgroup_size 256
  .arg global_buffer 0 8 const
  .arg global_buffer 8 8 const
  .arg global_buffer 16 8
  .arg by_value 24 4

  s_load_b32 s3, s[0:1], 0x18
  ...
  s_endpgm
.end_kernel
```

| Directive | Meaning |
| --- | --- |
| `.target NAME` | ELF machine ID (`gfx1100`..`gfx1151`, `gfx908`, `gfx90a`, `gfx942`, `gfx950`) |
| `.kernel NAME` ... `.end_kernel` | Kernel block (`NAME` must be a C identifier) |
| `.workgroup_id x y z` | Workgroup-ID user SGPRs consumed by the kernel |
| `.workitem_id_dims N` | Workitem-ID VGPR dimensions (`0..3`) |
| `.wave32` / `.wave64` | Wavefront size (`wave32` default on GFX11, `wave64` default on GFX9) |
| `.dispatch_ptr`, `.queue_ptr`, `.dispatch_id` | Extra user SGPR pairs |
| `.vgprs N` / `.accvgprs N` / `.sgprs N` | Register counts (`vgprs` `1..256`; CDNA3 `accvgprs` `0..256`; total SGPRs including user SGPRs) |
| `.lds N` / `.scratch N` | Group (LDS, max 65,536 B) and private segment sizes in bytes |
| `.kernarg_size N` | Kernarg segment size in bytes |
| `.max_workgroup_size N` | `.max_flat_workgroup_size` metadata limit (max `1024`) |
| `.arg KIND OFFSET SIZE [const]` | Kernarg entry (`global_buffer`, `local_buffer`, or `by_value`) |

Before emitting bytes, the writer verifies that no instruction references a VGPR/SGPR beyond `.vgprs`/`.sgprs` and rejects out-of-range `.lds` or `.max_workgroup_size` with the offending source line.

### Supported GFX11 Encodings & Invariants

`src/asm.c` is table-driven (`src/asm_tables.h`, `src/asm_mod_tables.h`, `src/asm_mem_tables.h`, generated once from `llvm-mc` and committed so builds need no LLVM):

- **Encodings:** SOP1, SOP2, SOPC, SOPK, SOPP, VOP1, VOP2, VOPC, VOP3, VOP3P, DPP (`_dpp` optional, `quad_perm`, `row_*`, `bound_ctrl`, `fi`), WMMA, SMEM, FLAT/GLOBAL/SCRATCH, MUBUF, and DS.
- **Modifiers:** Memory (`glc`, `slc`, `dlc`, `gds`, `offen`, `idxen`, `offset*`) and VALU (`clamp`, `mul:2/4`, `div:2`, `op_sel*`, `neg_lo/hi`, `-x`, `|x|`). Unsupported modifiers on an instruction are errors; nothing is silently dropped.
- **Error codes:** Unknown mnemonics return `-ENOSYS`, bad operands return `-EINVAL`, and out-of-range SOPP branch displacements return `-ERANGE`.
- **Coverage:** Verified byte-for-byte against `llvm-mc` across 6,035 ALU/memory/modifier encodings (`tests/asm_corpus.h`) and 579 DPP encodings (`tests/dpp_corpus.h`). SDWA, export, MIMG, and LDS-direct are rejected.
- **Code-object invariants:**
  - `.text` padding uses `s_code_end` (`0xBF9F0000`), never zero bytes, so 64-byte descriptor scans never see phantom kernels.
  - Descriptor bit 0 (private segment buffer user SGPR) is never set; scratch usage is signalled solely via `compute_pgm_rsrc2` bit 0.
  - VGPR granules are 8 in wave32 and 4 in wave64; SGPR granule is 8.

### Regenerating Derived GFX11 Tables (Maintainers Only)

Normal builds never invoke LLVM. When updating opcode tables against a newer `llvm-mc` (set `KILN_LLVM_MC` if not `llvm-mc-18`):

```sh
python3 tools/asm/gen_asm_tables.py > src/asm_tables.h
python3 tools/asm/gen_mod_tables.py > src/asm_mod_tables.h
python3 tools/asm/gen_mem_tables.py > src/asm_mem_tables.h
python3 tools/asm/gen_asm_corpus.py > tests/asm_corpus.h
python3 tools/asm/gen_dpp_corpus.py > tests/dpp_corpus.h
```

## 2. NPU Toolchain (`libkiln_npu`, `kiln-aie2p-*`, `kiln-npu-*`)

Six library-backed stages compile placed MLIR and AIE2P core assembly into a firmware-loadable PDI and runtime `insts.bin` stream:

| Stage | CLI | Input | Output |
| --- | --- | --- | --- |
| Physical design | `kiln-npu-irgen` | Placed object-FIFO MLIR | Physical MLIR (locks, buffers, BDs, routes) or `.equ` symbols |
| Core assembler | `kiln-aie2p-as` | AIE2P VLIW assembly | Core ELF (`EM_AIE`) or raw program memory |
| Array configuration | `kiln-npu-cdo` | Physical MLIR + core ELFs | `elfs.cdo`, `init.cdo`, `enable.cdo` |
| Image packer | `kiln-npu-pdi` | Three CDO binaries | Firmware-loadable `.pdi` |
| Runtime lowering | `kiln-npu-runtime` | Physical runtime DMA tasks | `npu_insts.mlir` |
| Transaction encoder | `kiln-npu-insts` | `npu_insts.mlir` (`aiex.npu.*`) | Binary XAie `insts.bin` |

```sh
kiln-npu-irgen placed.mlir input_physical.mlir
kiln-npu-irgen --symbols placed.mlir symbols.s
kiln-aie2p-as --check -o core.elf symbols.s kernel.s
kiln-npu-cdo --elfs elfs.cdo --core 0,2=core.elf \
    --init init.cdo --enable enable.cdo input_physical.mlir
kiln-npu-pdi -o kernel.pdi elfs.cdo init.cdo enable.cdo
kiln-npu-runtime input_physical.mlir npu_insts.mlir
kiln-npu-insts -o insts.bin npu_insts.mlir
```

Use `kiln-npu-cdo --elfs elfs.cdo --no-cores` for DMA-only designs with no compute cores. Use `kiln-aie2p-objdump` to disassemble any core ELF back into exact round-trip assembly, `kiln-npu-dump` to inspect PDI/CDO streams, and `kiln-npu-run` to execute images directly from the shell (see [CLI Reference](cli-reference.md)).

### AIE2P Pipeline Hazards & Scheduling

AIE2P has an exposed pipeline with no hardware interlocks. `kiln-aie2p-as` models LLVM-AIE's AIE2P itinerary latencies (e.g., 7 cycles for vector/scalar loads, 6 cycles from `vmul.f` to `vadd.f`, 5 delay-slot bundles on branches/calls, 6-cycle `call` return):

- `--check` walks straight-line paths within a 10-cycle window and fails with source file/line diagnostics on RAW/WAW hazards (enabled by default in `kiln_add_npu_kernel`; pass `NO_HAZARD_CHECK` for software-pipelined loops that deliberately read one iteration late).
- `--schedule` automatically inserts NOP bundles to resolve straight-line register hazards.
- **Return address alignment:** The bundle after a `call`'s five delay slots must lie on a 16-byte boundary (unaligned returns hang the context on silicon). The assembler aligns call returns automatically unless `.return_align 0` is specified for byte-exact transcription.

### FIFO Symbols & Neighbor Shared Memory

`kiln-npu-irgen --symbols [--tile col,row]` emits `.equ` constants for every FIFO endpoint in that core's local address map so core assembly never drifts from physical buffer/lock placement:

```asm
.equ in_fwd_buff_0, 0x78000
.equ in_fwd_buff_1, 0x7c000
.equ in_fwd_prod_lock, 0x30
.equ in_fwd_cons_lock, 0x31
.equ in_fwd_depth, 2
.equ in_fwd_bytes, 128
```

Adjacent compute tiles share data memory directly without DMAs or stream switches, mapped into each core's local view:

| Neighbor Memory Module | Local Data Base | Local Lock IDs |
| --- | --- | --- |
| South | `0x40000` | `0–15` |
| West | `0x50000` | `16–31` |
| North | `0x60000` | `32–47` |
| Own tile | `0x70000` | `48–63` |

### Built-In From-Scratch AIE2P Kernels & Scope

Reference hand-written kernels under `tests/aie2p/` demonstrate the complete pipeline end-to-end on hardware:

| Kernel Source | CTest | Demonstrates |
| --- | --- | --- |
| `vector_scalar_add3.s` | `npu-custom-kernel` | Placed MLIR → full in-repo PDI + `insts.bin` build |
| `square_plus7.s` | `npu-custom-square` | Ping/pong locks, `call` subroutine, 16-byte return alignment |
| `pipeline_stage{1,2}.s` | `npu-custom-pipeline` | Two-core shared-memory neighbor FIFO (`(0,2)` → `(0,3)`) |
| `bf16_square_add.s` | `npu-custom-bf16` | 32-lane bf16 vector ALU (`vmul.f`/`vadd.f`/`vst.conv`, `crrnd=12` round-to-even) |
| `matvec_bf16.s` | `npu-matvec-bf16` | `256×64` bf16 matrix-vector product (`vlda`, `vbcst.16`, `vmac.f`) |

**Current NPU lowering scope:** `kiln-npu-irgen` lowers static single-consumer FIFOs and one-to-one zero-offset memtile links (tile placement, broadcast, packet-switched FIFOs, and compiling C++ core bodies remain out of scope). `kiln-npu-runtime` lowers shim transfers up to 4 strided dimensions, single-BD tasks, `dma_memcpy_nd`/`dma_wait`, and raw register ops (validated byte-identical across 37 NPU2 reference designs; BD chains and zero padding are rejected).

## 3. CMake Integration

`find_package(kiln REQUIRED)` loads `kilnKernel.cmake`, exporting `kiln_compile_kernel()`, `kiln_add_gpu_kernel()`, and `kiln_add_npu_kernel()`:

```cmake
find_package(kiln REQUIRED)

# High-level cleanroom compiler (.kiln.k -> GFX11 .co or AIE2P PDI + insts)
kiln_compile_kernel(my_gpu_cc SOURCE matvec.kiln.k TARGET gfx1151)
# Outputs: ${my_gpu_cc_CODE_OBJECT}

kiln_compile_kernel(my_npu_cc
  SOURCE npu_mv.kiln.k
  TARGET aie2p
  COLUMNS 8
  HEADER my_npu_cc.h
  SYMBOL my_npu_cc)
# Outputs: ${my_npu_cc_PDI}, ${my_npu_cc_INSTS}

# Low-level assemblers (.kiln.s / AIE2P .s + placed MLIR)
kiln_add_gpu_kernel(my_gpu_kernel SOURCE kernel.s)
# Outputs: ${my_gpu_kernel_CODE_OBJECT}

kiln_add_npu_kernel(my_npu_kernel
  CORE core.s                 # or CORES 0,2=stage1.s 0,3=stage2.s, or DMA_ONLY
  PLACED placed.mlir          # or IR input_physical.mlir
  RUNTIME npu_insts.mlir      # optional; lowered from PLACED/IR if omitted
  TILE 0,2                    # optional core coordinate
  HEADER my_kernel.h          # optional generated C header embedding PDI + insts
  SYMBOL my_kernel)           # my_kernel_pdi[], my_kernel_insts[], *_SIZE
# Outputs: ${my_npu_kernel_PDI}, ${my_npu_kernel_INSTS}, ${my_npu_kernel_ELF}
```

Override tool paths with `KILN_CC`, `KILN_AS`, `KILN_AIE2P_AS`, `KILN_NPU_IRGEN`, `KILN_NPU_RUNTIME`, `KILN_NPU_CDO`, `KILN_NPU_PDI`, or `KILN_NPU_INSTS`.
