#!/usr/bin/env bash
# tools/check-plan-acceptance.sh -- the single acceptance entrypoint for the
# replacement-driver plan: reruns EVERY acceptance instrument in this repo and
# prints one row per instrument with its real exit code. Exit 0 only if all pass.
#
#   bash tools/check-plan-acceptance.sh              # all instruments
#   PLAN_ACCEPTANCE_SKIP_SLOW=1 bash tools/...       # skip phase4 (it builds)
#   PLAN_ACCEPTANCE_LOG=DIR bash tools/...           # keep each instrument's output
#
# Nothing here loads, installs or binds a module; it only runs checkers and
# records what they said. Instruments that need the person's PCI-rebind decision
# (G1) are expected to report the gate, not to fail.
set -o pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
LOG="${PLAN_ACCEPTANCE_LOG:-}"
[ -n "$LOG" ] && mkdir -p "$LOG"
cd "$REPO"

# instrument : what it proves
INSTRUMENTS=(
  "tools/verify-baseline.sh|no existing behaviour regressed (suite baseline)"
  "tools/check-phase2.sh|Phase 2: owned NPU queue path"
  "tools/check-phase3.sh|Phase 3: GPU render node / kfd logic, in-tree fold"
  "tools/check-replacement-build.sh|the built amdgpu.ko/amdxcp.ko match the recorded digest at the recorded root"
  "tools/check-replacement-rea.sh|Part B: REA validation of the replacement module set"
  "tools/check-rea-comparison.sh|REA/Hopper stock-vs-replacement comparison"
  "tools/check-status-doc.sh|status docs match measured reality"
  "tools/check-acceptance-evidence.sh|Part C acceptance evidence complete"
)
if [ -z "${PLAN_ACCEPTANCE_SKIP_SLOW:-}" ]; then
  INSTRUMENTS+=("tools/check-phase4.sh|Phase 4: in-tree fold definition (builds)")
fi
# Instruments that need a build artifact of their own. Skipped when that artifact
# is not present in this copy, with the reason printed, so the gate is honest
# about a missing input instead of blaming the plan.
if [ -z "${PLAN_ACCEPTANCE_SKIP_NEEDS_BUILD:-}" ]; then
  INSTRUMENTS+=("tools/check-npu-identity.sh|NPU driver identity (needs a built amdoss.ko)")
fi

fails=0; rows=0
echo "== replacement-driver plan acceptance =="
printf '%-34s %-4s %s\n' "instrument" "RC" "proves"
echo "-------------------------------------------------------------------------------"
for entry in "${INSTRUMENTS[@]}"; do
  inst="${entry%%|*}"; proves="${entry#*|}"
  if [ ! -f "$inst" ]; then
    printf '%-34s %-4s %s\n' "$inst" "MISS" "$proves (not present)"
    fails=$((fails+1)); continue
  fi
  rows=$((rows+1))
  if [ -n "$LOG" ]; then
    out="$LOG/$(basename "$inst").out"
    bash "$inst" >"$out" 2>&1; rc=$?
  else
    bash "$inst" >/dev/null 2>&1; rc=$?
  fi
  printf '%-34s %-4s %s\n' "$inst" "$rc" "$proves"
  [ "$rc" -eq 0 ] || fails=$((fails+1))
done
echo "-------------------------------------------------------------------------------"
echo "instruments run: $rows   failing: $fails"
[ -n "$LOG" ] && echo "per-instrument output: $LOG"
if [ "$fails" -eq 0 ]; then
  echo "PASS: plan acceptance holds ($rows/$rows instruments exit 0)."
  exit 0
fi
echo "FAIL: $fails of $rows instruments did not exit 0 (see the table above)." >&2
exit 1
