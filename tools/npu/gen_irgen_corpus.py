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

ROOT = pathlib.Path(__file__).resolve().parents[2] / "tests" / "fixtures" / "npu_irgen"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--aie-opt", default="aie-opt")
    ap.add_argument("cases", nargs="*")
    args = ap.parse_args()
    # Cases marked VENDOR keep the input_physical.mlir aiecc itself produced.
    cases = args.cases or sorted(p.name for p in ROOT.iterdir()
                                 if (p / "placed.mlir").exists() and not (p / "VENDOR").exists())
    for name in cases:
        d = ROOT / name
        out = d / "input_physical.mlir"
        r = subprocess.run([args.aie_opt, "--pass-pipeline=" + PIPELINE,
                            str(d / "placed.mlir"), "-o", str(out)],
                           capture_output=True, text=True)
        if r.returncode:
            sys.exit("%s: aie-opt failed:\n%s" % (name, r.stderr))
        print("wrote", out.relative_to(ROOT.parents[2]))


if __name__ == "__main__":
    main()
