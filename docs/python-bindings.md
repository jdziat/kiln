# Python Bindings

`python/amdoss/` provides zero-dependency Python 3 bindings over `ctypes` covering the `@amdoss.kernel` JIT compiler (GFX11 RDNA3/3.5 GPU, Instinct CDNA3 `gfx942` GPU, & AIE2P NPU), in-memory GFX11/GFX942 kernel assembly, zero-copy unified `HeteroBuffer` allocations, and GPU/NPU execution.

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

## Cleanroom `@amdoss.kernel` JIT (GFX11 / GFX942 GPU & AIE2P NPU)

`@amdoss.kernel` lowers a typed Python function directly via Python's stdlib `ast` into `libamdoss_ir`, emitting a native GFX11 or Instinct CDNA3 (`gfx942`) ELF64 code object or AIE2P PDI + `insts.bin` in memory with zero external dependencies:

```python
import amdoss
from amdoss import (
    ConstGlobal, Global, Lane, Uniform, barrier, f32, i32,
    lane_id, shared, u32, uniform_range, unroll, workgroup_id,
)

BLOCK = 64

@amdoss.kernel(workgroup=(64, 1, 1), target="gfx1151")
def vadd(a: ConstGlobal[f32], b: ConstGlobal[f32], c: Global[f32], n: Uniform[u32]):
    idx: Lane[u32] = workgroup_id.x * BLOCK + lane_id.x
    if idx < n:
        c[idx] = a[idx] + b[idx]

# 8-column scalar i32 NPU kernel: 8,192 elements sharded across all 8 AIE2P columns
@amdoss.kernel(target="aie2p", columns=8)
def npu_sq7_8c(in_buf: ConstGlobal[i32, 8192, 32, 2], out_buf: Global[i32, 8192, 32, 2]):
    i: Lane[u32] = lane_id.x
    x: Lane[i32] = in_buf[i]
    out_buf[i] = x * x + 7

with amdoss.Hetero() as ctx:
    with ctx.alloc(1024 * 4) as a, ctx.alloc(1024 * 4) as b, ctx.alloc(1024 * 4) as c:
        # Capture launches into a replayable AQL graph (launches also execute during capture)
        with ctx.capture_graph() as graph:
            vadd.launch_async(ctx, a, b, c, 1024, grid=(16, 1, 1), with_barrier=True)
        ctx.wait_gpu()  # Drain the capture pass before replaying
        graph.replay()
        ctx.wait_gpu()
    with ctx.alloc(8192 * 4) as inp, ctx.alloc(8192 * 4) as out:
        npu_sq7_8c.launch(ctx, inp, out)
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
| `@amdoss.kernel(target=..., workgroup=..., columns=1)` | Compile a Python function AST via `libamdoss_ir` to a `CompiledKernel` (`target="gfx1151"`, `"gfx942"`, or `"aie2p"`; supports `shared()` LDS, closure/global constants, `unroll(N, uniform_range(...))`, and `columns=1|2|4|8` on AIE2P) |
| `CompiledKernel.launch(ctx, *args, grid=(1,1,1), columns=None, timeout_ms=10000)` | Execute a compiled GPU or NPU kernel via `ctx.run_gpu()` / `ctx.run_npu()` (defaults `columns` to kernel's compiled column count) |
| `CompiledKernel.launch_async(ctx, *args, grid=(1,1,1), with_barrier=True)` | Enqueue a compiled GPU kernel onto the persistent KFD AQL queue (compatible with `ctx.capture_graph()`) |
| `compile_gpu(source, target="gfx1151", lib_dir=None)` | Compile `.amdoss.k` source into `(elf64_bytes, gpu_asm)` for GFX11 or GFX942 (`target="gfx942"`) |
| `compile_npu(source, lib_dir=None)` | Compile `.amdoss.k` source into AIE2P `pdi`, `insts`, `placed_mlir`, `core_asm`, `columns`, and VLIW bundle stats |
| `assemble_gpu(source, lib_dir=None)` | Assemble GFX11 or GFX942 (`.target gfx942`) `.amdoss.s` source into ELF64 `.co` `bytes` |
| `Hetero(gpu_node=None, npu_node=None, flags=0, lib_dir=None)` | Open unified GPU/NPU context (`REQUIRE_GPU=1`, `REQUIRE_NPU=2`, `REQUIRE_BOTH=3`) with `(len, sha256)` GPU code-object caching |
| `Hetero.alloc(size, flags=0)` | Allocate a `HeteroBuffer` (`0` = shared DMA-BUF, `1` = GPU-only, `2` = NPU-only) |
| `Hetero.run_gpu(code_object, kernel_name, args, grid=..., workgroup=...)` | Load (cached) ELF64 code object, pack kernargs via AMDGPU metadata, and launch on GPU |
| `Hetero.run_gpu_async(...)` / `flush_gpu()` / `wait_gpu(timeout_ms=10000)` | Zero-syscall async GPU AQL enqueue, doorbell flush, and completion wait |
| `Hetero.clear_code_object_cache(timeout_ms=10000)` | Drain GPU work, close tracked graphs, and release cached GPU code objects |
| `Hetero.capture_graph()` / `GpuGraph.replay()` | Context manager capturing async GPU launches into a zero-overhead replayable AQL graph |
| `Hetero.run_npu(pdi, insts, buffers, columns=1, timeout_ms=10000)` | Load, patch DDR addresses, execute, and wait on an NPU program |
| `HeteroBuffer.view` | Zero-copy Python `memoryview` (byte-oriented, supports `.cast("f")`, `.cast("i")`, etc.) |
| `HeteroBuffer.gpu_address` / `.npu_address` | Device virtual addresses in GPU VM and NPU PASID spaces |
| `AmdossError` | `OSError` subclass carrying the exact Linux `errno` returned by `libamdoss` |
