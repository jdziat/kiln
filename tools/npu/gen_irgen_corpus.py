#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Regenerate tests/fixtures/npu_irgen/<case>/input_physical.mlir.

Each case directory holds a placed MLIR-AIE design (placed.mlir: tiles,
objectfifos, cores, a runtime sequence). This script lowers it with the
same aie-opt pass pipeline aiecc uses to produce input_physical.mlir, so the
in-repo generator (src/npu_irgen.c) can be compared against the vendor
result. aie-opt is needed only to refresh the expected files; the tests
themselves read the checked-in fixtures.

    tools/npu/gen_irgen_corpus.py [--aie-opt PATH] [case ...]
"""
import argparse
import pathlib
import subprocess
import sys

PIPELINE = (
    "builtin.module(aie.device("
    "aie-assign-lock-ids,aie-register-objectFifos,"
    "aie-objectFifo-stateful-transform,aie-assign-bd-ids,"
    "aie-lower-cascade-flows,aie-lower-broadcast-packet,aie-lower-multicast,"
    "aie-assign-tile-controller-ids,aie-generate-column-control-overlay,"
    "aie-assign-buffer-addresses{alloc-scheme=bank-aware},"
    "aie-create-pathfinder-flows))"
)

RUNTIME_PIPELINE = (
    "builtin.module(aie.device("
    "aie-materialize-bd-chains,aie-substitute-shim-dma-allocations,"
    "aie-assign-runtime-sequence-bd-ids,aie-dma-tasks-to-npu,aie-dma-to-npu))"
)

ROOT = pathlib.Path(__file__).resolve().parents[2] / "tests" / "fixtures" / "npu_irgen"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--aie-opt", default="aie-opt")
    ap.add_argument("cases", nargs="*")
    args = ap.parse_args()
    cases = args.cases or sorted(p.name for p in ROOT.iterdir() if (p / "placed.mlir").exists())
    for name in cases:
        d = ROOT / name
        out = d / "input_physical.mlir"
        # Cases marked VENDOR keep the input_physical.mlir aiecc produced.
        if (d / "VENDOR").exists() or (d / "input_physical.mlir").is_symlink():
            r = subprocess.CompletedProcess([], 0, "", "")
        else:
            r = subprocess.run([args.aie_opt, "--pass-pipeline=" + PIPELINE,
                                str(d / "placed.mlir"), "-o", str(out)],
                               capture_output=True, text=True)
        if r.returncode:
            sys.exit("%s: aie-opt failed:\n%s" % (name, r.stderr))
        insts = d / "npu_insts.mlir"
        if (d / "VENDOR").exists() and insts.exists():
            continue
        staged = insts.with_name(insts.name + ".tmp")
        r = subprocess.run([args.aie_opt, "--pass-pipeline=" + RUNTIME_PIPELINE,
                            str(out), "-o", str(staged)], capture_output=True, text=True)
        if r.returncode:
            staged.unlink(missing_ok=True)
            # MLIR-AIE cannot lower the linked case's runtime symbols. Any
            # other failure means the vendor pipeline or toolchain changed.
            if name == "linked" and "no shim DMA allocation found for symbol" in r.stderr:
                print("%s: no runtime fixture: unresolved linked runtime symbol" % name)
                continue
            sys.exit("%s: runtime aie-opt failed with exit %d:\n%s" % (name, r.returncode, r.stderr))
        staged.replace(insts)
        print("wrote", out.relative_to(ROOT.parents[2]), insts.relative_to(ROOT.parents[2]))


if __name__ == "__main__":
    main()
