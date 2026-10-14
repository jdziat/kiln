#!/usr/bin/env bash
# tools/check-phase2.sh - rerunnable acceptance instrument for PLAN-driver.md
# Phase 2: "own the NPU queue path".
#
# It proves, offline and in this order:
#   1. the owned module rebuilds via tools/build-npu-module.sh and a .ko appears;
#   2. the four moved queue-path objects (aie2_ctx.o, aie2_ctx_runqueue.o,
#      aie2_message.o, aie2_hwctx.o) are the ones actually compiled - checked in
#      driver/amdxdna/Kbuild's object list AND in the disposable build tree
#      (.build/amdoss-module/, its .o, its .<obj>.cmd and the module object list);
#   3. the four named subsystem suites exist and run - npu-passthrough,
#      npu-parallel, npu-debug-buffer, npu-recovery (hang recovery);
#   4. driver/PROVENANCE.md names the four queue-path files as owned code;
#   5. a per-suite, per-object verdict block with one final PASS/FAIL line.
#
# Exit 0 only if every item holds; nonzero otherwise. A named suite that cannot
# be run or does not exist in this tree is reported as such with the file and
# line where it does exist - never an invented pass.
#
# Safety, by construction: this script never runs insmod/rmmod/modprobe and
# never writes under /sys/bus/pci/drivers or /lib/modules. It never edits
# tests/, src/, CMakeLists.txt or the vendored tree. Only the module build
# (against the running kernel's headers) and an out-of-source cmake build dir
# are written.
set -u -o pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT" || exit 2

CMAKE="${CMAKE:-cmake}"
CTEST="${CTEST:-ctest}"
BUILD_DIR="${BUILD_DIR:-build}"
LOG_DIR="${LOG_DIR:-$REPO_ROOT/.build/check-phase2}"
MOD_BUILD_TREE="$REPO_ROOT/.build/amdoss-module/driver/amdxdna"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"

mkdir -p "$LOG_DIR"
BUILD_LOG="$LOG_DIR/build-npu-module.log"

OBJECTS="aie2_ctx.o aie2_ctx_runqueue.o aie2_message.o aie2_hwctx.o"
QUEUE_FILES="aie2_ctx.c aie2_ctx_runqueue.c aie2_message.c aie2_hwctx.c"
# suite ctest-name | source file in tests/
SUITES="npu-passthrough|npu_passthrough.c
npu-parallel|npu_parallel.c
npu-debug-buffer|npu_debug_buffer.c
npu-recovery|npu_recovery.c"

FAILS=()
fail() { FAILS+=("$1"); }
hr()   { printf '\n== %s ==\n' "$*"; }

printf 'check-phase2: tree %s\n' "$REPO_ROOT"
printf 'check-phase2: build log %s\n' "$BUILD_LOG"

# ---------------------------------------------------------------------------
hr "1. rebuild the owned module: tools/build-npu-module.sh"
# ---------------------------------------------------------------------------
BUILD_RC=1
if [ ! -f tools/build-npu-module.sh ]; then
    echo "FAIL: tools/build-npu-module.sh is missing"
    fail "tools/build-npu-module.sh missing"
else
    bash tools/build-npu-module.sh >"$BUILD_LOG" 2>&1
    BUILD_RC=$?
    echo "\$ bash tools/build-npu-module.sh   # log: $BUILD_LOG"
    echo "[exit $BUILD_RC]"
    tail -n 3 "$BUILD_LOG" | sed 's/^/    | /'
    if [ "$BUILD_RC" -ne 0 ]; then
        echo "FAIL: module build exited $BUILD_RC (see $BUILD_LOG)"
        fail "module build exited $BUILD_RC"
    fi
fi

KO=""
for cand in "$REPO_ROOT/build/amdoss.ko" \
            "$MOD_BUILD_TREE"/amdoss.ko "$MOD_BUILD_TREE"/*.ko; do
    [ -f "$cand" ] && { KO="$cand"; break; }
done
if [ -n "$KO" ]; then
    echo "PASS: module artifact $KO"
else
    echo "FAIL: no .ko produced by the module build"
    fail "no .ko produced by the module build"
fi

# ---------------------------------------------------------------------------
hr "2. the four moved queue-path objects are the ones compiled"
# ---------------------------------------------------------------------------
printf '%-24s %-8s %-7s %-8s %-7s %-8s %s\n' \
    "object" "Kbuild" "built" "dot.cmd" "modlist" "cc-log" "source"
for obj in $OBJECTS; do
    src="${obj%.o}.c"
    kb=no; bt=no; dc=no; ml=no; cl=no
    if grep -qF -- "$obj" driver/amdxdna/Kbuild 2>/dev/null; then kb=yes; fi
    [ -f "$MOD_BUILD_TREE/$obj" ]           && bt=yes
    [ -f "$MOD_BUILD_TREE/.$obj.cmd" ]      && dc=yes
    grep -qF -- "./$obj" "$MOD_BUILD_TREE/amdoss.mod" 2>/dev/null && ml=yes
    grep -qF -- "CC [M]  $obj" "$BUILD_LOG" 2>/dev/null && cl=yes
    printf '%-24s %-8s %-7s %-8s %-7s %-8s %s\n' \
        "$obj" "$kb" "$bt" "$dc" "$ml" "$cl" "$src"
    if [ "$kb" != yes ]; then
        fail "$obj absent from driver/amdxdna/Kbuild object list"
        echo "   FAIL: $obj is not in driver/amdxdna/Kbuild"
    fi
    if [ "$bt" != yes ]; then
        fail "$obj not compiled (.build/amdoss-module/driver/amdxdna/$obj missing)"
        echo "   FAIL: $obj was not produced in the build tree"
    fi
    if [ "$ml" != yes ]; then
        fail "$obj absent from the module object list (amdoss.mod)"
        echo "   FAIL: $obj is not in the module object list amdoss.mod"
    fi
done
if [ "${#FAILS[@]}" -eq 0 ]; then
    echo "PASS: all four queue-path objects are in the compiled set"
fi

# ---------------------------------------------------------------------------
hr "3. the four named subsystem suites must exist and run"
# ---------------------------------------------------------------------------
# Recovery is registered only when AMDOSS_ENABLE_HANG_RECOVERY_TEST=ON
# (CMakeLists.txt option, defaults OFF). Configure/build the test tree once,
# flipping that option on when the registered set lacks npu-recovery.
rc_line=$(grep -nE 'add_test\(NAME[[:space:]]+npu-recovery([[:space:]]|\))' CMakeLists.txt | head -1 | cut -d: -f1 || true)
opt_line=$(grep -nE 'AMDOSS_ENABLE_HANG_RECOVERY_TEST' CMakeLists.txt | head -1 | cut -d: -f1 || true)
echo "npu-recovery registration source: CMakeLists.txt:${rc_line:-<none>}"
echo "recovery option ($( [ -n "$opt_line" ] && echo "CMakeLists.txt:$opt_line" || echo '<none>'))"

ctest_count() { "$CTEST" --test-dir "$BUILD_DIR" -N -R "^$1$" 2>/dev/null | grep -cE 'Test #[0-9]+:'; }

need_configure=1
[ -f "$BUILD_DIR/CTestTestfile.cmake" ] && need_configure=0
have_recovery=0
[ "$need_configure" -eq 0 ] && [ "$(ctest_count npu-recovery)" -gt 0 ] && have_recovery=1

if [ "$need_configure" -eq 1 ] || [ "$have_recovery" -eq 0 ]; then
    echo "\$ $CMAKE -S . -B $BUILD_DIR -DBUILD_SHARED_LIBS=ON -DAMDOSS_ENABLE_HANG_RECOVERY_TEST=ON"
    "$CMAKE" -S . -B "$BUILD_DIR" -DBUILD_SHARED_LIBS=ON \
        -DAMDOSS_ENABLE_HANG_RECOVERY_TEST=ON >>"$LOG_DIR/cmake-configure.log" 2>&1
    crc=$?
    echo "[exit $crc]   # log: $LOG_DIR/cmake-configure.log"
    if [ "$crc" -ne 0 ]; then
        echo "FAIL: cmake configure failed (see $LOG_DIR/cmake-configure.log)"
        fail "cmake configure failed"
    fi
else
    echo "recovery test already registered in $BUILD_DIR - configure skipped"
fi

echo "\$ $CMAKE --build $BUILD_DIR -j$JOBS"
"$CMAKE" --build "$BUILD_DIR" -j"$JOBS" >"$LOG_DIR/cmake-build.log" 2>&1
brc=$?
echo "[exit $brc]   # log: $LOG_DIR/cmake-build.log"
if [ "$brc" -ne 0 ]; then
    echo "FAIL: test-suite build failed (see $LOG_DIR/cmake-build.log)"
    tail -n 5 "$LOG_DIR/cmake-build.log" | sed 's/^/    | /'
    fail "test-suite build failed"
fi

printf '\n%-18s %-5s %-8s %s\n' "suite" "ran" "result" "evidence"
while IFS='|' read -r name src; do
    [ -z "$name" ] && continue
    tfile="tests/$src"
    sx=$(grep -nE "add_executable\([^)]*${src}" CMakeLists.txt | head -1 | cut -d: -f1 || true)
    nx=$(grep -nE "add_test\(NAME[[:space:]]+${name}([[:space:]]|\))" CMakeLists.txt | head -1 | cut -d: -f1 || true)
    if [ ! -f "$tfile" ]; then
        printf '%-18s %-5s %-8s %s\n' "$name" "no" "N/A" "MISSING ${tfile}"
        echo "   FAIL: suite $name has no source in this tree; it exists elsewhere in this tree? no: ${tfile} absent"
        fail "suite $name source tests/$src is absent"
        continue
    fi
    if [ -z "$nx" ]; then
        printf '%-18s %-5s %-8s %s\n' "$name" "no" "N/A" "not registered (CMakeLists.txt)"
        echo "   FAIL: suite $name is not registered (tests/$src exists; add_test at CMakeLists.txt:${nx:-<none>})"
        [ "$name" = npu-recovery ] && echo "   FAIL: npu-recovery registers at CMakeLists.txt:607 under AMDOSS_ENABLE_HANG_RECOVERY_TEST (option CMakeLists.txt:16)"
        fail "suite $name is not registered in CMakeLists.txt"
        continue
    fi
    n=$(ctest_count "$name")
    if [ "$n" -lt 1 ]; then
        printf '%-18s %-5s %-8s %s\n' "$name" "no" "N/A" "not runnable in $BUILD_DIR"
        echo "   FAIL: suite $name is registered (CMakeLists.txt:$nx, tests/$src) but not runnable in $BUILD_DIR"
        fail "suite $name not runnable in $BUILD_DIR"
        continue
    fi
    echo "\$ $CTEST --test-dir $BUILD_DIR -R ^${name}\$ --output-on-failure"
    "$CTEST" --test-dir "$BUILD_DIR" -R "^${name}$" --output-on-failure \
        >"$LOG_DIR/ctest-${name}.log" 2>&1
    s_rc=$?
    summary=$(grep -E 'tests passed|tests failed out of' "$LOG_DIR/ctest-${name}.log" | tail -1)
    if [ "$s_rc" -eq 0 ]; then
        printf '%-18s %-5s %-8s %s\n' "$name" "yes" "PASS" "${summary:-tests passed} (CMakeLists.txt:$nx, $tfile)"
    else
        printf '%-18s %-5s %-8s %s\n' "$name" "yes" "FAIL" "${summary:-exit $s_rc} (CMakeLists.txt:$nx, $tfile)"
        echo "   FAIL: suite $name exited $s_rc (see $LOG_DIR/ctest-${name}.log)"
        tail -n 5 "$LOG_DIR/ctest-${name}.log" | sed 's/^/    | /'
        fail "suite $name failed (exit $s_rc)"
    fi
done <<< "$SUITES"

# ---------------------------------------------------------------------------
hr "4. driver/PROVENANCE.md names the four queue-path files as owned code"
# ---------------------------------------------------------------------------
PROV="driver/PROVENANCE.md"
if [ ! -f "$PROV" ]; then
    echo "FAIL: $PROV does not exist in this tree"
    echo "      (the Phase 2 provenance record - owned by the Phase 2 provenance task)"
    fail "$PROV missing"
else
    for f in $QUEUE_FILES; do
        if grep -qF -- "$f" "$PROV"; then
            echo "PASS: $PROV names $f"
        else
            echo "FAIL: $PROV does not name $f"
            fail "$PROV does not name $f"
        fi
    done
    if grep -qiE 'owned' "$PROV"; then
        echo "PASS: $PROV classifies files as owned code"
    else
        echo "FAIL: $PROV carries no owned-code classification"
        fail "$PROV carries no owned-code classification"
    fi
fi

# ---------------------------------------------------------------------------
hr "5. verdict"
# ---------------------------------------------------------------------------
printf '%-30s %s\n' "module rebuild (build-npu-module.sh)" \
    "$( [ "$BUILD_RC" -eq 0 ] && echo PASS || echo "FAIL (exit $BUILD_RC)")"
printf '%-30s %s\n' "module artifact (.ko)" "$( [ -n "$KO" ] && echo PASS || echo FAIL)"
for obj in $OBJECTS; do
    if grep -qF -- "$obj" driver/amdxdna/Kbuild 2>/dev/null && \
       [ -f "$MOD_BUILD_TREE/$obj" ] && [ -f "$MOD_BUILD_TREE/.$obj.cmd" ]; then
        printf '%-30s %s\n' "object $obj" "PASS (Kbuild + .o + .cmd)"
    else
        printf '%-30s %s\n' "object $obj" "FAIL"
    fi
done
while IFS='|' read -r name src; do
    [ -z "$name" ] && continue
    line=$(grep -E "^${name}[[:space:]]" "$LOG_DIR/ctest-${name}.log" 2>/dev/null | head -1)
    if [ -f "$LOG_DIR/ctest-${name}.log" ] && [ -s "$LOG_DIR/ctest-${name}.log" ]; then
        if grep -qE '100% tests passed|tests passed, 0 tests failed' "$LOG_DIR/ctest-${name}.log"; then
            printf '%-30s %s\n' "suite $name" "ran=yes result=PASS"
        else
            printf '%-30s %s\n' "suite $name" "ran=yes result=FAIL"
        fi
    else
        if [ -f "tests/$src" ]; then
            printf '%-30s %s\n' "suite $name" "ran=no result=N/A (tests/$src exists; not run)"
        else
            printf '%-30s %s\n' "suite $name" "ran=no result=N/A (tests/$src absent)"
        fi
    fi
done <<< "$SUITES"
printf '%-30s %s\n' "provenance $PROV" \
    "$( [ -f "$PROV" ] && grep -qF -- aie2_ctx_runqueue.c "$PROV" && grep -qF -- aie2_hwctx.c "$PROV" && echo PASS || echo FAIL)"

echo "--------------------------------------------------------"
if [ "${#FAILS[@]}" -eq 0 ]; then
    echo "VERDICT: PASS - phase 2 acceptance holds (module, objects, 4 suites, provenance)"
    exit 0
else
    echo "VERDICT: FAIL - ${#FAILS[@]} item(s) did not hold:"
    for f in "${FAILS[@]}"; do echo "  - $f"; done
    exit 1
fi
