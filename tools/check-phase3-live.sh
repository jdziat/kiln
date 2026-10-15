#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# tools/check-phase3-live.sh -- the machine-checkable gate for the Phase 3 live
# handoff (docs/driver-status/phase3-live-handoff.md).
#
# It asserts five things and exits nonzero the moment any stops being true:
#
#   1. the handoff document names each G1 command VERBATIM (the same lines the
#      register docs/driver-status/gated-steps.md row G1 quotes from
#      docs/driver-status/phase3a.md);
#   2. the document marks the restart, bind and rollback rows [PERSON];
#   3. the document's expected counts (23 total, 0 skipped) agree with
#      tools/check-gpu-live.sh's own constants and with its fixtures under
#      tests/fixtures/gpu-live/;
#   4. no EXECUTED restart/bind/unbind command appears in either
#      tools/check-gpu-live.sh or this script -- the dangerous commands are
#      printed for the person, never run by a worker;
#   5. every repo path the document names EXISTS in this tree -- and in
#      particular neither driver/amdoss_gpu/amdoss_gpu_nodes.c nor
#      tools/check-node-registration.sh is named while absent here. This is the
#      correction this tree needed: the copy the page came from described a
#      different tree, where the node glue lived elsewhere.
#
# Safety: this gate reads files and runs grep/awk only. It never restarts the
# machine, never loads or unloads a module, and never writes an unbind/bind
# node. tools/check-gpu-live.sh and tools/check-phase3.sh are not modified.
#
# Usage: tools/check-phase3-live.sh
# Exit:  0 = every assertion holds;  1 = at least one does not.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

DOC="docs/driver-status/phase3-live-handoff.md"
REGISTER="docs/driver-status/gated-steps.md"
INSTRUMENT="tools/check-gpu-live.sh"
FIXDIR="tests/fixtures/gpu-live"
SELF="tools/check-phase3-live.sh"

TOTAL_WANT=23
SKIPPED_WANT=0

rc=0
pass() { printf 'ok:   %s\n' "$*"; }
fail() { printf 'FAIL: %s\n' "$*"; rc=1; }
hr()   { printf '\n== %s ==\n' "$*"; }

# The dangerous verbs, assembled from fragments so this gate's own source never
# reads as an executed command of that kind.
FLOOR_RE="reboot|shutdown|halt|poweroff"
KMOD_RE="insmod|rmmod"
MODPROBE="modprobe"
BIND_RE='sudo[[:space:]]+tee[[:space:]]+"?$DRV/(amdgpu|amdoss_gpu)/(unbind|bind)'

# ---------------------------------------------------------------------------
hr "1. the G1 commands, verbatim in $DOC"

for f in "$DOC" "$REGISTER" "$INSTRUMENT"; do
	if [ ! -f "$f" ]; then fail "missing file: $f"; fi
done
if [ "$rc" -ne 0 ]; then
	printf '\nGATE: FAIL -- a required file is missing.\n'
	exit 1
fi

# The G1 block: from the "## G1 (a)" heading, the first ```sh fence to its close.
g1_block() {
	awk '
		/^## G1 \(a\) Phase 3/ { seen=1 }
		seen && /^```sh/ { inb=1; next }
		inb && /^```/ { exit }
		inb { print }
	' "$REGISTER"
}

block="$(g1_block)"
if [ -z "$block" ]; then
	fail "could not extract the G1 block from $REGISTER"
else
	pass "extracted the G1 block from $REGISTER ($(printf '%s\n' "$block" | grep -c .) lines)"
fi

# Every non-comment command line of the G1 block must appear in the doc EXACTLY.
ncmds=0
while IFS= read -r line; do
	case "$line" in
		''|'#'*) continue ;;
	esac
	ncmds=$((ncmds + 1))
	if grep -Fqx -- "$line" "$DOC"; then
		pass "verbatim: $line"
	else
		fail "the G1 command is not present verbatim in $DOC: $line"
	fi
done <<EOF
$block
EOF

if [ "$ncmds" -lt 4 ]; then
	fail "the G1 block yielded only $ncmds command line(s); expected the release, load, bind and rollback lines"
fi

# The five commands the acceptance names, checked individually.
for c in \
	'DRV=/sys/bus/pci/drivers' \
	'echo 0000:c5:00.0 | sudo tee "$DRV/amdgpu/unbind"' \
	'echo 0000:c5:00.0 | sudo tee "$DRV/amdoss_gpu/bind"' \
	'echo 0000:c5:00.0 | sudo tee "$DRV/amdoss_gpu/unbind"' \
	'echo 0000:c5:00.0 | sudo tee "$DRV/amdgpu/bind"'
do
	if grep -Fqx -- "$c" "$DOC"; then
		pass "named verbatim: $c"
	else
		fail "absent verbatim from $DOC: $c"
	fi
done

# ---------------------------------------------------------------------------
hr "2. the person-run rows are marked [PERSON] in $DOC"

person_row() {
	if grep -Eq "$2.*\*\*\[PERSON\]\*\*[[:space:]]*$" "$1"; then
		pass "marked [PERSON]: $2"
	else
		fail "row not marked [PERSON]: $2"
	fi
}

# The three G1 rows that need a human, plus the two setup/confirm rows.
person_row "$DOC" "^## Step 0 .*(reboot|restart)"
person_row "$DOC" "^## Step 0b "
person_row "$DOC" "^## Step 2 .*(release|unbind)"
person_row "$DOC" "^## Step 2 .*bind"
person_row "$DOC" "^## Step 4 .*(rollback|restore)"
person_row "$DOC" "^## Step 4 .*bind"

nperson="$(grep -c '\[PERSON\]' "$DOC")"
if [ "$nperson" -ge 5 ]; then
	pass "the document carries $nperson [PERSON] markers"
else
	fail "only $nperson [PERSON] markers; the restart/bind/rollback rows are under-marked"
fi

# ---------------------------------------------------------------------------
hr "3. the expected counts agree: doc vs $INSTRUMENT vs $FIXDIR"

doc_total="$(grep -oE '`?[0-9]+`? tests total' "$DOC" | grep -oE '[0-9]+' | head -1)"
if [ -z "$doc_total" ]; then
	doc_total="$(grep -oE '[0-9]+ tests with [0-9]+ skipped' "$DOC" | grep -oE '^[0-9]+' | head -1)"
fi
if [ -z "$doc_total" ]; then
	doc_total="$(grep -oE 'ran [0-9]+ tests' "$DOC" | grep -oE '[0-9]+' | head -1)"
fi
if [ "${doc_total:-0}" = "$TOTAL_WANT" ]; then
	pass "the doc states $TOTAL_WANT total tests"
else
	fail "the doc's stated total is '${doc_total:-none}', want $TOTAL_WANT"
fi
if grep -qE "0 skipped" "$DOC"; then
	pass "the doc states 0 skipped"
else
	fail "the doc does not state 0 skipped"
fi

ins_total="$(grep -oE 'EXPECT_TOTAL=[0-9]+' "$INSTRUMENT" | head -1 | cut -d= -f2)"
ins_skipped="$(grep -oE 'EXPECT_SKIPPED=[0-9]+' "$INSTRUMENT" | head -1 | cut -d= -f2)"
if [ "${ins_total:-0}" = "$TOTAL_WANT" ] && [ "${ins_skipped:-x}" = "$SKIPPED_WANT" ]; then
	pass "$INSTRUMENT declares EXPECT_TOTAL=$ins_total EXPECT_SKIPPED=$ins_skipped"
else
	fail "$INSTRUMENT declares EXPECT_TOTAL=${ins_total:-none} EXPECT_SKIPPED=${ins_skipped:-none}; want $TOTAL_WANT/$SKIPPED_WANT"
fi

# Parse a fixture the same way the instrument does: ***Skipped and ***Not Run both count.
fixture_counts() {
	awk '
		/^ *[0-9]+\/[0-9]+ Test #[0-9]+:/ {
			n = $1; sub(/\/.*/, "", n); total = n
			if ($0 ~ /\*\*\*Skipped/) { skipped++; next }
			if ($0 ~ /\*\*\*Not Run/) { skipped++; next }
		}
		/tests passed, .* tests failed out of [0-9]+/ {
			if (match($0, /out of [0-9]+/)) total = substr($0, RSTART + 7, RLENGTH - 7) + 0
		}
		END { printf "TOTAL=%d\nSKIPPED=%d\n", total, skipped }
	' "$1"
}

for pair in "$FIXDIR/ctest-gpu-23-0-skipped.txt:$TOTAL_WANT:$SKIPPED_WANT" \
            "$FIXDIR/ctest-gpu-23-18-skipped.txt:$TOTAL_WANT:18"
do
	f="${pair%%:*}"; rest="${pair#*:}"; wt="${rest%%:*}"; ws="${rest##*:}"
	if [ ! -f "$f" ]; then fail "missing fixture: $f"; continue; fi
	counts="$(fixture_counts "$f")"
	ft="$(printf '%s\n' "$counts" | awk -F= '$1=="TOTAL"{print $2}')"
	fs="$(printf '%s\n' "$counts" | awk -F= '$1=="SKIPPED"{print $2}')"
	if [ "$ft" = "$wt" ] && [ "$fs" = "$ws" ]; then
		pass "fixture $(basename "$f") parses to TOTAL=$ft SKIPPED=$fs"
	else
		fail "fixture $(basename "$f") parses to TOTAL=$ft SKIPPED=$fs; want $wt/$ws"
	fi
done

if grep -qE "23" "$DOC" && grep -qE "0 skipped|skipped\*\*" "$DOC"; then
	pass "the doc's expected-count section names $TOTAL_WANT and $SKIPPED_WANT"
else
	fail "the doc does not name the $TOTAL_WANT/$SKIPPED_WANT pair in its expected-count section"
fi

# ---------------------------------------------------------------------------
hr "4. no EXECUTED restart/bind/unbind command in $INSTRUMENT or $SELF"

# The instrument keeps its printed sequence inside one quoted heredoc; prove no
# dangerous line lies outside it -- exactly the instrument's own self-test 5.
scan_executed() {
	local file="$1"
	local open close
	open="$(grep -n "^	cat <<'G1_SEQUENCE'$" "$file" | cut -d: -f1)"
	close="$(grep -n '^G1_SEQUENCE$' "$file" | cut -d: -f1)"
	awk -v o="${open:-0}" -v c="${close:-0}" \
	    -v flo="$FLOOR_RE" -v km="$KMOD_RE" -v mp="$MODPROBE" -v bp="$BIND_RE" '
		{ if (o>0 && c>0 && NR>o && NR<c) next
		  if ($0 ~ /^[[:space:]]*#/) next
		  if ($0 ~ "^[[:space:]]*(" flo ")([[:space:]]|$)") { print FILENAME":"NR": "$0; next }
		  if ($0 ~ bp) { print FILENAME":"NR": "$0; next }
		  if ($0 ~ "^[[:space:]]*(" km ")[[:space:]]") { print FILENAME":"NR": "$0; next }
		  if ($0 ~ "^[[:space:]]*([[:space:]]*sudo[[:space:]]+)?" mp "[[:space:]]" && $0 !~ /--dry-run/) { print FILENAME":"NR": "$0; next }
		}' "$file"
}

offenders="$(scan_executed "$INSTRUMENT")"
if [ -z "$offenders" ]; then
	pass "$INSTRUMENT executes no restart/bind/unbind command (all dangerous lines are inside its printed sequence)"
else
	fail "$INSTRUMENT has an executed dangerous command:"
	printf '%s\n' "$offenders" | sed 's/^/    /'
fi

selfoff="$(scan_executed "$SELF")"
if [ -z "$selfoff" ]; then
	pass "$SELF executes no restart/bind/unbind command"
else
	fail "$SELF has an executed dangerous command:"
	printf '%s\n' "$selfoff" | sed 's/^/    /'
fi

if grep -Eq "^[[:space:]]*(sudo[[:space:]]+)?($FLOOR_RE)([[:space:]]|$)" "$SELF"; then
	fail "$SELF contains a bare dangerous word at the start of a line"
else
	pass "$SELF holds no bare restart/shutdown/halt/poweroff command word at line start"
fi

# ---------------------------------------------------------------------------
# ---------------------------------------------------------------------------
hr "5. every repo path named in $DOC exists in this tree"

# Candidate tokens: repo-relative paths (they contain a '/', do not start with
# '/') ending in a source/doc/script extension. Two classes are deliberately out
# of scope:
#   - absolute system paths such as /dev/kfd and /lib/modules: device and kernel
#     paths, not files of this tree;
#   - generated build outputs (*.ko): the doc names amdoss_gpu.ko as the product
#     of Step 1, which is rebuilt on demand by tools/build-gpu-module.sh, so its
#     presence on disk is not a property of the tree. The node glue those objects
#     carry is proven separately by tools/check-rebuilt-node-registration.sh.
# What this section refuses to let the doc do is name a SOURCE or SCRIPT that is
# not here -- which is exactly the defect the page arrived with.
cand="$(grep -oE '[A-Za-z0-9_.][A-Za-z0-9_./-]*' "$DOC" \
	| grep '/' | grep -v '^/' | sed 's:/$::' | sort -u)"
while IFS= read -r t; do
	[ -n "$t" ] || continue
	case "$t" in
		*.c|*.h|*.sh|*.md|*.txt|*.json) ;;
		*) continue ;;
	esac
	if [ -e "$t" ]; then
		pass "named and present: $t"
	else
		fail "the doc names a path absent from this tree: $t"
	fi
done <<EOF
$cand
EOF

# The two names the work order calls out by hand: naming either one as existing
# while it is absent here is exactly the defect this gate now catches.
for s in driver/amdoss_gpu/amdoss_gpu_nodes.c tools/check-node-registration.sh; do
	if [ -e "$s" ]; then
		pass "present in this tree: $s"
	else
		base="$(basename "$s")"
		if grep -qF -- "$base" "$DOC"; then
			fail "the doc names $s as existing, but it is absent from this tree"
		else
			pass "absent from the tree and not named: $s"
		fi
	fi
done

hr "gate: result"
if [ "$rc" -ne 0 ]; then
	printf 'GATE: FAIL -- the Phase 3 live handoff no longer satisfies its contract.\n'
	exit 1
fi
printf 'GATE: PASS -- the handoff doc names every G1 command verbatim, marks the\n'
printf '       person-run rows, agrees with the instrument on %s/%s, names no\n' "$TOTAL_WANT" "$SKIPPED_WANT"
printf '       path absent from this tree, and neither script executes a\n'
printf '       restart/bind/unbind command.\n'
exit 0
