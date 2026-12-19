# CLI Reference

`amdoss` builds and installs 13 standalone pure-C11 command-line tools covering telemetry, benchmarking, cleanroom multi-target kernel compilation, GFX11 GPU assembly, and the complete AIE2P NPU compilation and execution pipeline.

## Telemetry & Benchmarking

### `amdoss-smi`

Unified AMD GPU + XDNA NPU telemetry and live AIE column map, replacing both `rocm-smi` and `xrt-smi` with instant C startup and structured JSON output.

```sh
amdoss-smi [--json] [--gpu NODE] [--npu NODE]
```

| Flag | Description |
| --- | --- |
| `--json` | Emit machine-readable JSON covering GPU identity, clocks, sensors, memory, and NPU array/context status |
| `--gpu NODE` | Explicit DRM render node path (e.g. `/dev/dri/renderD128`); defaults to auto-discovery |
| `--npu NODE` | Explicit AMDXDNA accel node path (e.g. `/dev/accel/accel0`); defaults to auto-discovery |

Example output on Strix Halo (Ryzen AI Max+ 395):

```text
========================================================================
  amdoss-smi  |  Unified AMD GPU + XDNA NPU Telemetry
========================================================================
GPU  PCI 1002:1586  |  DRM 3.64  |  Compute IP 11.5  |  SDMA 6.1
     CUs: 40   SEs: 4   MaxClk: 2900 MHz  KFD: id=55551 gfx=110501  UserQ: true
     VRAM: 512 / 512 MiB (CPU-vis 512 MiB)   GTT: 1240 / 126976 MiB
     Sensors: SCLK=600 MHz  MCLK=1000 MHz  Temp=44.0 C  Load=0%  Power=9 W
------------------------------------------------------------------------
NPU  /dev/accel/accel0  |  PCI 0000:c7:00.1 (1022:17f0)  |  FW 1.5.5.391
     AIE 2.2 (8x6 array)  |  Max TOPS: 50  |  Power: default
```

### `amdoss-bench`

Reproducible latency and bandwidth benchmark suite covering in-memory GFX11 / GFX942 assembly (ISA auto-detected from KFD), KFD AQL sync and chained async dispatch, DRM PM4 CS (GFX11), batched SDMA 4.x / 6.0 copy, and NPU DMA/GEMM fixtures.

```sh
amdoss-bench [--iters N] [--fixtures DIR]
```

| Flag | Description |
| --- | --- |
| `--iters N` | Number of measured iterations per microbenchmark (default: `200`) |
| `--fixtures DIR` | Path to generated NPU fixtures (e.g. `build/fixtures`) to include NPU DMA and 8-column bf16 GEMM benchmarks |

## GPU & Multi-Target Compiler CLIs

### `amdoss-cc`

Compile cleanroom `.amdoss.k` kernel source into a loadable GFX11 or Instinct CDNA3 (`gfx942`) AMDHSA ELF64 `.co` code object or an AIE2P NPU PDI + `insts.bin` pair with zero external dependencies.

```sh
amdoss-cc [--target gfx1151|gfx942|aie2p] [--columns 1|2|4|8] [-o out.co] [--pdi out.pdi --insts out.insts.bin] [--emit-ir|--emit-asm|--emit-mlir] [--no-opt] kernel.k
```

| Flag | Description |
| --- | --- |
| `--target TARGET` | Target architecture: `gfx1151` (default), `gfx1100`..`gfx1103`, `gfx1150`, `gfx942` (`gfx908`/`gfx90a`/`gfx950`), or `aie2p` |
| `--columns N` | Override AIE2P data-parallel column count (`1`, `2`, `4`, or `8`; valid only with `--target aie2p`) |
| `-o FILE` | Output `.co` code object (or text output path for `--emit-*`) |
| `--pdi FILE` / `--insts FILE` | Output AIE2P PDI and runtime instruction stream (for `--target aie2p`) |
| `--emit-ir` | Print typed SSA IR (after optimization unless `--no-opt` is set) |
| `--emit-asm` | Print generated GFX11 or AIE2P VLIW assembly |
| `--emit-mlir` | Print auto-generated placed `aie.device(npu2_1col|npu2_2col|npu2_4col|npu2)` MLIR (`--target aie2p`) |
| `--no-opt` | Skip SSA optimization passes |

### `amdoss-as`

Assemble GFX11 or GFX942 (`.target gfx942`) `.amdoss.s` source directly into a loadable AMDHSA ELF64 `.co` code object with `.rodata` descriptors and `NT_AMDGPU_METADATA` MessagePack note.

```sh
amdoss-as [-o out.co] kernel.s
```

Pass `-` as the input path to assemble from `stdin`. See [Kernel Toolchain](kernel-toolchain.md) for supported GFX11 instructions and `.kernel` directives.

## NPU Compiler & Execution CLIs

All nine NPU tools implement the end-to-end AIE2P pipeline without LLVM-AIE or MLIR-AIE.

### `amdoss-npu-irgen`

Lower placed object-FIFO MLIR into physical AIE2P locks, tile buffers, DMA buffer descriptors, and pathfinder switchbox routes, or emit per-core assembler `.equ` symbols.

```sh
amdoss-npu-irgen [--symbols [--tile col,row]] placed.mlir output
```

| Flag | Description |
| --- | --- |
| `--symbols` | Emit AIE2P assembler `.equ` symbol definitions for FIFO buffers and locks instead of physical MLIR |
| `--tile col,row` | Restrict `--symbols` output to one core's FIFO endpoints in that core's local address map |

### `amdoss-aie2p-as`

Assemble AIE2P VLIW assembly into core ELFs or raw program memory images, with static pipeline hazard verification and automatic NOP scheduling.

```sh
amdoss-aie2p-as [--raw] [--check] [--schedule] -o output input.s...
```

| Flag | Description |
| --- | --- |
| `--raw` | Write raw program memory bytes instead of an ELF object |
| `--check` | Reject register pipeline hazards with non-zero exit code |
| `--schedule` | Automatically insert NOP slots to satisfy AIE2P pipeline latencies |
| `-o output` | Output ELF or raw binary path |

### `amdoss-aie2p-objdump`

Round-trip AIE2P disassembler and binary pipeline-hazard checker.

```sh
amdoss-aie2p-objdump [--raw] [--check] core.elf|program.bin
```

### `amdoss-npu-cdo`

Emit AIE2P `elfs.cdo`, `init.cdo`, and `enable.cdo` v2 configuration binaries from physical MLIR and assembled core ELFs.

```sh
amdoss-npu-cdo [--init init.cdo] [--enable enable.cdo] [input_physical.mlir] \
               [--elfs elfs.cdo (--core COL,ROW=core.elf ... | --no-cores)]
```

### `amdoss-npu-pdi`

Pack CDO binaries into a firmware-loadable PDI image.

```sh
amdoss-npu-pdi -o out.pdi elfs.cdo init.cdo enable.cdo...
```

### `amdoss-npu-runtime`

Lower runtime DMA transfer descriptions from physical MLIR into an `npu_insts.mlir` sequence.

```sh
amdoss-npu-runtime physical.mlir npu_insts.mlir
```

### `amdoss-npu-insts`

Compile an `npu_insts.mlir` transaction sequence into a binary XAie `insts.bin` stream.

```sh
amdoss-npu-insts [--sequence NAME] -o insts.bin npu_insts.mlir
```

### `amdoss-npu-dump`

Decode and inspect PDI images or standalone CDO v2 configuration streams.

```sh
amdoss-npu-dump [-v] image.pdi|file.cdo
```

### `amdoss-npu-run`

Execute any compiled PDI + `insts.bin` on live XDNA hardware from the command line, with optional file I/O, byte fill, and exact or prefix output verification.

```sh
amdoss-npu-run [--columns N] [--timeout-ms N] image.pdi insts.bin \
               --buffer SIZE[:in=FILE][:out=FILE][:expect=FILE][:expect_prefix=FILE][:fill=BYTE] ...
```

| Flag | Description |
| --- | --- |
| `--columns N` | Number of AIE2P columns to request in the hardware context (`1..8`) |
| `--timeout-ms N` | Command wait timeout in milliseconds |
| `--buffer SPEC` | Declare one ordered DDR buffer (`SIZE` in bytes) with optional input load, output dump, fill byte, or expected-output check |
