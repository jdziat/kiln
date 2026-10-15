#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
#
# check-npu-migration.sh - the one rerunnable instrument for the NPU design
# migration. It proves, in order, that the in-repo tree reproduces the vendor
# MLIR-AIE designs byte for byte:
#
#   1. RESOLVE. every design under tests/npu_designs/ is read from its VENDOR
#      file and its upstream MLIR-AIE project is looked up on this machine.
#      Each is reported PRESENT or ABSENT; nothing is fabricated for an ABSENT
#      one.
#   2. BUILD. the tree is configured and built (BUILD_DIR, default
#      build-npu-migration). The importer's in-repo assembler, code-object
#      writer and PDI packer come from this build.
#   3. IMPORT. tools/npu/test_import_design.py --build "$BUILD_DIR" re-imports
#      every design whose vendor project is PRESENT and requires, per design,
#      exit 0, the rebuilt main.pdi identical to the vendor one, and every
#      generated source equal to the one checked in.
#   4. COMPARE. ctest -R npu-design asserts each design's PDI and instruction
#      stream against the vendored fixture.
#
# Exit status: 0 only when the build succeeds, the importer's own test exits 0,
# and every npu-design comparison passes. A genuinely absent vendor project is
# named and the migration is reported PARTIAL, which by itself is not a
# failure: the checks above still have to pass for everything present.
#
# Usage:
#   tools/check-npu-migration.sh
#   BUILD_DIR=/abs/path tools/check-npu-migration.sh
#   VENDOR_ROOT=/home/me/code/mlir-aie tools/check-npu-migration.sh
#
set -u -o pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DESIGNS="${DESIGNS:-$REPO_ROOT/tests/npu_designs}"
BUILD_DIR="${BUILD_DIR:-$REPO_ROOT/build-npu-migration}"
VENDOR_ROOT="${VENDOR_ROOT:-$HOME/code/mlir-aie}"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"
CMAKE="${CMAKE:-cmake}"
CTEST="${CTEST:-ctest}"
PYTHON="${PYTHON:-python3}"

rc=0
say() { printf '%s\n' "$*"; }
fail() { printf 'FAIL: %s\n' "$*"; rc=1; }

[ -d "$DESIGNS" ] || { fail "no design tree at $DESIGNS"; exit 1; }

# ---- 1. resolve every design's vendor project ---------------------------
say "== resolve vendor projects (root $VENDOR_ROOT) =="
present=0
absent=0
abs_list=""
for v in "$DESIGNS"/*/VENDOR; do
    [ -f "$v" ] || continue
    d="$(cd "$(dirname "$v")" && pwd)"
    name="$(basename "$d")"
    path="$("$PYTHON" - "$v" "$VENDOR_ROOT" "$d" <<'PY'
import hashlib, pathlib, sys
vendor, root, design = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2]), pathlib.Path(sys.argv[3])
line = vendor.read_text().splitlines()[0].strip()
if line.startswith("MLIR-AIE "):
    line = line[len("MLIR-AIE "):]
token = line.split(",")[0].strip().split()[0].rstrip(".")
c = root / token
if not c.is_dir():
    print(c); raise SystemExit
if c.name.endswith(".mlir.prj"):
    print(c); raise SystemExit
ps = sorted(p for p in c.rglob("*.mlir.prj") if p.is_dir())
if len(ps) == 1:
    print(ps[0]); raise SystemExit
want = hashlib.md5((design / "input_physical.mlir").read_bytes()).hexdigest()
for p in ps:
    ir = p / "input_physical.mlir"
    if ir.is_file() and hashlib.md5(ir.read_bytes()).hexdigest() == want:
        print(p); raise SystemExit
print(ps[0] if ps else c)
PY
)"
    if [ -d "$path" ]; then
        say "PRESENT $name <- $path"
        present=$((present + 1))
    else
        say "ABSENT  $name <- $path (vendor project not on this machine)"
        abs_list="$abs_list $name"
        absent=$((absent + 1))
    fi
done
say "resolved: $present present, $absent absent"

# ---- 2. build the tree --------------------------------------------------
say "== build ($BUILD_DIR) =="
mkdir -p "$BUILD_DIR" || { fail "cannot create $BUILD_DIR"; exit 1; }
if [ ! -f "$BUILD_DIR/CMakeCache.txt" ]; then
    say "\$ $CMAKE -S $REPO_ROOT -B $BUILD_DIR -G Ninja -DBUILD_SHARED_LIBS=ON"
    "$CMAKE" -S "$REPO_ROOT" -B "$BUILD_DIR" -G Ninja -DBUILD_SHARED_LIBS=ON \
        >"$BUILD_DIR/configure.log" 2>&1 || { fail "cmake configure (see $BUILD_DIR/configure.log)"; exit 1; }
fi
say "\$ $CMAKE --build $BUILD_DIR -j$JOBS"
"$CMAKE" --build "$BUILD_DIR" -j"$JOBS" >"$BUILD_DIR/build.log" 2>&1 \
    || { fail "build failed (see $BUILD_DIR/build.log)"; exit 1; }
say "build OK"

# ---- 3. import, and require the importer's own test green ---------------
say "== import + compare sources (tools/npu/test_import_design.py) =="
if [ ! -f "$REPO_ROOT/tools/npu/test_import_design.py" ]; then
    fail "the importer has no own test at tools/npu/test_import_design.py"
else
    "$PYTHON" "$REPO_ROOT/tools/npu/test_import_design.py" \
        --build "$BUILD_DIR" --designs "$DESIGNS" --vendor-root "$VENDOR_ROOT"
    st=$?
    [ "$st" -eq 0 ] || fail "importer own test exited $st"
fi

# ---- 4. the design comparisons in ctest ---------------------------------
say "== npu-design ctest selection =="
"$CTEST" --test-dir "$BUILD_DIR" -R 'npu-design' -j"$JOBS" --output-on-failure
st=$?
[ "$st" -eq 0 ] || fail "ctest -R npu-design exited $st"

say ""
if [ "$rc" -eq 0 ] && [ "$absent" -eq 0 ]; then
    say "PASS: migration COMPLETE - all $present designs imported, rebuilt and compared byte for byte"
elif [ "$rc" -eq 0 ]; then
    say "PARTIAL: migration passed for every design present; vendor project absent for:$abs_list"
elif [ "$absent" -gt 0 ]; then
    say "FAIL: the migration does not hold (vendor project absent for:$abs_list)"
else
    say "FAIL: the migration does not hold"
fi
exit "$rc"
