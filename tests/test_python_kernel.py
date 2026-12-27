#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Offline + live Strix Halo tests for Python @kiln.kernel JIT (GPU & NPU),
Hetero code-object caching, async/graph APIs, shared LDS, closure constants,
unroll(N, uniform_range(...)), and 8-column AIE2P NPU execution."""

import errno
import os
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "python"))

import kiln  # noqa: E402
from kiln import (  # noqa: E402
    ConstGlobal,
    Global,
    Lane,
    Uniform,
    barrier,
    f32,
    i32,
    lane_id,
    shared,
    u32,
    uniform_range,
    unroll,
    workgroup_id,
)

GLOBAL_SCALE = 2.0


def main() -> int:
    lib_dir = os.environ.get("KILN_LIB_DIR")
    block_size = 64
    unroll_n = 4

    @kiln.kernel(workgroup=(64, 1, 1), target="gfx1151", lib_dir=lib_dir)
    def py_vadd(
        a: ConstGlobal[f32],
        b: ConstGlobal[f32],
        c: Global[f32],
        n: Uniform[u32],
    ):
        idx: Lane[u32] = workgroup_id.x * block_size + lane_id.x
        if idx < n:
            c[idx] = (a[idx] + b[idx]) * GLOBAL_SCALE

    assert py_vadd.code_object is not None and py_vadd.code_object[:4] == b"\x7fELF"
    assert "v_add_f32" in py_vadd.asm
    print(f"PASS [py-offline] @kiln.kernel GFX11 vadd (closure/global const): {len(py_vadd.code_object)} B ELF64")

    @kiln.kernel(workgroup=(64, 1, 1), target="gfx1151", lib_dir=lib_dir)
    def py_lds_unroll(
        src: ConstGlobal[f32],
        dst: Global[f32],
        iters: Uniform[u32],
    ):
        tile = shared(f32, block_size)
        tid: Lane[u32] = lane_id.x
        acc: Lane[f32] = 0.0
        for k in unroll(unroll_n, uniform_range(iters)):
            tile[tid] = src[k * block_size + tid]
            barrier()
            acc += tile[tid]
            barrier()
        dst[tid] = acc

    assert py_lds_unroll.code_object is not None and "ds_load_b32" in py_lds_unroll.asm
    assert "s_barrier" in py_lds_unroll.asm
    print(f"PASS [py-offline] @kiln.kernel GFX11 shared LDS + unroll(4): {len(py_lds_unroll.code_object)} B ELF64")

    @kiln.kernel(workgroup=(64, 1, 1), target="gfx942", lib_dir=lib_dir)
    def py_vadd_gfx9(
        a: ConstGlobal[f32],
        b: ConstGlobal[f32],
        c: Global[f32],
        n: Uniform[u32],
    ):
        idx: Lane[u32] = workgroup_id.x * block_size + lane_id.x
        if idx < n:
            c[idx] = (a[idx] + b[idx]) * GLOBAL_SCALE

    assert py_vadd_gfx9.code_object is not None and py_vadd_gfx9.code_object[:4] == b"\x7fELF"
    assert ".wave64" in py_vadd_gfx9.asm and "v_add_f32" in py_vadd_gfx9.asm
    print(f"PASS [py-offline] @kiln.kernel GFX942 vadd (wave64): {len(py_vadd_gfx9.code_object)} B ELF64")

    @kiln.kernel(workgroup=(64, 1, 1), target="gfx942", lib_dir=lib_dir)
    def py_lds_unroll_gfx9(
        src: ConstGlobal[f32],
        dst: Global[f32],
        iters: Uniform[u32],
    ):
        tile = shared(f32, block_size)
        tid: Lane[u32] = lane_id.x
        acc: Lane[f32] = 0.0
        for k in unroll(unroll_n, uniform_range(iters)):
            tile[tid] = src[k * block_size + tid]
            barrier()
            acc += tile[tid]
            barrier()
        dst[tid] = acc

    assert py_lds_unroll_gfx9.code_object is not None and "ds_read_b32" in py_lds_unroll_gfx9.asm
    assert "s_barrier" in py_lds_unroll_gfx9.asm
    print(f"PASS [py-offline] @kiln.kernel GFX942 shared LDS + unroll(4): {len(py_lds_unroll_gfx9.code_object)} B ELF64")

    @kiln.kernel(workgroup=(64, 1, 1), target="sm_121", lib_dir=lib_dir)
    def py_vadd_nv(
        a: ConstGlobal[f32],
        b: ConstGlobal[f32],
        c: Global[f32],
        n: Uniform[u32],
    ):
        idx: Lane[u32] = workgroup_id.x * block_size + lane_id.x
        if idx < n:
            c[idx] = (a[idx] + b[idx]) * GLOBAL_SCALE

    assert py_vadd_nv.code_object is not None and ".version 8.8" in py_vadd_nv.asm
    assert ".target sm_121" in py_vadd_nv.asm and "add.f32" in py_vadd_nv.asm
    print(f"PASS [py-offline] @kiln.kernel Blackwell sm_121 vadd: {len(py_vadd_nv.code_object)} B PTX")

    @kiln.kernel(workgroup=(64, 1, 1), target="sm_121", lib_dir=lib_dir)
    def py_lds_unroll_nv(
        src: ConstGlobal[f32],
        dst: Global[f32],
        iters: Uniform[u32],
    ):
        tile = shared(f32, block_size)
        tid: Lane[u32] = lane_id.x
        acc: Lane[f32] = 0.0
        for k in unroll(unroll_n, uniform_range(iters)):
            tile[tid] = src[k * block_size + tid]
            barrier()
            acc += tile[tid]
            barrier()
        dst[tid] = acc

    assert py_lds_unroll_nv.code_object is not None and "ld.shared.f32" in py_lds_unroll_nv.asm
    assert "bar.sync 0;" in py_lds_unroll_nv.asm
    print(f"PASS [py-offline] @kiln.kernel Blackwell sm_121 shared mem + unroll(4): {len(py_lds_unroll_nv.code_object)} B PTX")

    @kiln.kernel(workgroup=(64, 1, 1), target="gfx1201", lib_dir=lib_dir)
    def py_vadd_gfx12(
        a: ConstGlobal[f32],
        b: ConstGlobal[f32],
        c: Global[f32],
        n: Uniform[u32],
    ):
        idx: Lane[u32] = workgroup_id.x * block_size + lane_id.x
        if idx < n:
            c[idx] = (a[idx] + b[idx]) * GLOBAL_SCALE

    @kiln.kernel(workgroup=(64, 1, 1), target="gfx1201", lib_dir=lib_dir)
    def py_lds_unroll_gfx12(
        src: ConstGlobal[f32],
        dst: Global[f32],
        iters: Uniform[u32],
    ):
        tile = shared(f32, block_size)
        tid: Lane[u32] = lane_id.x
        acc: Lane[f32] = 0.0
        for k in unroll(unroll_n, uniform_range(iters)):
            tile[tid] = src[k * block_size + tid]
            barrier()
            acc += tile[tid]
            barrier()
        dst[tid] = acc

    @kiln.kernel(target="aie2p", columns=8, lib_dir=lib_dir)
    def py_npu_sq7_8c(
        in_buf: ConstGlobal[i32, 8192, 32, 2],
        out_buf: Global[i32, 8192, 32, 2],
    ):
        i: Lane[u32] = lane_id.x
        x: Lane[i32] = in_buf[i]
        out_buf[i] = x * x + 7

    assert py_npu_sq7_8c.pdi is not None and len(py_npu_sq7_8c.pdi) > 64
    assert py_npu_sq7_8c.insts is not None and len(py_npu_sq7_8c.insts) >= 16
    assert py_npu_sq7_8c.columns == 8
    assert "aie.device(npu2)" in py_npu_sq7_8c.mlir
    assert py_npu_sq7_8c.packed_bundles > 0
    print(
        f"PASS [py-offline] @kiln.kernel AIE2P 8-col sq7: {len(py_npu_sq7_8c.pdi)} B PDI, "
        f"{py_npu_sq7_8c.bundle_count} bundles ({py_npu_sq7_8c.packed_bundles} VLIW-packed)"
    )

    # Live hardware execution when GPU/NPU are available
    try:
        ctx = kiln.Hetero(lib_dir=lib_dir)
    except (kiln.KilnError, OSError) as exc:
        print(f"SKIP [py-live]: no accelerator ({exc})")
        return 77

    dangling_graph = None
    with ctx:
        if ctx.has_gpu:
            n = 1024
            with ctx.alloc(n * 4) as a, ctx.alloc(n * 4) as b, ctx.alloc(n * 4) as c:
                va = a.view.cast("f")
                vb = b.view.cast("f")
                vc = c.view.cast("f")
                for i in range(n):
                    va[i] = float(i) * 0.5
                    vb[i] = float(i % 13) - 6.0
                    vc[i] = 0.0
                # Select matching GPU target (NVIDIA Blackwell sm_12x, AMD GFX11/GFX12/GFX942).
                live_vadd = None
                live_lds = None
                live_arch = None
                for cand_arch, cand_vadd, cand_lds in [
                    ("GFX11", py_vadd, py_lds_unroll),
                    ("GFX12", py_vadd_gfx12, py_lds_unroll_gfx12),
                    ("GFX942", py_vadd_gfx9, py_lds_unroll_gfx9),
                    ("Blackwell", py_vadd_nv, py_lds_unroll_nv),
                ]:
                    try:
                        cand_vadd.launch(ctx, a, b, c, n, grid=((n + 63) // 64, 1, 1))
                        live_vadd, live_lds, live_arch = cand_vadd, cand_lds, cand_arch
                        break
                    except kiln.KilnError as exc:
                        if exc.errno not in (errno.ENOTSUP, errno.ENOEXEC):
                            raise
                assert live_vadd is not None, "no matching live GPU target succeeded"
                # Repeated launches reuse the cached GPU code object (cache size stays 1).
                assert ctx.cached_code_objects == 1
                live_vadd.launch(ctx, a, b, c, n, grid=((n + 63) // 64, 1, 1))
                assert ctx.cached_code_objects == 1
                for i in range(n):
                    want = (va[i] + vb[i]) * GLOBAL_SCALE
                    assert vc[i] == want, f"GPU mismatch at {i}: got {vc[i]}, want {want}"

                # Test shared LDS + unroll(4) with non-multiple iters=5 (main + remainder).
                with ctx.alloc(64 * 4) as d_lds:
                    live_lds.launch(ctx, a, d_lds, 5, grid=(1, 1, 1))
                    vlds = d_lds.view.cast("f")
                    for tid in range(64):
                        want = sum(va[k * 64 + tid] for k in range(5))
                        assert abs(vlds[tid] - want) < 1e-3, f"LDS mismatch at {tid}: {vlds[tid]} vs {want}"

                # Test async launch + flush + wait.
                for i in range(n):
                    vc[i] = 0.0
                live_vadd.launch_async(ctx, a, b, c, n, grid=((n + 63) // 64, 1, 1), with_barrier=True)
                ctx.flush_gpu()
                ctx.wait_gpu()
                for i in range(n):
                    want = (va[i] + vb[i]) * GLOBAL_SCALE
                    assert vc[i] == want, f"GPU async mismatch at {i}"

                # Test exception safety inside capture_graph() (must not wedge subsequent capture!).
                try:
                    with ctx.capture_graph():
                        live_vadd.launch_async(ctx, a, b, c, n, grid=((n + 63) // 64, 1, 1))
                        raise ValueError("intentional abort")
                except ValueError:
                    pass

                with ctx.capture_graph() as graph:
                    live_vadd.launch_async(ctx, a, b, c, n, grid=((n + 63) // 64, 1, 1), with_barrier=True)
                ctx.wait_gpu()
                assert graph.count == 1
                for i in range(n):
                    vc[i] = -1.0
                graph.replay()
                ctx.wait_gpu()
                for i in range(n):
                    want = (va[i] + vb[i]) * GLOBAL_SCALE
                    assert vc[i] == want, f"GPU graph replay mismatch at {i}"
                ctx.clear_code_object_cache()
                assert ctx.cached_code_objects == 0
                try:
                    graph.replay()
                    raise AssertionError("graph invalidated by clear_code_object_cache must fail replay")
                except RuntimeError as exc:
                    assert "closed" in str(exc).lower(), f"unexpected RuntimeError: {exc}"
                with ctx.capture_graph() as graph2:
                    live_vadd.launch_async(ctx, a, b, c, n, grid=((n + 63) // 64, 1, 1), with_barrier=True)
                ctx.wait_gpu()
                dangling_graph = graph2  # Verify Hetero.close() tears down tracked graphs safely.
            print(f"PASS [py-live] @kiln.kernel {live_arch} vadd + LDS/unroll + async + graph replay ({n} floats)")

        if ctx.has_npu:
            n = 8192
            with ctx.alloc(n * 4) as ib, ctx.alloc(n * 4) as ob:
                vi = ib.view.cast("i")
                vo = ob.view.cast("i")
                for i in range(n):
                    vi[i] = (i % 31) - 15
                    vo[i] = 0
                py_npu_sq7_8c.launch(ctx, ib, ob)
                for i in range(n):
                    want = vi[i] * vi[i] + 7
                    assert vo[i] == want, f"NPU 8-col mismatch at {i}: got {vo[i]}, want {want}"
            print(f"PASS [py-live] @kiln.kernel AIE2P 8-col sq7 ({n} ints bit-exact)")

    if dangling_graph is not None:
        try:
            dangling_graph.replay()
            raise AssertionError("replaying a graph after Hetero.close() must raise RuntimeError")
        except RuntimeError as exc:
            assert "closed" in str(exc).lower(), f"unexpected RuntimeError message: {exc}"

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
