#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# tools/check-phase3.sh -- the Phase 3 acceptance instrument (PLAN-driver.md
# Phase 3, "own the GPU bring-up").
#
# It answers one question: is the GPU-side bring-up in this tree, as far as it
# can be judged without hardware, complete and green?  Three checks, in order:
#
#   1. tools/build-gpu-module.sh      the loadable module still builds (the
#                                     kernel-side single source of truth);
#   2. tools/check-drv-gpu.sh         every drv-gpu-* logic test builds, runs
#                                     and passes, and NONE is a placeholder;
#   3. tools/test-gpu-module-logic.sh the hardware-independent logic proof.
#
# Exit: 0 only when all three pass.  Nonzero otherwise, naming the failing step.
#
# Safety: this script never touches hardware.  It does not insmod, rmmod, bind
# or unbind a PCI function, and it does not install a module.  build-gpu-module.sh
# only compiles, and the logic tests run as ordinary userspace binaries against
# driver/amdoss_gpu/shim.
#
# Optional: set AMDOSS_PHASE3_BASELINE=1 to also run tools/verify-baseline.sh
# (the userspace baseline gate) as a fourth step.  It is off by default because
# it rebuilds the whole userspace tree; the Phase 3 acceptance runs it once, by
# hand, alongside this script.
set -u -o pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

STEPS_OK=0
STEPS_RUN=0
FAILED=""

hr() { printf '\n== %s ==\n' "$*"; }
bad() { FAILED="${FAILED:+$FAILED, }$1"; }

# run_step <name> <cmd...> : echo the exact command, run it, report the exit.
run_step() {
	local name="$1"; shift
	STEPS_RUN=$((STEPS_RUN + 1))
	hr "step $STEPS_RUN: $name"
	printf '$ %s\n' "$*"
	"$@" 2>&1
	local rc=$?
	printf '[%s: exit %d]\n' "$name" "$rc"
	if [ "$rc" -ne 0 ]; then
		bad "$name"
		return 1
	fi
	STEPS_OK=$((STEPS_OK + 1))
	return 0
}

hr "check-phase3: $ROOT"
printf 'date: %s\n' "$(date -u '+%Y-%m-%dT%H:%M:%SZ')"

# --- 1. the loadable module builds -----------------------------------------
run_step "build-gpu-module" bash tools/build-gpu-module.sh

# --- 2. the drv-gpu logic tests: no placeholders, all green ----------------
# No arguments: check-drv-gpu.sh then covers exactly discovery, address, drm
# and kfd, and fails any of them that is a placeholder.
run_step "check-drv-gpu" bash tools/check-drv-gpu.sh

# --- 3. the hardware-independent logic proof -------------------------------
run_step "test-gpu-module-logic" bash tools/test-gpu-module-logic.sh

# --- optional 4. the userspace baseline gate -------------------------------
if [ "${AMDOSS_PHASE3_BASELINE:-0}" = 1 ]; then
	run_step "verify-baseline" bash tools/verify-baseline.sh
fi

hr "check-phase3: result"
printf 'steps run:  %d\n' "$STEPS_RUN"
printf 'steps ok:   %d\n' "$STEPS_OK"
if [ -n "$FAILED" ]; then
	printf 'FAILED: %s\n' "$FAILED"
	exit 1
fi
printf 'PASS: Phase 3 acceptance holds (%d/%d steps)\n' "$STEPS_OK" "$STEPS_RUN"
exit 0
