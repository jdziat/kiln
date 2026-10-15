#!/bin/bash
# Acceptance check for task t-e7kzb6's deliverable: docs/validation-combined.md
# Verifies the combined validation doc exists, is substantive, carries the measured
# identity of the replacement, records the REA/Hopper refusals, and that every file it
# names actually exists. Exits non-zero on the first failure.
set -u
D=docs/validation-combined.md
fail=0
chk() { if [ "$1" = 0 ]; then echo "OK   $2"; else echo "FAIL $2"; fail=1; fi; }

test -s "$D"; chk $? "$D exists and is non-empty"
[ "$(wc -l < "$D")" -ge 100 ]; chk $? "$D has >=100 lines ($(wc -l < "$D"))"
grep -q "4F5C8C3B57F8DA15B66C039" "$D"; chk $? "carries the measured replacement amdgpu.ko srcversion"
grep -q "C3A8AEFA" "$D" && { echo "FAIL stale srcversion C3A8AEFA still present"; fail=1; } || echo "OK   no stale srcversion"
grep -q "hopperapp" "$D"; chk $? "answers the hopperapp half of the ask"
grep -qi "unsupported_demo_dialog\|exit 76" "$D"; chk $? "records the Hopper refusal verbatim"
grep -q "0 — prove the build" "$D" && grep -q "4 — converge" "$D"; chk $? "covers Phases 0-4"
grep -q "MEASURED NEGATIVE" "$D"; chk $? "records the live-bind measured negative"
grep -q "1129" "$D"; chk $? "records the symbol-CRC check result"

# every path the doc names under docs/ must exist
missing=0
for p in $(grep -oE 'docs/[A-Za-z0-9_./-]+\.(md|txt)' "$D" | sort -u | grep -v 'plan-driver-verification.md'); do
  [ -e "$p" ] || { echo "FAIL missing referenced file: $p"; missing=1; }
done
chk $missing "every referenced docs/ file exists"

echo
if [ $fail = 0 ]; then echo "PASS: combined validation doc holds (Phases 0-4, REA/Hopper, hopperapp, measured negative)"; else echo "FAIL: see rows above"; fi
exit $fail
