#!/usr/bin/env bash
# Acceptance check for t-9q6wjt (Part B: REA validation of the replacement GPU module set).
# Exits 0 only if the evidence file exists, is non-empty, and contains a srcversion line,
# a vermagic line and a CRC line.
set -u
DOC=docs/validation-evidence/rea-replacement-module-set.txt
fail() { echo "FAIL: $*" >&2; exit 1; }

[ -f "$DOC" ] || fail "$DOC does not exist"
[ -s "$DOC" ] || fail "$DOC is empty"
grep -q 'srcversion' "$DOC" || fail "$DOC has no srcversion line"
grep -q 'vermagic'   "$DOC" || fail "$DOC has no vermagic line"
grep -q 'CRC'        "$DOC" || fail "$DOC has no CRC line"

echo "OK: $DOC ($(wc -l < "$DOC") lines)"
exit 0
