#!/usr/bin/env bash
# Build the userspace baseline in this tree and prove it is green.
#
# Steps (in order, per the baseline gate):
#   cmake -S . -B build -DBUILD_SHARED_LIBS=ON
#   cmake --build build -j32
#   ctest --test-dir build
#
# The build exit code alone is not trusted: the ctest summary is parsed and the
# script exits nonzero unless EVERY test passed (0 failed, 100%).  The 97-test
# baseline registered at commit 1aef2da is the floor: the tree may legitimately
# register more tests as this project adds its own (drv-gpu-*), and a suite that
# grew while staying 100% green is a pass, not a failure.  Override the floor
# with AMDOSS_BASELINE_FLOOR=<n>.
set -u -o pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

BUILD_DIR="build"
JOBS=32
BASELINE_FLOOR="${AMDOSS_BASELINE_FLOOR:-97}"

echo "== verify-baseline: $REPO_ROOT =="

echo "== configure: cmake -S . -B $BUILD_DIR -DBUILD_SHARED_LIBS=ON =="
cmake -S . -B "$BUILD_DIR" -DBUILD_SHARED_LIBS=ON
if [ $? -ne 0 ]; then
    echo "verify-baseline: FAIL (configure exited nonzero)" >&2
    exit 1
fi
echo "configure: OK"

echo "== build: cmake --build $BUILD_DIR -j$JOBS =="
cmake --build "$BUILD_DIR" -j"$JOBS"
if [ $? -ne 0 ]; then
    echo "verify-baseline: FAIL (build exited nonzero)" >&2
    exit 1
fi
echo "build: OK"

echo "== test: ctest --test-dir $BUILD_DIR =="
CTEST_LOG="$(mktemp)"
ctest --test-dir "$BUILD_DIR" | tee "$CTEST_LOG"
CTEST_RC=$?

# Parse the ctest summary from the log, not the exit code alone.
SUMMARY_LINE=$(grep -E '^[0-9]+% tests passed, [0-9]+ tests failed out of [0-9]+$' "$CTEST_LOG" | tail -n 1)
if [ -z "$SUMMARY_LINE" ]; then
    echo "verify-baseline: FAIL (could not parse a ctest summary line)" >&2
    cat "$CTEST_LOG" >&2
    rm -f "$CTEST_LOG"
    exit 1
fi

PERCENT=$(printf '%s' "$SUMMARY_LINE" | sed -E 's/^([0-9]+)%.*/\1/')
FAILED=$(printf '%s' "$SUMMARY_LINE" | sed -E 's/.* ([0-9]+) tests failed out of.*/\1/')
TOTAL=$(printf '%s' "$SUMMARY_LINE" | sed -E 's/.* out of ([0-9]+)$/\1/')

echo "ctest summary: $SUMMARY_LINE"
echo "PASS: $((TOTAL - FAILED))/$TOTAL tests ($PERCENT%), failed=$FAILED"

rm -f "$CTEST_LOG"

if [ "$FAILED" -ne 0 ] || [ "$PERCENT" -ne 100 ] || [ "$TOTAL" -lt "$BASELINE_FLOOR" ] || [ "$CTEST_RC" -ne 0 ]; then
    echo "verify-baseline: FAIL (need 100% pass, no failures, and >= $BASELINE_FLOOR tests; got $((TOTAL - FAILED))/$TOTAL, failed=$FAILED, ctest exit=$CTEST_RC)" >&2
    exit 1
fi

echo "verify-baseline: OK (${TOTAL}/${TOTAL} tests passed)"
exit 0
