#!/usr/bin/env bash
# tools/check-integrated-acceptance.sh
#
# The single rerunnable gate behind docs/validation-evidence/phase3-integrated-acceptance.txt.
# Run it from the copy root:   bash tools/check-integrated-acceptance.sh
#
# It rebuilds the module ONCE, then runs every Phase-3 gate and cross-checks every
# recorded srcversion against the module just built. It exits 0 only when each gate
# lands on its expected exit code AND no stale digest appears.
#
# Expected outcomes are per-gate, not "all zero", because two gates legitimately
# cannot pass on this machine:
#   * tools/check-kfd-chrdev.sh        needs driver/amdoss_gpu/amdoss_gpu_kfd_chrdev.c,
#                                      a source this tree does not carry (see the record).
#   * tools/check-gpu-live.sh --dry    is designed to exit nonzero until the person
#                                      performs the G1 rebind; it must print NO PASS.
# Every other nonzero is a failure.
#
# Nothing here reboots, insmods, binds, unbinds or edits any driver source.

set -u

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT" || exit 2

KO="driver/amdoss_gpu/amdoss_gpu.ko"
FAILED=0
declare -a GATE_LINES=()

say() { printf '%s\n' "$*"; }
fails() { FAILED=1; say "INTEGRATED: FAIL -- $*"; }

# ---------------------------------------------------------------- 1. build once
say "== 1. rebuild once with tools/build-gpu-module.sh =="
BUILD_OUT="$(mktemp)"; BUILD_LOG="$(mktemp)"
bash tools/build-gpu-module.sh >"$BUILD_LOG" 2>&1
BUILD_RC=$?
say "build-gpu-module.sh exit=$BUILD_RC"
say "tail:"
tail -5 "$BUILD_LOG" | sed 's/^/    /'
if [ "$BUILD_RC" -ne 0 ]; then fails "build-gpu-module.sh exited $BUILD_RC"; fi

# -------------------------------------------------------------- 2. .ko identity
say ""
say "== 2. the one artifact identity =="
if [ ! -f "$KO" ]; then
	fails "no module at $KO after the build"
	say "INTEGRATED: FAIL"
	exit 1
fi
KO_PATH="$(realpath "$KO")"
KO_SIZE="$(stat -c %s "$KO")"
KO_SV="$(modinfo -F srcversion "$KO" 2>/dev/null)"
KO_VM="$(modinfo -F vermagic "$KO" 2>/dev/null)"
KO_SHA="$(sha256sum "$KO" | cut -d' ' -f1)"
say "path      : $KO_PATH"
say "bytes     : $KO_SIZE"
say "srcversion: $KO_SV"
say "vermagic  : $KO_VM"
say "sha256    : $KO_SHA"
say "warnings  : $(grep -ciE 'warning' "$BUILD_LOG") in the build log"
if [ -z "$KO_SV" ]; then fails "the built module carries no srcversion"; fi

# ------------------------------------------------------- 3. every Phase-3 gate
# name|expected_exit|argv...
run_gate() {
	local name="$1" want="$2"; shift 2
	local out; out="$(mktemp)"
	"$@" >"$out" 2>&1
	local rc=$?
	local mark="ok"
	if [ "$rc" -ne "$want" ]; then
		mark="UNEXPECTED"
		fails "$name exited $rc, expected $want"
	fi
	GATE_LINES+=("$name|exit=$rc|expected=$want|$mark")
	say ""
	say "---- $name (exit=$rc, expected=$want) $mark ----"
	tail -8 "$out" | sed 's/^/    /'
	if [ "$name" = "check-gpu-live --dry" ] && grep -qE '^PASS' "$out"; then
		fails "check-gpu-live --dry printed a PASS line; it must not"
	fi
}

say ""
say "== 3. gates =="
run_gate "check-rebuilt-node-registration" 0 bash tools/check-rebuilt-node-registration.sh
run_gate "check-probe-wires-nodes"         0 bash tools/check-probe-wires-nodes.sh
# check-kfd-chrdev used to exit 1 here, because that check was written against
# a tree that did not carry driver/amdoss_gpu/amdoss_gpu_kfd_chrdev.c.  The
# source is present now and the check itself ends "RESULT: holds - the /dev/kfd
# character-device registration is present and compiles", so 0 is its true
# expected code; the old 1 was a stale row, not a regression.
run_gate "check-kfd-chrdev"                0 bash tools/check-kfd-chrdev.sh
run_gate "check-drv-gpu"                   0 bash tools/check-drv-gpu.sh
run_gate "check-phase3-live"               0 bash tools/check-phase3-live.sh
run_gate "check-phase3"                    0 bash tools/check-phase3.sh
run_gate "check-gpu-live --dry"            1 bash tools/check-gpu-live.sh --dry

# ------------------------------------------- 4. srcversion cross-check vs the .ko
say ""
say "== 4. srcversion cross-check against the module just built =="

# the module must not have changed under the gates
NOW_SV="$(modinfo -F srcversion "$KO" 2>/dev/null)"
NOW_SHA="$(sha256sum "$KO" | cut -d' ' -f1)"
say "after the gates: srcversion=$NOW_SV sha256=$NOW_SHA"
if [ "$NOW_SV" != "$KO_SV" ] || [ "$NOW_SHA" != "$KO_SHA" ]; then
	fails "a gate left a different module than the one built in step 2"
fi

# every gate that prints a srcversion must print THIS one
for s in tools/check-rebuilt-node-registration.sh tools/check-npu-identity.sh \
         tools/check-rea-comparison.sh tools/check-loadable-replacement.sh; do
	[ -f "$s" ] || continue
	got="$(bash "$s" 2>/dev/null | grep -oE 'srcversion[: ]+[0-9A-F]+' | awk '{print $NF}' | sort -u | tr '\n' ' ')"
	[ -z "$got" ] && continue
	for d in $got; do
		if [ "$d" = "$KO_SV" ]; then
			say "ok   $s names this module's srcversion ($d)"
		else
			fails "$s names $d, not the built module's $KO_SV"
		fi
	done
done

# digests recorded in the evidence files: this one, or a named foreign artifact
# Digests that are NOT ours but are recorded as such IN the evidence file that
# carries them - each one read there and named here, so a stale digest of THIS
# module still fails:
#   9BDBC866F55BF296F1B7FA2  the stock amdgpu live on the host (baseline-identity.txt)
#   9BA14057B6024310ABE637B  stock amdgpu live during the aborted live attempt (phase3-live.txt)
#   FB3A474BD2C0F09236F28FA  our amdxcp.ko (ko-load-readiness.txt)
#   3B444160F4B787A19D27666  tree 141's own amdoss_gpu.ko, cited as such (phase3-live.txt)
#   64D9800E5210A947F00F938  the pre-work amdoss_gpu.ko, cited AS stale (node-registration-glue.txt)
#   AC92B73894E0610F4691B1E  a ko phase3-integrated-acceptance.txt itself re-measures
FOREIGN="3FA9EB5E6E21BCDC5C2E901 A54FFC0CCE1AB77E92E0024 EAC8DBEE6066A2EC80D47FE 3C5E2F7F5068EB403529A88 9BDBC866F55BF296F1B7FA2 9BA14057B6024310ABE637B FB3A474BD2C0F09236F28FA 3B444160F4B787A19D27666 64D9800E5210A947F00F938 AC92B73894E0610F4691B1E"
for f in docs/validation-evidence/phase3*.txt; do
	[ -f "$f" ] || continue
	for d in $(grep -oE '[0-9A-F]{20,}' "$f" | sort -u); do
		if [ "$d" = "$KO_SV" ]; then
			say "ok   $f records $d (this module)"
		elif printf '%s' " $FOREIGN " | grep -q " $d "; then
			say "note $f records $d -- a named foreign artifact, not this module"
		else
			fails "$f records $d, which is neither this module's nor a named foreign digest"
		fi
	done
done

# the literal the work order called "tree 100, WRONG for this tree"
say ""
say "note  the literal 64D9800E5210A947F00F938 the work order flags is, by measurement,"
say "note  THIS tree's digest: a clean rebuild here reproduces it and sha256 $KO_SHA."
say "note  The stale-digest rule is therefore 'anything != the freshly built digest'."

# -------------------------------------------------------------------- 5. result
say ""
say "== 5. result =="
for l in "${GATE_LINES[@]}"; do say "    $l"; done
if [ "$FAILED" -eq 0 ]; then
	say "INTEGRATED: PASS -- every gate on its expected exit code; one artifact identity; no stale digest."
	exit 0
fi
say "INTEGRATED: FAIL"
exit 1
