# Python Bindings

`python/amdoss/` provides zero-dependency Python 3 bindings over `ctypes` covering the `@amdoss.kernel` JIT compiler (GFX11 GPU & AIE2P NPU), in-memory GFX11 kernel assembly, zero-copy unified `HeteroBuffer` allocations, and GPU/NPU execution.

## Installation

Build the shared libraries first, then install the Python package in editable mode (or add `python/` to `PYTHONPATH`):

```sh
cmake --preset shared
cmake --build --preset shared -j$(nproc)

pip install -e python/
```

The loader locates `libamdoss_{kfd,gpu,npu,asm,ir,hetero}.so` by searching:

1. An explicit `lib_dir=` argument passed to `assemble_gpu()` or `Hetero(...)`
2. The `AMDOSS_LIB_DIR` environment variable
3. Repository build directories (`build-shared/`, `build/`, `build/lib/`) and standard system paths (`/usr/local/lib`, `/usr/lib`)

## Cleanroom `@amdoss.kernel` JIT (GFX11 GPU & AIE2P NPU)

`@amdoss.kernel` lowers a typed Python function directly via Python's stdlib `ast` into `libamdoss_ir`, emitting a native GFX11 ELF64 code object or AIE2P PDI + `insts.bin` in memory with zero external dependencies:

```python
import amdoss
from amdoss import ConstGlobal, Global, Lane, Uniform, f32, i32, u32

@amdoss.kernel(workgroup=(64, 1, 1), target="gfx1151")
def vadd(a: ConstGlobal[f32], b: ConstGlobal[f32], c: Global[f32], n: Uniform[u32]):
    idx: Lane[u32] = workgroup_id.x * 64 + lane_id.x
    if idx < n:
        c[idx] = a[idx] + b[idx]

# Scalar i32 NPU kernel: 1024-element buffer streamed in 32-element tiles (FIFO depth 2)
@amdoss.kernel(target="aie2p")
def npu_sq7(in_buf: ConstGlobal[i32, 1024, 32, 2], out_buf: Global[i32, 1024, 32, 2]):
    i: Lane[u32] = lane_id.x
    x: Lane[i32] = in_buf[i]
    out_buf[i] = x * x + 7

with amdoss.Hetero() as ctx:
    with ctx.alloc(1024 * 4) as a, ctx.alloc(1024 * 4) as b, ctx.alloc(1024 * 4) as c:
        vadd.launch(ctx, a, b, c, 1024, grid=(16, 1, 1))
    with ctx.alloc(1024 * 4) as inp, ctx.alloc(1024 * 4) as out:
        npu_sq7.launch(ctx, inp, out)
```

## In-Memory GFX11 Kernel Assembly

`amdoss.assemble_gpu(source, lib_dir=None) -> bytes` compiles `.amdoss.s` text directly into a loadable AMDHSA ELF64 code object in memory (~43 µs, no temporary files or external tools):

```python
import amdoss

co = amdoss.assemble_gpu("""
.target gfx1151
.kernel noop
  .vgprs 8
  .sgprs 8
  .kernarg_size 8
  s_endpgm
.end_kernel
""")
print(f"Assembled {len(co)} bytes")
```

Syntax or encoding errors raise `RuntimeError` with the exact source line number and diagnostic message.

## Unified Zero-Copy Buffers & NPU Execution

`amdoss.Hetero` opens the AMD GPU and/or XDNA NPU and allocates `HeteroBuffer` objects backed by unified memory (`memoryview` on CPU, `gpu_address` on GPU, `npu_address` on NPU):

```python
import pathlib
import amdoss

with amdoss.Hetero(flags=amdoss.Hetero.REQUIRE_BOTH) as ctx:
    print("GPU:", ctx.has_gpu, "NPU:", ctx.has_npu)

    with ctx.alloc(4096) as inp, ctx.alloc(4096) as out:
        inp.view[:4] = b"\x01\x02\x03\x04"

        pdi = pathlib.Path("build/fixtures/npu_passthrough.pdi").read_bytes()
        insts = pathlib.Path("build/fixtures/npu_passthrough.insts.bin").read_bytes()

        ctx.run_npu(pdi, insts, [inp, out], columns=1, timeout_ms=10000)
        assert bytes(out.view[:4]) == b"\x01\x02\x03\x04"
```

## API Summary

| Symbol | Description |
| --- | --- |
| `@amdoss.kernel(target=..., workgroup=...)` | Compile a Python function AST via `libamdoss_ir` to a `CompiledKernel` (GFX11 ELF64 or AIE2P PDI+`insts.bin`) |
| `CompiledKernel.launch(ctx, *args, grid=(1,1,1), columns=1, timeout_ms=10000)` | Execute a compiled GPU or NPU kernel via `ctx.run_gpu()` / `ctx.run_npu()` |
| `compile_gpu(source, target="gfx1151", lib_dir=None)` | Compile `.amdoss.k` source into `(elf64_bytes, gfx11_asm)` |
| `compile_npu(source, lib_dir=None)` | Compile `.amdoss.k` source into AIE2P `pdi`, `insts`, `placed_mlir`, `core_asm`, and VLIW bundle stats |
| `assemble_gpu(source, lib_dir=None)` | Assemble GFX11 `.amdoss.s` source into ELF64 `.co` `bytes` |
| `Hetero(gpu_node=None, npu_node=None, flags=0, lib_dir=None)` | Open unified GPU/NPU context (`REQUIRE_GPU=1`, `REQUIRE_NPU=2`, `REQUIRE_BOTH=3`) |
| `Hetero.alloc(size, flags=0)` | Allocate a `HeteroBuffer` (`0` = shared DMA-BUF, `1` = GPU-only, `2` = NPU-only) |
| `Hetero.run_gpu(code_object, kernel_name, args, grid=..., workgroup=...)` | Load ELF64 code object, pack kernargs via AMDGPU metadata, and launch on GPU |
| `Hetero.run_npu(pdi, insts, buffers, columns=1, timeout_ms=10000)` | Load, patch DDR addresses, execute, and wait on an NPU program |
| `HeteroBuffer.view` | Zero-copy Python `memoryview` (byte-oriented, supports `.cast("f")`, `.cast("i")`, etc.) |
| `HeteroBuffer.gpu_address` / `.npu_address` | Device virtual addresses in GPU VM and NPU PASID spaces |
| `AmdossError` | `OSError` subclass carrying the exact Linux `errno` returned by `libamdoss` |
