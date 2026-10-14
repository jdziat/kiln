#!/usr/bin/env bash
# Acceptance check for t-mywsh2 (C1: REA/Hopper stock-vs-replacement comparison).
# Exits 0 only if the comparison doc exists, is non-empty, contains a srcversion
# line, and the raw captures directory is present. Dependency-free.
set -u
DOC=docs/validation-evidence/stock-vs-replacement.md
DIR=docs/validation-evidence/stock-vs-replacement
fail() { echo "FAIL: $*" >&2; exit 1; }

[ -f "$DOC" ] || fail "$DOC does not exist"
[ -s "$DOC" ] || fail "$DOC is empty"
grep -q 'srcversion' "$DOC" || fail "$DOC has no srcversion line"
[ -d "$DIR" ] || fail "$DIR does not exist"
ls "$DIR"/*.txt >/dev/null 2>&1 || fail "$DIR has no raw captures"

echo "OK: $DOC ($(wc -l < "$DOC") lines); raw captures: $(ls "$DIR"/*.txt | wc -l) files"
exit 0
