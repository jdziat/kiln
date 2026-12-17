#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Rerunnable test for tools/npu/import_design.py.

For every design under tests/npu_designs/ whose VENDOR file names an upstream
MLIR-AIE project that is present on this machine, import it into a scratch
directory and require:

  1. the import exits 0,
  2. the import reports the in-repo rebuild equal to the vendor main.pdi
     byte for byte ("PDI identical"), and
  3. every source it generated equals the one checked in beside the VENDOR
     file, so the tree carries exactly what a fresh import produces.

A design whose vendor project is absent is reported PARTIAL and skipped, never
counted as a pass. Exit status is 0 only when every present design passes.

    tools/npu/test_import_design.py --build BUILD_DIR [--designs DIR] [--vendor-root DIR]
"""
import argparse
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent


def vendor_project(design, vendor_root):
    """Resolve a design's upstream aiecc project directory from its VENDOR file.

    VENDOR lines name the upstream project in prose, sometimes pointing at the
    example or build directory and only sometimes at the *.mlir.prj itself. So
    take the path token, then descend to a single *.mlir.prj: if several exist,
    the design's checked-in input_physical.mlir selects the right one by its
    bytes, which is the same identity the import itself relies on.
    """
    import hashlib
    first = vendor_file_read_first = (design / "VENDOR").read_text().splitlines()[0].strip()
    if first.startswith("MLIR-AIE "):
        first = first[len("MLIR-AIE "):]
    token = first.split(",")[0].strip().split()[0].rstrip(".")
    candidate = vendor_root / token
    if candidate.name.endswith(".mlir.prj") and candidate.is_dir():
        return candidate
    if not candidate.is_dir():
        return candidate
    projects = sorted(p for p in candidate.rglob("*.mlir.prj") if p.is_dir())
    if len(projects) == 1:
        return projects[0]
    want = hashlib.md5((design / "input_physical.mlir").read_bytes()).hexdigest()
    for p in projects:
        ir = p / "input_physical.mlir"
        if ir.is_file() and hashlib.md5(ir.read_bytes()).hexdigest() == want:
            return p
    return projects[0] if projects else candidate


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build", required=True, type=pathlib.Path)
    ap.add_argument("--designs", type=pathlib.Path,
                    default=HERE.parent.parent / "tests" / "npu_designs")
    ap.add_argument("--vendor-root", type=pathlib.Path,
                    default=pathlib.Path(os.environ.get("MLIR_AIE_ROOT", "mlir-aie")))
    a = ap.parse_args()

    importer = HERE / "import_design.py"
    designs = sorted(d for d in a.designs.iterdir()
                     if d.is_dir() and (d / "VENDOR").is_file())
    if not designs:
        sys.exit(f"no design under {a.designs} carries a VENDOR file")

    scratch = pathlib.Path(tempfile.mkdtemp(prefix="npu-import-test-"))
    failures, absent, passed = [], [], []
    try:
        for d in designs:
            project = vendor_project(d, a.vendor_root)
            if not project.is_dir():
                absent.append((d.name, str(project)))
                print(f"PARTIAL {d.name}: vendor project absent at {project}")
                continue
            out = scratch / d.name
            p = subprocess.run([sys.executable, str(importer), "--build", str(a.build),
                                str(project), str(out)], capture_output=True, text=True)
            if p.returncode != 0:
                failures.append((d.name, f"import exited {p.returncode}: "
                                         f"{p.stderr.strip().splitlines()[-1] if p.stderr.strip() else p.stdout.strip()}"))
                print(f"FAIL {d.name}: import exited {p.returncode}")
                continue
            if "PDI identical" not in p.stdout:
                failures.append((d.name, "import did not report the rebuilt PDI identical"))
                print(f"FAIL {d.name}: no 'PDI identical' in import output")
                continue
            diffs = []
            for src in sorted(out.iterdir()):
                if src.name == "VENDOR":
                    continue
                ref = d / src.name
                if not ref.is_file():
                    diffs.append(f"{src.name} not in the design tree")
                elif ref.read_bytes() != src.read_bytes():
                    diffs.append(f"{src.name} differs from the checked-in source")
            if diffs:
                failures.append((d.name, "; ".join(diffs)))
                print(f"FAIL {d.name}: " + "; ".join(diffs))
                continue
            passed.append(d.name)
            print(f"PASS {d.name}: import exit 0, PDI identical, sources match the tree")
    finally:
        shutil.rmtree(scratch, ignore_errors=True)

    print(f"\n{len(passed)} passed, {len(failures)} failed, {len(absent)} absent (PARTIAL)")
    for name, why in failures:
        print(f"  FAIL {name}: {why}")
    for name, path in absent:
        print(f"  ABSENT {name}: {path}")
    if failures:
        sys.exit(1)
    if absent:
        print("PARTIAL: some vendor projects are not on this machine")
    sys.exit(0)


if __name__ == "__main__":
    main()
