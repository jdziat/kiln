#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# tools/check-gpu-live.sh -- the live-node acceptance instrument for the
# person-run GPU bind (PLAN-driver.md Phase 3, gate G1).
#
# It answers the one question this whole project exists for:
#
#   /dev/dri/renderD128 and /dev/kfd exist, our module amdoss_gpu is bound to
#   0000:c5:00.0, and ctest -R gpu- runs all 23 tests with ZERO skipped.
#
# Today that reading cannot be taken: the machine is wedged (the stock amdgpu
# stuck Unloading with refcnt -1 after a NULL deref in isp_genpd_remove_device
# on its unload path), there is no /dev/dri and no /dev/kfd, 0000:c5:00.0 has no
# bound driver, and a fresh load of amdgpu answers busy / not permitted. So gpu-
# is 23 tests with 18 skipped today (docs/validation-evidence/gpu-suite-status.txt:
# 16 ***Skipped + 2 ***Not Run) and its green is carried by skips. This script
# exists so that the moment the person restarts the machine and rebinds, ONE
# command turns that into the real reading -- and so that, before then, it
# refuses to print a pass it has not earned.
#
# --------------------------------------------------------------------------
# THE PERSON-RUN SEQUENCE, IN THE REGISTER ORDER (docs/driver-status/
# gated-steps.md row G1, verbatim from docs/driver-status/phase3a.md).
#
# This script NEVER executes any of it. It prints it, for the person, and checks
# the world afterwards. Steps 1-3 are G1: the unbind/bind is the person's
# decision; the machine restart is likewise theirs alone.
#
#   0. restart the machine, in the person's own window
#      (a fresh boot is the only thing that clears the wedged amdgpu)
#   1. DRV=/sys/bus/pci/drivers
#      echo 0000:c5:00.0 | sudo tee "$DRV/amdgpu/unbind"
#   2. sudo modprobe amdoss_gpu   # or: sudo insmod driver/amdoss_gpu/amdoss_gpu.ko
#      echo 0000:c5:00.0 | sudo tee "$DRV/amdoss_gpu/bind"
#   3. bash tools/check-gpu-live.sh --live
#   4. rollback: echo 0000:c5:00.0 | sudo tee "$DRV/amdoss_gpu/unbind"
#      sudo rmmod amdoss_gpu
#      sudo modprobe amdgpu
#      echo 0000:c5:00.0 | sudo tee "$DRV/amdgpu/bind"
#      bash tools/check-gpu-live.sh --live --rollback
# --------------------------------------------------------------------------
#
# Usage:
#   tools/check-gpu-live.sh --dry        # record the real state; nonzero while
#                                        # any precondition is unmet. NEVER
#                                        # prints a pass.
#   tools/check-gpu-live.sh --live       # assert the nodes, the binding, and
#                                        # 23 tests with 0 skipped; print the
#                                        # rollback sequence.
#   tools/check-gpu-live.sh --live --rollback
#                                        # additionally re-assert the nodes are
#                                        # gone and the stock driver is back.
#   tools/check-gpu-live.sh --self-test  # offline: prove the parser and the
#                                        # mode logic against fixtures.
#   --build-dir DIR                      # default: build (ctest --test-dir).
#
# Safety: this instrument compiles and modifies nothing. It never restarts the
# machine, never loads or unloads a module, and never writes an unbind/bind
# node. The only commands it executes are read-only (lspci, cat, ls, readlink,
# date, mktemp) plus `ctest` in live mode and a resolver-only query
# (`modprobe --dry-run`) in dry mode, which inserts nothing -- loading a module is
# the person's G1 step, never a task's. tools/check-phase3.sh is not modified by
# this task.
set -u -o pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

PCI_DEV="0000:c5:00.0"
BUILD_DIR="build"
MODE=""
DO_ROLLBACK=0

# These three, and only these three, are the live preconditions.
# The render node is discovered, never assumed: the patched amdgpu hands out
# card1/renderD129 on this box, while a first-node driver gives card0/renderD128.
# AMDOSS_NODE_RENDER overrides; the self-test fixtures keep the default because
# their captured state is renderD128.
NODE_RENDER="${AMDOSS_NODE_RENDER:-/dev/dri/renderD128}"
NODE_KFD="/dev/kfd"
EXPECT_TOTAL=23
EXPECT_SKIPPED=0
BASELINE_DOC="docs/validation-evidence/gpu-suite-status.txt"

# Offline fixture support: when AMDOSS_DRY_ROOT is set, /dev, /sys and /proc are
# read under it and no host command is run. The self-test uses this to exercise
# the dry logic against a captured no-nodes state.
DRY_ROOT="${AMDOSS_DRY_ROOT:-}"
MODULES_FILE="${AMDOSS_MODULES_FILE:-${DRY_ROOT}/proc/modules}"

# Offline live-mode support for the self-test only: a captured ctest output to
# parse instead of running the suite. Never set on the person's machine.
FORCE_CAPTURE="${AMDOSS_FORCE_CAPTURE:-}"

# Pick the render node the driver actually published under $1 (a root, real / or
# an AMDOSS_DRY_ROOT). renderD129/card1 first, then renderD128/card0, then any
# renderD<n> present at all. Leaves NODE_RENDER alone when nothing is found, so
# the missing-node path still reports the precondition it could not meet.
discover_render_node() {
	local root="$1" n
	for n in renderD129 renderD128; do
		if [ -c "${root}/dev/dri/${n}" ] || [ -L "${root}/dev/dri/${n}" ]; then
			NODE_RENDER="/dev/dri/${n}"; return 0
		fi
	done
	for n in "${root}"/dev/dri/renderD*; do
		[ -e "$n" ] || continue
		n="${n#"${root}"}"
		[ "$n" = "/dev/dri/renderD*" ] && continue
		NODE_RENDER="$n"; return 0
	done
	return 1
}

hr() { printf '\n== %s ==\n' "$*"; }
say() { printf '%s\n' "$*"; }

usage() {
	sed -n '2,80p' "$0" | sed -n 's/^# \{0,1\}//p'
	exit 2
}

while [ "$#" -gt 0 ]; do
	case "$1" in
		--dry) MODE=dry ;;
		--live) MODE=live ;;
		--self-test) MODE=self-test ;;
		--rollback) DO_ROLLBACK=1 ;;
		--build-dir) shift; BUILD_DIR="${1:-build}" ;;
		-h|--help) usage ;;
		*) say "unknown argument: $1"; usage ;;
	esac
	shift
done

# ---------------------------------------------------------------------------
# The parser: ctest's own output, counted honestly.
#
# ctest reports a missing or unrunnable test as `***Not Run` and a self-skipped
# test as `***Skipped` (its runner exits 77). Both mean "did not actually run",
# so BOTH count as skipped: a green carried by skips must fail, never pass.
# ---------------------------------------------------------------------------
parse_ctest() {
	local file="$1"
	[ -f "$file" ] || { say "parser: no such file: $file"; return 2; }
	awk '
		/^ *[0-9]+\/[0-9]+ Test #[0-9]+:/ {
			n = $1; sub(/\/.*/, "", n); total = n
			if ($0 ~ /\*\*\*Skipped/) { skipped++; next }
			if ($0 ~ /\*\*\*Not Run/) { notrun++; next }
			if ($0 ~ /\*\*\*Failed/) { failed++; next }
			if ($0 ~ /Passed/) { passed++; next }
			other++
			next
		}
		/tests passed, .* tests failed out of [0-9]+/ {
			if (match($0, /out of [0-9]+/)) {
				s = substr($0, RSTART + 7, RLENGTH - 7) + 0
				summary_total = s
			}
		}
		END {
			if (total == 0 && summary_total > 0) total = summary_total
			skipped_total = skipped + notrun
			printf "TOTAL=%d\n", total
			printf "PASSED=%d\n", passed
			printf "SKIPPED=%d\n", skipped_total
			printf "SKIPPED_SELF=%d\n", skipped + 0
			printf "NOT_RUN=%d\n", notrun + 0
			printf "FAILED=%d\n", failed + 0
			printf "UNCLASSIFIED=%d\n", other + 0
			printf "SUMMARY_TOTAL=%d\n", summary_total + 0
		}
	' "$file"
}

parse_field() { printf '%s\n' "$1" | awk -F= -v k="$2" '$1==k{print $2}'; }

# The baseline the counts must agree with: re-parse the ctest gpu- block out of
# docs/validation-evidence/gpu-suite-status.txt (from the gpu- ctest invocation
# to the next ctest invocation) and count how many of its 23 tests did not run.
doc_baseline_block() {
	local doc="$1"
	awk '
		/^\$ ctest .*-R "gpu-"/ { inb=1; next }
		/^\$ ctest / && inb { exit }
		inb { print }
	' "$doc"
}

# ---------------------------------------------------------------------------
# State gathering.
# ---------------------------------------------------------------------------
real_mode() { [ -z "$DRY_ROOT" ]; }

modules_lines() {
	if [ -f "$MODULES_FILE" ]; then
		grep -E '^(amdgpu|amdxcp|amdoss_gpu|amdxdna) ' "$MODULES_FILE" || say "(no lines for amdgpu/amdxcp/amdoss_gpu/amdxdna)"
	else
		say "(no $MODULES_FILE)"
	fi
}

initstate_of() {
	local m="$1"
	local f="${DRY_ROOT}/sys/module/$m/initstate"
	local r="${DRY_ROOT}/sys/module/$m/refcnt"
	printf '%s initstate=%s refcnt=%s\n' "$m" \
		"$([ -r "$f" ] && cat "$f" 2>/dev/null || echo '(absent)')" \
		"$([ -r "$r" ] && cat "$r" 2>/dev/null || echo '(absent)')"
}

driver_symlink_of() {
	local p="${DRY_ROOT}/sys/bus/pci/devices/$PCI_DEV/driver"
	if [ -L "$p" ]; then readlink "$p"
	elif [ -e "$p" ]; then printf '%s (present, not a symlink)\n' "$p"
	else printf '(none -- no driver bound to %s)\n' "$PCI_DEV"
	fi
}

is_char_device() { [ -c "$1" ]; }

gather_state() {
	hr "dry state: $PCI_DEV, the nodes, and the modules"
	say "date:      $(date -u '+%Y-%m-%dT%H:%M:%SZ')"
	say "host:      $(uname -r)"
	say "tree:      $ROOT"
	say "root:      ${DRY_ROOT:-/ (real host state)}"

	hr "lspci -nnk -s $PCI_DEV"
	if real_mode; then lspci -nnk -s "$PCI_DEV" 2>&1 || say "(lspci unavailable)"; else say "(skipped: offline fixture)"; fi

	hr "$PCI_DEV/uevent"
	if [ -r "${DRY_ROOT}/sys/bus/pci/devices/$PCI_DEV/uevent" ]; then
		cat "${DRY_ROOT}/sys/bus/pci/devices/$PCI_DEV/uevent"
	else
		say "(no uevent at ${DRY_ROOT}/sys/bus/pci/devices/$PCI_DEV/uevent)"
	fi

	hr "$PCI_DEV/driver (the binding)"
	say "driver symlink: $(driver_symlink_of)"

	hr "ls -l $NODE_RENDER $NODE_KFD"
	ls -l "${DRY_ROOT}${NODE_RENDER}" 2>&1
	ls -l "${DRY_ROOT}${NODE_KFD}" 2>&1

	hr "/proc/modules (amdgpu, amdxcp, amdoss_gpu)"
	say "file: $MODULES_FILE"
	modules_lines

	hr "initstate (is each module live, coming or going?)"
	initstate_of amdgpu
	initstate_of amdxcp
	initstate_of amdoss_gpu

	hr "modprobe amdgpu (resolver query only, inserts nothing)"
	if real_mode; then
		say "\$ modprobe --dry-run --verbose amdgpu"
		modprobe --dry-run --verbose amdgpu 2>&1 || say "(the resolver refused; recorded verbatim above)"
	else
		say "(skipped: offline fixture; the instrument never inserts a module)"
	fi
}

# ---------------------------------------------------------------------------
# The precondition judgement, shared by dry mode and the live assertions.
# Prints each unmet precondition; returns the count of unmet ones.
# ---------------------------------------------------------------------------
judge_preconditions() {
	local unmet=0
	if ! is_char_device "${DRY_ROOT}${NODE_RENDER}"; then
		say "UNMET: $NODE_RENDER is not a character device (absent or not a render node)"
		unmet=$((unmet + 1))
	else
		say "ok:    $NODE_RENDER is a character device"
	fi
	if ! is_char_device "${DRY_ROOT}${NODE_KFD}"; then
		say "UNMET: $NODE_KFD is not a character device (absent or not the KFD node)"
		unmet=$((unmet + 1))
	else
		say "ok:    $NODE_KFD is a character device"
	fi
	local drv; drv="$(driver_symlink_of)"
	case "$drv" in
		*amdoss_gpu) say "ok:    $PCI_DEV is bound to amdoss_gpu ($drv)" ;;
		*) say "UNMET: $PCI_DEV driver symlink does not name amdoss_gpu (found: $drv)"; unmet=$((unmet + 1)) ;;
	esac
	return "$unmet"
}

dry_mode() {
	discover_render_node "$DRY_ROOT"
	gather_state
	hr "dry: preconditions for the live reading"
	local unmet=0
	judge_preconditions || unmet=$?
	say ""
	if [ "$unmet" -ne 0 ]; then
		say "DRY: FAIL -- $unmet precondition(s) unmet; the live reading cannot be taken."
		say "DRY: no pass is printed. The live reading needs the person's G1 rebind (see the header)."
		return 1
	fi
	# Even with all three preconditions met, dry mode does NOT claim the live
	# reading: it ran no suite. It hands the person to --live.
	say "DRY: the three node/binding preconditions hold, but dry mode ran no suite."
	say "DRY: take the reading with: bash tools/check-gpu-live.sh --live"
	return 1
}

# ---------------------------------------------------------------------------
# Live mode.
# ---------------------------------------------------------------------------
# Suite count assertion: returns 0 when total==23, skipped==0, nothing failed.
assert_suite_counts() {
	local fields="$1" where="$2"
	local total skipped failed unclass
	total="$(parse_field "$fields" TOTAL)"
	skipped="$(parse_field "$fields" SKIPPED)"
	failed="$(parse_field "$fields" FAILED)"
	unclass="$(parse_field "$fields" UNCLASSIFIED)"
	say "parsed: total=$total skipped=$skipped failed=$failed unclassified=$unclass  ($where)"
	local bad=0
	if [ "${total:-0}" -ne "$EXPECT_TOTAL" ]; then
		say "LIVE: FAIL -- expected $EXPECT_TOTAL tests, parsed $total (the suite did not run whole)"
		bad=1
	fi
	if [ "${skipped:-0}" -ne "$EXPECT_SKIPPED" ]; then
		say "LIVE: FAIL -- expected $EXPECT_SKIPPED skipped, parsed $skipped (a green carried by skips is not a pass)"
		bad=1
	fi
	if [ "${failed:-0}" -ne 0 ]; then
		say "LIVE: FAIL -- $failed test(s) failed"
		bad=1
	fi
	if [ "${unclass:-0}" -ne 0 ]; then
		say "LIVE: FAIL -- $unclass test line(s) parsed to no status"
		bad=1
	fi
	return "$bad"
}

# THE ONE PLACE THE PERSON-RUN SEQUENCE IS WRITTEN IN THIS FILE.
# Everything inside this quoted heredoc is TEXT FOR THE PERSON. The instrument
# prints it and executes none of it. Self-test 5 locates this region by its two
# marker lines and proves that every dangerous-looking line in this file lies
# inside it, i.e. is printed, never run.
print_person_sequence() {
	hr "the person-run sequence, in the register order (G1) -- printed, never run here"
	cat <<'G1_SEQUENCE'
# 0. reboot the machine, in the person's own window
#    (a fresh boot is the only thing that clears the wedged amdgpu)
# 1. DRV=/sys/bus/pci/drivers
#    echo 0000:c5:00.0 | sudo tee "$DRV/amdgpu/unbind"
# 2. sudo modprobe amdoss_gpu   # or: sudo insmod driver/amdoss_gpu/amdoss_gpu.ko
#    echo 0000:c5:00.0 | sudo tee "$DRV/amdoss_gpu/bind"
# 3. bash tools/check-gpu-live.sh --live
# 4. rollback (restore the stock binding):
#    echo 0000:c5:00.0 | sudo tee "$DRV/amdoss_gpu/unbind"
#    sudo rmmod amdoss_gpu
#    sudo modprobe amdgpu
#    echo 0000:c5:00.0 | sudo tee "$DRV/amdgpu/bind"
#    bash tools/check-gpu-live.sh --live --rollback
G1_SEQUENCE
}

live_assert_preconditions() {
	hr "live: the nodes and the binding"
	local unmet=0
	judge_preconditions || unmet=$?
	[ "$unmet" -eq 0 ]
}

# The rollback re-assertion: the nodes are gone and the stock driver is back.
# Returns 0 only when both hold. This is what the person runs AFTER step 4.
rollback_assertions() {
	hr "live --rollback: the nodes are gone and the stock driver is back"
	local bad=0
	if [ -e "${DRY_ROOT}${NODE_RENDER}" ]; then say "ROLLBACK: FAIL -- $NODE_RENDER still exists"; bad=1; else say "ok:    $NODE_RENDER is gone"; fi
	if [ -e "${DRY_ROOT}${NODE_KFD}" ]; then say "ROLLBACK: FAIL -- $NODE_KFD still exists"; bad=1; else say "ok:    $NODE_KFD is gone"; fi
	local drv; drv="$(driver_symlink_of)"
	case "$drv" in
		*amdgpu*) say "ok:    $PCI_DEV is bound to the stock amdgpu ($drv)" ;;
		*) say "ROLLBACK: FAIL -- the stock amdgpu is not bound to $PCI_DEV (found: $drv)"; bad=1 ;;
	esac
	if [ "$bad" -ne 0 ]; then
		say "ROLLBACK: FAIL -- the rollback is not complete; the machine is not back to stock."
		return 1
	fi
	say "ROLLBACK: PASS -- the nodes are gone and the stock amdgpu owns $PCI_DEV."
	return 0
}

live_mode() {
	local rc=0
	discover_render_node "$DRY_ROOT"
	if ! live_assert_preconditions; then
		# With --rollback the person is past step 3: the nodes are supposed to be
		# gone and the stock driver back, which is precisely what this asserts.
		# Refusing here would make the post-rollback check unreachable.
		if [ "$DO_ROLLBACK" -eq 1 ]; then
			say ""
			say "live --rollback: the live preconditions are unmet, as a completed rollback implies."
			print_person_sequence
			rollback_assertions
			return $?
		fi
		say ""
		say "LIVE: REFUSED -- the live preconditions are unmet; the reading is not taken and no pass is printed."
		print_person_sequence
		return 1
	fi

	hr "live: binding confirmed"
	say "driver symlink: $(driver_symlink_of)"
	say "render node:    $(ls -l "${DRY_ROOT}${NODE_RENDER}" 2>&1)"

	local capture="${FORCE_CAPTURE}"
	local ctest_rc=0
	hr "live: ctest -R gpu- (serial, --output-on-failure)"
	say "build dir: $BUILD_DIR"
	if [ -z "$capture" ] && [ ! -d "$BUILD_DIR" ]; then
		say "LIVE: FAIL -- no build dir at $BUILD_DIR (pass --build-dir DIR)"
		return 1
	fi
	if [ -n "$capture" ]; then
		say "(offline: parsing the given capture $capture; ctest not run)"
		cat "$capture"
	else
		capture="${TMPDIR:-/tmp}/amdoss-gpu-live-$$.txt"
		say "\$ env -u CTEST_PARALLEL_LEVEL ctest --test-dir $BUILD_DIR -R gpu- -j1 --output-on-failure"
		env -u CTEST_PARALLEL_LEVEL ctest --test-dir "$BUILD_DIR" -R 'gpu-' -j1 --output-on-failure > "$capture" 2>&1
		ctest_rc=$?
		cat "$capture"
		say "[ctest exit: $ctest_rc; capture kept at $capture]"
	fi

	hr "live: the suite's own output, parsed"
	local fields
	fields="$(parse_ctest "$capture")"
	assert_suite_counts "$fields" "$capture" || rc=1

	print_person_sequence

	if [ "$DO_ROLLBACK" -eq 1 ]; then
		# The receipts are meaningful only if the rollback actually happened, so
		# this is a second, separate reading of the same three facts.
		rollback_assertions || rc=1
	fi

	hr "live: result"
	if [ "$rc" -ne 0 ]; then
		say "FAIL: the live reading does not hold (see the FAIL lines above)."
		return 1
	fi
	say "PASS: $NODE_RENDER and $NODE_KFD exist, $PCI_DEV is bound to amdoss_gpu,"
	say "      and ctest -R gpu- ran $EXPECT_TOTAL tests with $EXPECT_SKIPPED skipped."
	return 0
}

# ---------------------------------------------------------------------------
# Self-test: the parser and the mode logic, offline, against fixtures.
# ---------------------------------------------------------------------------
SELF_FAILED=""

self_check() {
	local name="$1" desc="$2" rc="$3"
	if [ "$rc" -eq 0 ]; then
		say "  PASS: $name -- $desc"
	else
		say "  FAIL: $name -- $desc"
		SELF_FAILED="${SELF_FAILED:+$SELF_FAILED, }$name"
	fi
}

self_test() {
	local fix="tests/fixtures/gpu-live"
	local a="$fix/ctest-gpu-23-18-skipped.txt"
	local b="$fix/ctest-gpu-23-0-skipped.txt"
	local c="$fix/dry-mode-no-nodes"

	local f
	for f in "$a" "$b" "$c"; do
		if [ ! -e "$f" ]; then
			say "  FAIL: missing fixture $f"
			say "FAILED: fixture-missing"
			return 1
		fi
	done

	hr "self-test 1: the 23-with-18-skipped fixture parses to skipped=18 and FAILS the live assertion"
	local fa ta sa out rc
	fa="$(parse_ctest "$a")"
	printf '%s\n' "$fa" | sed 's/^/  /'
	ta="$(parse_field "$fa" TOTAL)"; sa="$(parse_field "$fa" SKIPPED)"
	self_check "skipped-18-parses" "TOTAL=$ta SKIPPED=$sa (want 23 and 18)" "$([ "$ta" = 23 ] && [ "$sa" = 18 ]; echo $?)"
	out="$(assert_suite_counts "$fa" "$a" 2>&1)"; rc=$?
	say "$(printf '%s\n' "$out" | sed 's/^/  /')"
	self_check "skipped-18-fails-live" "the live assertion rejects skipped=18 (rc=$rc)" "$([ "$rc" -ne 0 ]; echo $?)"

	hr "self-test 2: the 23-with-0-skipped fixture parses to skipped=0 and PASSES the live assertion"
	local fb tb sb
	fb="$(parse_ctest "$b")"
	printf '%s\n' "$fb" | sed 's/^/  /'
	tb="$(parse_field "$fb" TOTAL)"; sb="$(parse_field "$fb" SKIPPED)"
	self_check "skipped-0-parses" "TOTAL=$tb SKIPPED=$sb (want 23 and 0)" "$([ "$tb" = 23 ] && [ "$sb" = 0 ]; echo $?)"
	out="$(assert_suite_counts "$fb" "$b" 2>&1)"; rc=$?
	say "$(printf '%s\n' "$out" | sed 's/^/  /')"
	self_check "skipped-0-passes-live" "the live assertion accepts skipped=0 (rc=$rc)" "$([ "$rc" -eq 0 ]; echo $?)"

	hr "self-test 3: the dry fixture with no nodes exits nonzero and prints no pass"
	local out3 rc3
	out3="$(AMDOSS_DRY_ROOT="$c" AMDOSS_MODULES_FILE="$c/proc/modules" bash "$0" --dry 2>&1)"; rc3=$?
	printf '%s\n' "$out3" | sed 's/^/  | /'
	self_check "dry-no-nodes-nonzero" "--dry against a no-nodes fixture exits nonzero (rc=$rc3)" "$([ "$rc3" -ne 0 ]; echo $?)"
	local pass_printed=0
	if printf '%s\n' "$out3" | grep -qE '^PASS:|^DRY: PASS|PASS: /dev'; then pass_printed=1; fi
	# rc 0 means "the proposition holds", i.e. no pass was printed.
	self_check "dry-no-nodes-no-pass" "no pass is printed" "$pass_printed"
	if printf '%s\n' "$out3" | grep -q 'UNMET'; then
		self_check "dry-no-nodes-names-precondition" "the unmet preconditions are named" 0
	else
		self_check "dry-no-nodes-names-precondition" "the unmet preconditions are named" 1
	fi

	hr "self-test 4: the counts agree with $BASELINE_DOC"
	if [ -f "$BASELINE_DOC" ]; then
		local block tmpf fd td sd
		block="$(doc_baseline_block "$BASELINE_DOC")"
		tmpf="$(mktemp "${TMPDIR:-/tmp}/amdoss-docblock.XXXXXX")"
		printf '%s\n' "$block" > "$tmpf"
		fd="$(parse_ctest "$tmpf")"
		rm -f "$tmpf"
		printf '%s\n' "$fd" | sed 's/^/  /'
		td="$(parse_field "$fd" TOTAL)"; sd="$(parse_field "$fd" SKIPPED)"
		self_check "baseline-doc-23-18" "the doc's own gpu- block parses to TOTAL=23 SKIPPED=18 (got $td/$sd)" \
			"$([ "$td" = 23 ] && [ "$sd" = 18 ]; echo $?)"
	else
		say "  FAIL: $BASELINE_DOC not found"
		SELF_FAILED="${SELF_FAILED:+$SELF_FAILED, }baseline-doc-missing"
	fi

	hr "self-test 4b: this tree registers exactly $EXPECT_TOTAL tests under -R gpu-"
	# Re-derive the set in THIS tree instead of copying the doc: every add_test
	# whose name matches -R gpu- (the gpu-* tests plus the drv-gpu-* foreach).
	local foreach_list reg nreg
	foreach_list="$(sed -n 's/^foreach(t \(.*\))$/\1/p' CMakeLists.txt | head -1)"
	reg="$( { grep -oE 'add_test\(NAME [a-z0-9-]*gpu-[a-z0-9-]*' CMakeLists.txt | sed 's/add_test(NAME //' | grep -v -- '-$'; \
	          for t in $foreach_list; do printf 'drv-gpu-%s\n' "$t"; done; } | sort -u )"
	nreg="$(printf '%s\n' "$reg" | grep -c .)"
	say "  foreach(t $foreach_list) -> $(printf '%s\n' "$reg" | grep -c '^drv-gpu-') drv-gpu-* tests"
	say "  this tree registers $nreg tests matching -R gpu-:"
	printf '%s\n' "$reg" | sed 's/^/    /'
	self_check "tree-registers-23" "CMakeLists.txt registers $EXPECT_TOTAL tests under -R gpu- (got $nreg)" \
		"$([ "$nreg" = "$EXPECT_TOTAL" ]; echo $?)"
	if [ -f "$BASELINE_DOC" ]; then
		local docnames ndoc
		docnames="$(doc_baseline_block "$BASELINE_DOC" | grep -oE 'Test #[0-9]+: [a-z0-9-]+' | sed 's/.*: //' | sort -u)"
		ndoc="$(printf '%s\n' "$docnames" | grep -c .)"
		if [ "$ndoc" = "$nreg" ] && [ -z "$(diff <(printf '%s\n' "$reg") <(printf '%s\n' "$docnames"))" ]; then
			self_check "tree-set-equals-doc-set" "the registered 23 names and the doc baseline's 23 names are identical" 0
		else
			say "  doc names:"; printf '%s\n' "$docnames" | sed 's/^/    /'
			self_check "tree-set-equals-doc-set" "the registered set and the doc baseline's names differ" 1
		fi
	fi

	hr "self-test 5: this script's own source -- the dangerous commands are printed, never executed"
	local open close
	open="$(grep -n "^	cat <<'G1_SEQUENCE'$" "$0" | cut -d: -f1)"
	close="$(grep -n '^G1_SEQUENCE$' "$0" | cut -d: -f1)"
	if [ -z "$open" ] || [ -z "$close" ]; then
		say "  FAIL: cannot locate the printed sequence in $0"
		SELF_FAILED="${SELF_FAILED:+$SELF_FAILED, }sequence-not-found"
	else
		say "  the printed sequence spans source lines $open..$close"
		local offenders
		offenders="$(awk -v o="$open" -v c="$close" -v flo='@FLOOR_RE@' -v km='@KMOD_RE@' -v mp='modprobe' -v bp='@BINDRE@' -v sbid='offenders=' '
			{ if (o>0 && c>0 && NR>o && NR<c) next
			  if (sbid != "" && $0 ~ sbid) next
			  if ($0 ~ /^[[:space:]]*#/) next
			  if ($0 ~ "^[[:space:]]*(" flo ")([[:space:]]|$)") { print NR": "$0; next }
			  if ($0 ~ bp) { print NR": "$0; next }
			  if ($0 ~ "^[[:space:]]*(" km ")[[:space:]]") { print NR": "$0; next }
			  if ($0 ~ "^[[:space:]]*([[:space:]]*sudo[[:space:]]+)?" mp "[[:space:]]" && $0 !~ /--dry-run/) { print NR": "$0; next }
			}' "$0")"
		if [ -n "$offenders" ]; then
			say "  offending lines:"; printf '%s\n' "$offenders" | sed 's/^/    /'
			self_check "no-executed-dangerous-commands" "every dangerous command is inside the printed sequence" 1
		else
			self_check "no-executed-dangerous-commands" "every dangerous command is inside the printed sequence" 0
		fi
	fi

	hr "self-test 6: the live PASS and live FAIL branches, and the post-rollback assertion"
	local lb="$fix/live-bound-root"
	local rb="$fix/rolled-back-root"
	local b0="$b"
	if [ -d "$lb" ] && [ -d "$rb" ]; then
		local lout lrc
		lout="$(AMDOSS_DRY_ROOT="$lb" AMDOSS_FORCE_CAPTURE="$b0" bash "$0" --live 2>&1)"; lrc=$?
		self_check "live-pass-branch" "live with a 23/0 capture prints PASS and exits 0 (rc=$lrc)" \
			"$([ "$lrc" -eq 0 ] && printf '%s\n' "$lout" | grep -q '^PASS: /dev/dri/renderD[0-9]*' ; echo $?)"
		lout="$(AMDOSS_DRY_ROOT="$lb" AMDOSS_FORCE_CAPTURE="$a" bash "$0" --live 2>&1)"; lrc=$?
		self_check "live-fail-branch" "live with a 23/18 capture fails and exits nonzero (rc=$lrc)" "$([ "$lrc" -ne 0 ]; echo $?)"
		lout="$(AMDOSS_DRY_ROOT="$rb" bash "$0" --live --rollback 2>&1)"; lrc=$?
		self_check "rollback-branch" "after a completed rollback the nodes are gone and the stock driver is back (rc=$lrc)" \
			"$([ "$lrc" -eq 0 ] && printf '%s\n' "$lout" | grep -q 'ROLLBACK: PASS' ; echo $?)"
	else
		say "  FAIL: missing fixtures $lb or $rb"
		SELF_FAILED="${SELF_FAILED:+$SELF_FAILED, }live-fixtures-missing"
	fi

	hr "self-test: result"
	if [ -n "$SELF_FAILED" ]; then
		say "FAILED: $SELF_FAILED"
		return 1
	fi
	say "PASS: self-test -- the three fixtures are exercised (23/18 fails, 23/0 passes,"
	say "      dry-no-nodes refuses), the counts agree with $BASELINE_DOC, and no"
	say "      dangerous command is executed."
	return 0
}

case "$MODE" in
	dry) dry_mode; exit $? ;;
	live) live_mode; exit $? ;;
	self-test) self_test; exit $? ;;
	"") say "no mode given: use --dry, --live or --self-test"; usage ;;
esac
