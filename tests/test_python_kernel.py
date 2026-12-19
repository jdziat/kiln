#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Offline + live Strix Halo tests for Python @amdoss.kernel JIT (GPU & NPU)."""

import os
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "python"))

import amdoss  # noqa: E402
from amdoss import (  # noqa: E402
    ConstGlobal,
    Global,
    Lane,
    Uniform,
    f32,
    i32,
    lane_id,
    u32,
    workgroup_id,
)


def main() -> int:
    lib_dir = os.environ.get("AMDOSS_LIB_DIR")

    @amdoss.kernel(workgroup=(64, 1, 1), target="gfx1151", lib_dir=lib_dir)
    def py_vadd(
        a: ConstGlobal[f32],
        b: ConstGlobal[f32],
        c: Global[f32],
        n: Uniform[u32],
    ):
        idx: Lane[u32] = workgroup_id.x * 64 + lane_id.x
        if idx < n:
            c[idx] = a[idx] + b[idx]

    assert py_vadd.code_object is not None and py_vadd.code_object[:4] == b"\x7fELF"
    assert "v_add_f32" in py_vadd.asm
    print(f"PASS [py-offline] @amdoss.kernel GFX11 vadd: {len(py_vadd.code_object)} B ELF64")

    @amdoss.kernel(target="aie2p", lib_dir=lib_dir)
    def py_npu_sq7(
        in_buf: ConstGlobal[i32, 1024, 32, 2],
        out_buf: Global[i32, 1024, 32, 2],
    ):
        i: Lane[u32] = lane_id.x
        x: Lane[i32] = in_buf[i]
        out_buf[i] = x * x + 7

    assert py_npu_sq7.pdi is not None and len(py_npu_sq7.pdi) > 64
    assert py_npu_sq7.insts is not None and len(py_npu_sq7.insts) >= 16
    assert py_npu_sq7.packed_bundles > 0
    print(
        f"PASS [py-offline] @amdoss.kernel AIE2P sq7: {len(py_npu_sq7.pdi)} B PDI, "
        f"{py_npu_sq7.bundle_count} bundles ({py_npu_sq7.packed_bundles} VLIW-packed)"
    )

    # Live hardware execution when GPU/NPU are available
    try:
        ctx = amdoss.Hetero(lib_dir=lib_dir)
    except (amdoss.AmdossError, OSError) as exc:
        print(f"SKIP [py-live]: no accelerator ({exc})")
        return 0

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
                py_vadd.launch(ctx, a, b, c, n, grid=((n + 63) // 64, 1, 1))
                for i in range(n):
                    want = va[i] + vb[i]
                    assert vc[i] == want, f"GPU mismatch at {i}: got {vc[i]}, want {want}"
            print(f"PASS [py-live] @amdoss.kernel GFX11 vadd ({n} floats bit-exact)")

        if ctx.has_npu:
            n = 1024
            with ctx.alloc(n * 4) as ib, ctx.alloc(n * 4) as ob:
                vi = ib.view.cast("i")
                vo = ob.view.cast("i")
                for i in range(n):
                    vi[i] = (i % 31) - 15
                    vo[i] = 0
                py_npu_sq7.launch(ctx, ib, ob)
                for i in range(n):
                    want = vi[i] * vi[i] + 7
                    assert vo[i] == want, f"NPU mismatch at {i}: got {vo[i]}, want {want}"
            print(f"PASS [py-live] @amdoss.kernel AIE2P sq7 ({n} ints bit-exact)")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
