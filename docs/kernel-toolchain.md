# In-repo kernel toolchain

amdoss builds and loads GPU compute kernels without clang, ld.lld, or any
ROCm component. Two libraries and one command-line tool replace the usual
`clang -x cl ... | ld.lld -shared` pipeline:

| Piece | Files | Job |
| --- | --- | --- |
| Assembler | `include/amdoss/asm.h`, `src/asm.c` | Encode GFX11 instructions and resolve labels |
| Code-object writer | `include/amdoss/codeobj.h`, `src/codeobj.c` | Wrap assembled code in a loadable AMDHSA ELF64 image |
| CLI | `tools/amdoss_as.c` (`amdoss-as`) | Assemble a `.s` file to a `.co` file |

The loader in `src/gpu.c` (`amdoss_gpu_code_object_load`) reads exactly what
the writer emits: kernel descriptors in `.rodata`, `NAME` and `NAME.kd`
symbols in the symbol table, and an `NT_AMDGPU_METADATA` note holding
MessagePack kernel metadata.

## Using it

```sh
amdoss-as [-o out.co] kernel.s      # default output is a.out
```

The C API is three entry points:

```c
int amdoss_asm_encode(const char *text, uint32_t words[3]);
int amdoss_asm_assemble(const char *text, unsigned char *out, size_t out_size);
int amdoss_co_assemble_source(const char *source, unsigned char **out_image,
                              size_t *out_size, struct amdoss_co_diag *diag);
```

`amdoss_co_build` takes an already-assembled `struct amdoss_co_kernel` array
and is what the test corpus and the CMake kernel rules use. `amdoss-as`
parses a source file and calls `amdoss_co_assemble_source`.

## Source format

A file starts with `.target`, then one or more `.kernel` blocks:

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

`.text` is accepted as a no-op directive, matching the flat assembly the
converter emits. Comments run from `;` or `//` to end of line. Labels end
with `:` and are resolved in a second pass; duplicate labels and undefined
labels are errors.

### Kernel directives

| Directive | Meaning |
| --- | --- |
| `.target NAME` | ELF machine id; one of `gfx1100`..`gfx1151` |
| `.kernel NAME` ... `.end_kernel` | One kernel; name must be a C identifier |
| `.workgroup_id x y z` | Which workgroup-id user SGPRs the kernel consumes |
| `.workitem_id_dims N` | Workitem-id VGPR dimensions (0..3) |
| `.wave32` / `.wave64` | Wavefront size; wave32 is the default |
| `.dispatch_ptr`, `.queue_ptr`, `.dispatch_id` | Extra user SGPR pairs |
| `.vgprs N` | Total VGPRs; required, 1..256 |
| `.sgprs N` | Total SGPRs, including user SGPRs |
| `.lds N` | Group (LDS) segment size in bytes |
| `.scratch N` | Private segment size in bytes |
| `.kernarg_size N` | Kernarg segment size |
| `.max_workgroup_size N` | `.max_flat_workgroup_size` in metadata |
| `.arg KIND OFFSET SIZE [const]` | One kernarg; `KIND` is `global_buffer`, `local_buffer`, or `by_value` |

The writer checks the code against these numbers before emitting anything.
A kernel that names a VGPR or SGPR past `.vgprs` or `.sgprs` is refused
with the first offending source line, because the descriptor's counts are
the whole register allocation and a wave that reaches past them corrupts
its neighbors. `.lds` above 65536 bytes and `.max_workgroup_size` above
1024 are refused for the same reason: the hardware cannot provide them.

## The assembler

`src/asm.c` is table driven. `src/asm_tables.h` maps every scalar and
vector ALU mnemonic gfx1151 decodes to its opcode, `src/asm_mod_tables.h`
records which VOP3 opcodes take `clamp`, an output modifier, `op_sel`, `-x`
and `|x|`, and `src/asm_mem_tables.h` covers the memory forms. All three are
generated from llvm-mc by `tools/asm` but are committed, so the build needs
no LLVM. `tools/asm/sweep_gfx11.py` finds the opcodes by running every value
of each ALU opcode field through llvm-mc's disassembler, so the tables list
the whole ISA rather than a hand-picked subset.

Supported encodings today:

- SOP1, SOP2, SOPC, SOPK, SOPP (scalar ALU, compares, constants, branches)
- VOP1, VOP2, VOPC, VOP3, VOP3P (vector ALU, compares, packed math)
- SMEM (`s_load_*`, `s_buffer_load_*`)
- FLAT/GLOBAL/SCRATCH (`global_load_*`, `flat_*`, `scratch_*`)
- MUBUF (`buffer_load_*`)
- DS (`ds_load_*`, `ds_store_*`, `ds_add_u32`, ...)

Operand modifiers `glc slc dlc gds offen idxen offset:N offset0:N offset1:N`
are parsed out before encoding, as are the VALU modifiers `clamp`, `mul:2`,
`mul:4`, `div:2`, `op_sel:[..]`, `op_sel_hi:[..]`, `neg_lo:[..]` and
`neg_hi:[..]`. Sources take `-x`, `|x|`, `-|x|`, `neg(x)` and `abs(x)`. A
modifier on an instruction that has no field for it is an error; it never
silently drops. `v_fma_mix*` reads `-x` and `|x|` into its `neg_lo`/`neg_hi`
fields, and WMMA takes `neg_lo`, `neg_hi`, `clamp` and `op_sel` on the
accumulator. `v_mov_b16_e32`, the one true16 instruction gfx1151 exposes,
names VGPR halves as `vN.l` and `vN.h`. The scalar control operands are
spelled as llvm-mc prints them: `hwreg(NAME[, OFFSET, SIZE])`,
`sendmsg(NAME[, OP[, STREAM]])`, `depctr_*(N)` fields for
`s_waitcnt_depctr`, and `instid0(..) | instskip(..) | instid1(..)` for
`s_delay_alu`. Older `s_andn2_*`/`s_orn2_*` spellings map
to their `s_and_not1_*`/`s_or_not1_*` names. A VALU mnemonic written
without `_e32` or `_e64`, as compilers emit it, gets the encoding llvm-mc
picks: the 32-bit form when the operands fit, otherwise VOP3. The corpus
checks every swept VALU form that way too. Unknown mnemonics return
`-ENOSYS`; bad operands return `-EINVAL`; branch displacements that do not
fit the SOPP 16-bit immediate return `-ERANGE`. Nothing is silently
skipped, because a dropped instruction would change the program.

## The code-object writer

`src/codeobj.c` emits one ELF64 `ET_DYN` image with virtual address equal to
file offset for the allocatable sections:

```text
ELF header | .note | .rodata (64-byte descriptors) | .text | .symtab | .strtab | .shstrtab | shdrs
```

Each kernel gets a 64-byte descriptor in `.rodata`, following the GFX11
`.amdhsa_kernel` layout llvm-mc produces:

- `group_segment_fixed_size`, `private_segment_fixed_size`, `kernarg_size`
- entry address, and the kernarg pointer in the code-properties word
- `compute_pgm_rsrc1`: `0x60af0000` base with the VGPR block field in bits
  `[5:0]` and the SGPR block field in bits `[9:6]`. Both are
  `ceil(count / granule) - 1`, with granule 8 for VGPRs in wave32 and 4 in
  wave64, and granule 8 for SGPRs in both modes. `.sgprs` is the total SGPR
  count, the number metadata calls `.sgpr_count`.
- `compute_pgm_rsrc2`: user-SGPR count, workgroup-id and workitem-id bits,
  and private-segment bit 0 for scratch
- code properties: kernarg segment pointer plus any requested user SGPRs, and
  `ENABLE_WAVEFRONT_SIZE32` for wave32

Two invariants are deliberate and load-bearing:

- **Padding uses `s_code_end` (0xBF9F0000), never zeros.** The loader scans
  every PROGBITS section in 64-byte strides and treats an all-zero block as a
  kernel descriptor, so zero fill between kernels creates phantom kernels.
- **Descriptor bit 0 (private segment buffer) is never set.** The launcher
  does not build that user SGPR, and scratch use is signalled through
  `rsrc2` bit 0 only.

The metadata note is a minimal MessagePack encoder producing the subset
llvm-readobj and `amdoss_gpu_code_object_load` parse.

## Tests

| Test | What it checks |
| --- | --- |
| `asm-encode` | Every corpus instruction, including the DPP forms, encodes to llvm-mc's words |
| `codeobj-toolchain` | Assembled kernels match clang's machine code, descriptors, and error paths |

`tests/codeobj.c` assembles each `tests/kernels/*.amdoss.s`, compares the
kernel's machine code byte for byte against the clang-built fixture in
`tests/fixtures`, and compares the 64-byte descriptor apart from the entry
address (our text layout is not clang's). The error cases require the
reported source line, not a broken object.

## Regenerating the derived data

The tools in `tools/asm` are developer-only; the build never runs them. They
need an LLVM install with llvm-mc for gfx1151. Set `AMDOSS_LLVM_MC` to pick
the binary (default `llvm-mc-18`, then `llvm-mc-17`, then `llvm-mc`).

```sh
cd /home/jdziat/code/amd-npu-oss

# 1. Compile the reference OpenCL kernels with clang and link them.
mkdir -p /tmp/amdoss-kernel-asm
for k in vadd pair scratch local grid2d; do
  clang-17 -x cl -cl-std=CL2.0 -target amdgcn-amd-amdhsa -mcpu=gfx1151 \
    -nogpulib -O2 -S tests/kernels/$k.cl -o /tmp/amdoss-kernel-asm/$k.s
done

# 2. Regenerate the instruction tables and the two corpora.
python3 tools/asm/gen_asm_tables.py > src/asm_tables.h
python3 tools/asm/gen_mod_tables.py > src/asm_mod_tables.h
python3 tools/asm/gen_mem_tables.py > src/asm_mem_tables.h
python3 tools/asm/gen_asm_corpus.py > tests/asm_corpus.h
python3 tools/asm/gen_dpp_corpus.py > tests/dpp_corpus.h
python3 tools/asm/gen_kernel_corpus.py /tmp/amdoss-kernel-asm > tests/asm_kernel_corpus.h

# 3. Rebuild the fixtures and re-seed the kernel sources if the instruction
#    stream changed.
python3 tools/asm/convert_clang_s.py /tmp/amdoss-kernel-asm/vadd.s > tests/kernels/vadd.amdoss.s
```

### Corpus reproducibility

The committed `tests/asm_kernel_corpus.h` and the `tests/kernels/*.amdoss.s`
sources were produced from clang-17 and llvm-mc-18 on gfx1151. They are a
snapshot of one compiler version's instruction selection, not a
reproducible-by-construction artifact: a different clang or LLVM version can
select different instructions, different SGPR/VGPR counts, or a different
scheduling. The fixtures in `tests/fixtures` are likewise one build.

Two things keep this honest:

- The committed corpora make `asm-encode` and `codeobj-toolchain` run with no
  LLVM present, so a normal build is hermetic.
- The descriptor comparison is limited to the fields the writer controls, and
  the entry address is excluded, so a rebuild at the pinned versions still
  passes.

When you bump the LLVM version, regenerate all four files above plus the
fixtures in one change and review the diff; the `.sgprs`/`.vgprs` directives
come from clang's `.sgpr_count`/`.vgpr_count` metadata, so they move with it.

## Known gaps

- **Descriptor differences.** With the SGPR block field computed from
  `.sgprs`, the writer's descriptors match clang's for the current corpus
  byte for byte except the entry address. Any new descriptor field is a diff
  to watch when regenerating.
- **Instruction coverage.** Every ALU opcode llvm-mc decodes for gfx1151 is
  in the tables, and `tests/asm_corpus.h` checks each one in the operand
  shape llvm-mc prints it, plus the modifier forms above: 6,035 encodings
  byte for byte. Forms that gfx1151 lacks (`v_lshl_add_u64`, `s_mul_u64`,
  the GFX12 VOP3P ops) do not decode on gfx1151 and so are not in the
  tables; the assembler refuses them.
- **DPP.** The data-parallel cross-lane forms are implemented for every
  VOP1, VOP2, VOPC and VOP3 opcode llvm-mc accepts a `_dpp` suffix for, on
  gfx1151, and `tests/dpp_corpus.h` checks 579 encodings byte for byte,
  including every `quad_perm`, each `row_*` select, both masks, the
  `bound_ctrl`/`fi` flags, source modifiers and all four encoding classes.
  The `_dpp` suffix is optional, as in llvm-mc, and the masks default to
  `0xf`. SDWA, the export, image (MIMG) and LDS-direct encodings are not
  implemented and are refused; none of them is needed by compute kernels on
  this target, and llvm-mc rejects SDWA for gfx1151 outright.
- **clang and lld.** Only the optional `vadd_v4` and `vadd_v5` loader tests
  need them, behind `AMDOSS_HAVE_CLANG_KERNELS`. Everything else, including
  the kernel build and the toolchain tests, is self-contained.

## NPU kernels

The NPU side has its own six-stage pipeline, also built only from this
repository. Each stage is a library call with a matching CLI:

| Stage | CLI | Input | Output |
| --- | --- | --- | --- |
| Core assembler | `amdoss-aie2p-as` | AIE2P assembly for one core | Core ELF |
| Physical design | `amdoss-npu-irgen` | Placed object-FIFO MLIR | Locks, buffers, DMA BDs and routes |
| Array configuration | `amdoss-npu-cdo` | MLIR-AIE physical IR plus one ELF per core | `elfs`, `init` and `enable` CDOs |
| Image packer | `amdoss-npu-pdi` | The three CDOs | PDI loaded by the firmware |
| Runtime tasks | `amdoss-npu-runtime` | Physical runtime DMA tasks | `npu_insts.mlir` |
| Runtime sequence | `amdoss-npu-insts` | `npu_insts.mlir` (the `aiex.npu.*` ops) | `insts.bin` |

```sh
amdoss-npu-irgen placed.mlir input_physical.mlir
amdoss-npu-irgen --symbols placed.mlir symbols.s
amdoss-aie2p-as -o core.elf symbols.s kernel.s
amdoss-npu-cdo --elfs elfs.cdo --core 0,2=core.elf \
    --init init.cdo --enable enable.cdo input_physical.mlir
amdoss-npu-pdi -o kernel.pdi elfs.cdo init.cdo enable.cdo
amdoss-npu-runtime input_physical.mlir npu_insts.mlir
amdoss-npu-insts -o insts.bin npu_insts.mlir
```

`amdoss-npu-cdo --elfs` must be told which cores the ELF set covers: either
`--core COL,ROW=core.elf` once per core, or `--no-cores` for an empty set.
Writing an ELF-less `elfs.cdo` needs the explicit `--no-cores`.

`amdoss-aie2p-objdump core.elf` (or `--raw program.bin`) turns a core program back
into assembly, one bundle per line with its address and bytes in a comment.
The listing starts with `.return_align 0` so `amdoss-aie2p-as` puts every
bundle back at its original address, and it reassembles to the same bytes.
The decoder (`amdoss_aie2p_decode`, `amdoss_aie2p_disassemble`) is driven by
the assembler's tables and only accepts a spelling that encodes back to the
exact input bits. Immediates print the way llvm-objdump prints them: signed
or unsigned per the operand's LLVM-AIE decoder, load/store offsets in
decimal, and the tied accumulator of `mac`/`msc` as its destination. Over
the 980 distinct AIE2P core ELFs in the local MLIR-AIE example builds
(685,206 bundles) every bundle prints the same instruction text as
`llvm-objdump --triple=aie2p`; `npu-aie2p-objdump-cli` keeps a golden listing of
one vendor SwiGLU core.

### Checking pipeline hazards

AIE2P has no interlocks: a bundle that reads a register before its writer's
result lands reads the old value, and a write that lands before an earlier
one is overwritten by it. The assembler therefore runs a static hazard
check by default. `amdoss-aie2p-as --check` reports each hazard and exits
nonzero, and `amdoss-aie2p-objdump --check` does the same on an existing ELF
or raw image. The assembler names both ends of a hazard by source file and
line, for example `kernel.s:15 (0x0020): read-after-write: reads x0 5 cycle(s)
after it is written at kernel.s:10 (0x0014); needs 7`. `amdoss_add_npu_kernel` passes `--check` to the assembler,
so a core program that would misread its own results fails the build; a program
whose schedule the checker cannot see through can opt out with
`NO_HAZARD_CHECK`.

The model comes from LLVM-AIE's scheduling tables. Each instruction's
operands carry an itinerary cycle relative to issue and a bypass name; a
reader trails its writer by the encoded cycle count plus one, one less when
they share a bypass. A vector load is normally usable seven cycles later,
`vmul.f` feeds `vadd.f` after six, and so on. A branch takes effect after its five delay-slot bundles, and a `call`'s
return is at least six cycles after the call. The checker walks each straight-line path within a ten-cycle
window and intersects the read and written register sets of instructions
that share a unit.

The checker sees the code, not the intent, so it reports the loads that
software-pipelined loops deliberately read one iteration late; the vendor
SwiGLU core is one example. A clean report covers register dependences
on the paths it can follow within the window. It does not cover memory
dependences, zero-overhead loops, or indirect branch targets.
The seven-bundle gap in `tests/aie2p/bf16_square_add.s` is exactly what the
checker asks for; the NPU runs a version with that spacing correctly and
gets 1023 of 1024 outputs wrong when one bundle of separation is removed,
which is how the timing model was confirmed against the hardware.
`npu-aie2p-hazard-cli` builds the checked-in `hazard_ok.s` and requires
`hazard_short.s`, two bundles tighter, to be refused, along with
`hazard_branch.s`, whose load in a loop branch's delay slots reaches the loop
head too soon on the taken path.


### Naming FIFO buffers and locks from core code

A core program has to know where the generator put each FIFO buffer and
which lock guards it. `amdoss-npu-irgen --symbols` writes those placements as
assembler constants, one group per FIFO end on a compute tile, in the
core's own view (data memory at `0x70000`, its own locks from 48):

```asm
.equ in_fwd_buff_0, 0x78000    // ping buffer
.equ in_fwd_buff_1, 0x7c000    // pong buffer
.equ in_fwd_prod_lock, 0x30
.equ in_fwd_cons_lock, 0x31
.equ in_fwd_depth, 2
.equ in_fwd_bytes, 128
```

A consumer acquires `<fifo>_cons_lock` before reading a buffer and releases
`<fifo>_prod_lock` after; a producer acquires `prod_lock` and releases
`cons_lock`. The symbols come from the same lowering as the physical IR, so
they cannot drift from it, and a FIFO name that is not a valid assembler
symbol is refused. `amdoss-aie2p-as` assembles several files as one program,
so the generated file goes first. It accepts `.equ NAME, VALUE` (or `.set`),
uses a constant anywhere a label fits, and allows an offset such as
`#out_buff_0+0x40`. `amdoss_add_npu_kernel(... PLACED ...)` generates and
prepends the symbols file on its own.

### Passing data between neighbouring cores

A FIFO between two compute tiles that share a memory module uses no DMA,
stream route or extra locks. An AIE2 core reaches four data memories: its
own, its west neighbour's, and those of the compute tiles directly north
and south. Following MLIR-AIE (`isSharedMemory`, `isLegalMemAffinity`),
the generator puts the buffer ring and its two locks in the producer's
memory when the consumer can reach it, and in the consumer's memory when
only the producer can reach that (a core feeding its west neighbour).
Each core reaches the shared memory through its own view of it:

| Memory module | Data base | Lock ids |
| --- | --- | --- |
| South neighbour | `0x40000` | 0–15 |
| West neighbour | `0x50000` | 16–31 |
| North neighbour | `0x60000` | 32–47 |
| Own tile | `0x70000` | 48–63 |

These bases and offsets are MLIR-AIE's `AIE2TargetModel` memory map and
`getLockLocalBaseIndex`. The two ends of one FIFO see the same buffer at
different addresses, so a multi-core design needs one symbols file per
core: `amdoss-npu-irgen --symbols --tile col,row` writes only that tile's
FIFO ends, in its own view. `amdoss_add_npu_kernel(... CORES ...)`
assembles each core with its own `symbols_<col>_<row>.s`. In
`tests/fixtures/npu_irgen/pipeline2_asm`, stage 1 on (0,2) owns `mid`, so
it names `mid_buff_0` as `0x70400` and lock 2 as `0x32`; stage 2 on (0,3)
names the same buffer `0x40400` and the same lock `0x2` through its south
view. The `neighbors` fixture covers all four directions, and its CDOs
match the vendor lowering byte for byte.

The `npu-custom-pipeline` test runs that design on the NPU:
`tests/aie2p/pipeline_stage1.s` computes `x * x + 7` into `mid`, and
`pipeline_stage2.s` reads `mid` and writes `2 * y + 3`. The test checks
all 1,024 outputs.

### Calls and return addresses

AIE2P branches, calls and returns each run five delay-slot bundles. The
core resumes after a call at the bundle following those five slots, and
that return address must sit on a 16-byte boundary. On hardware,
`tests/aie2p/square_plus7.s` with returns at `0x4c`, `0x58` or `0x64`
stopped processing after a few buffers or hung the context. With every
return aligned it ran correctly over repeated runs. LLVM-AIE's
`AIEMachineAlignment` pass pads calls the same way, so the assembler pads
each return address with NOP bundles. It refuses a call inside another
call's delay slots. `.return_align 0` turns padding off for code
transcribed byte for byte from LLVM output whose layout must not move.
The two vector-scalar-add sources use it.

### A kernel written from scratch

`tests/aie2p/square_plus7.s` computes `out = in * in + 7` on the
vector-scalar-add placement. No vendor kernel computes this. It shows
the shape of a hand-written core: a ping/pong loop calls `process` once
per buffer, and `process` acquires the input's `cons_lock` and the
output's `prod_lock`, walks the buffer with post-incremented `lda`/`st`,
then releases the opposite locks. The pipeline is exposed and the
assembler does not insert stalls, so the source spaces dependent
instructions itself. LLVM-AIE's AIE2P itineraries (`AIE2PGenSchedule.td`)
give the latencies: a loaded value is ready 7 cycles after `lda`, a scalar
`mul` result after 2, and `add` after 1. The kernel pads more than that
(it is not tuned for speed). The
`npu-custom-square` test builds it through `amdoss_add_npu_kernel` and
checks all 1,024 outputs on the NPU.

`amdoss-npu-dump image.pdi` prints every configuration command in a PDI
or CDO as a tile, register and value (`-v` adds DMA payloads), so two
images can be compared with `diff`. It checks the header checksums and
refuses a truncated file. The same decoder is available as
`amdoss_npu_pdi_decode` and `amdoss_npu_cdo_decode`.

The PDI and `insts.bin` go to `amdoss_npu_context_configure` and
`amdoss_npu_command_build_npu`; `tests/npu_custom_kernel.c` shows the
whole host side in about 150 lines.

The `npu-custom-kernel` test runs a kernel this build produced. Its core,
`tests/aie2p/vector_scalar_add3.s`, is the vector-scalar-add program with
each scalar `+1` changed to `+3`. No vendor image computes `+3`, so a pass
shows the in-repo tools built what ran; the unmodified source rebuilds the
vendor PDI byte for byte and fails the `+3` check.

`npu-custom-bf16` runs `tests/aie2p/bf16_square_add.s`, a bf16 vector kernel
written from scratch: 32 lanes per instruction, `vmul.f` with configuration
`0x33c` (bf16 times bf16 into fp32), `vconv.fp32.bf16` to widen the input
into a second accumulator, `vadd.f` with configuration `0x3c` (fp32 add), and
`vst.conv.bf16.fp32` to round back to bf16 on the store. The configuration
words are the ones LLVM-AIE emits for `aie::mul` and `aie::add` on these types.
The core sets `crrnd` to 12 first (`mov crrnd, #0xc`, which is what
`aie::set_rounding(conv_even)` compiles to), because the reset rounding mode is
floor and would truncate every narrowed result. The test treats each word as
two bf16 lanes and requires `x * x + x` exactly on all 2,048 lanes.

`npu-matvec-bf16` runs `tests/aie2p/matvec_bf16.s`, a from-scratch bf16
matrix-vector product (`y = W * x`, W 256x64) and the core of LLM decoding.
The host streams W in eight 32-row chunks, column-major within a chunk, so
each 64-byte `vlda` loads one column; the core broadcasts `x[k]` to 32 lanes
with `vbcst.16` and accumulates with `vmac.f` (configuration `0x33c`). The 256
outputs must equal a CPU fp32-accumulate reference bit for bit.

`amdoss-npu-irgen` replaces MLIR-AIE's object-FIFO, BD, lock, bank-aware
buffer, control-overlay and pathfinder passes for placed assembly-core designs.
It accepts static single-consumer FIFOs and one-to-one zero-offset memtile
links with empty core regions. Twelve generator fixtures and the vector-add
kernel produce init and enable CDOs byte-identical to MLIR-AIE output. The
`npu-custom-kernel` test starts from placed MLIR and runs the result on NPU
hardware. Tile placement, broadcast, packet-switched FIFOs and compiling core
regions remain outside this stage.

`amdoss-npu-runtime` replaces MLIR-AIE's runtime BD materialization, shim
allocation, BD ID assignment, DMA-task and `dma_memcpy_nd` lowering. It
compiles shim transfers over static rank-one buffers with up to four
strided dimensions (three wraps plus the BD iteration), `dma_configure_task_for`
single-BD tasks with start, await and free, `dma_memcpy_nd` and `dma_wait`,
shim `writebd`, raw `write32`/`maskwrite32`/`address_patch`, explicit BD
IDs, burst lengths, repeats and completion tokens. Await releases a task's BD
ID, so an awaited or freed task cannot restart. BD chains, memtile and core
runtime BDs, and zero padding are rejected.

Every NPU2 design in the local MLIR-AIE example builds (37, including GEMM,
cascade GEMM, RMSNorm, softmax, RoPE and SwiGLU) compiles to an `insts.bin`
byte-identical to MLIR-AIE's. `tests/fixtures/npu_runtime` keeps a sample;
the build compiles the LLM matmul, RoPE and SwiGLU hardware-test streams from
their placed designs into `build/fixtures`, which tests read before the
checked-in fixtures.


### Running an image from the command line

`amdoss-npu-run` runs an image without a host program. Each `--buffer` is one
external DDR argument in instruction-stream order. A buffer can be loaded
from `in=FILE`, filled with `fill=BYTE`, saved with `out=FILE`, and compared
with `expect=FILE`, which must be exactly the buffer size; `expect_prefix=FILE`
compares only a leading prefix of the buffer:

```sh
amdoss-npu-run kernel.pdi insts.bin \
    --buffer 4096:in=input.bin \
    --buffer 4096:out=output.bin:expect=reference.bin
```

The tool resolves DDR patches, configures one hardware context, submits one
`ERT_START_NPU` command, waits for completion and checks each requested
output. The `npu-run-cli` test runs the generated passthrough image on the NPU
over 16 MiB buffers.

## Building kernels from CMake

`cmake --install` puts the six tools in `bin/` and exports them as
`amdoss::amdoss-as`, `amdoss::amdoss-aie2p-as` and `amdoss::amdoss-npu-*`.
`find_package(amdoss)` also loads `amdossKernel.cmake`, which wraps both
pipelines in a build rule each:

```cmake
find_package(amdoss REQUIRED)

amdoss_add_gpu_kernel(my_gpu_kernel SOURCE kernel.s)
# my_gpu_kernel_CODE_OBJECT is the .co path for amdoss_gpu_code_object_load.

amdoss_add_npu_kernel(my_npu_kernel
  CORE core.s                 # AIE2P assembly for the compute tile
  # or CORES 0,2=stage1.s 0,3=stage2.s, one program per compute tile
  # or DMA_ONLY, for an image with no compute-tile program (no CORE/CORES)
  PLACED placed.mlir          # or IR input_physical.mlir
  RUNTIME npu_insts.mlir      # optional; compiled from PLACED, else IR
  TILE 0,2                    # optional; column,row of the core
  HEADER my_kernel.h          # optional; embeds the PDI and insts.bin
  SYMBOL my_kernel)           # my_kernel_pdi[], my_kernel_insts[], *_SIZE
# my_npu_kernel_PDI, my_npu_kernel_INSTS and my_npu_kernel_ELF name the files.
```

Each rule creates a target of the given name and reruns when the source or a
tool changes. Set `AMDOSS_AS`, `AMDOSS_AIE2P_AS`, `AMDOSS_NPU_IRGEN`, `AMDOSS_NPU_RUNTIME`, `AMDOSS_NPU_CDO`,
`AMDOSS_NPU_PDI` or `AMDOSS_NPU_INSTS` to use a different tool binary.
This tree uses the same module for the `npu-custom-kernel` image. The
`kernel-toolchain-package` test installs the build into a scratch prefix,
builds `tests/kernel-consumer` against it (one GPU kernel and one NPU
kernel), checks both outputs, and requires the NPU image to match the one
built in the tree.

