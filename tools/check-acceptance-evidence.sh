#!/usr/bin/env bash
# tools/check-acceptance-evidence.sh
# Acceptance check for t-ugiyy6 (part C acceptance evidence).
#
# Exits 0 only if docs/validation-evidence/replacement-acceptance.txt exists and
# is non-empty AND cites each of verify-baseline, check-phase3 and check-phase4
# with an RC beside it. Dependency-free: no build, no hardware, no network.
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DOC="$HERE/docs/validation-evidence/replacement-acceptance.txt"
fail() { echo "FAIL: $*"; exit 1; }

[ -f "$DOC" ] || fail "doc does not exist: $DOC"
[ -s "$DOC" ] || fail "doc is empty: $DOC"

for inst in verify-baseline.sh check-phase3.sh check-phase4.sh; do
    grep -q -- "$inst" "$DOC" || fail "doc does not cite $inst"
done

rcrows="$(grep -c -E '^[[:space:]]*RC[[:space:]]*:' "$DOC")"
[ "$rcrows" -ge 3 ] || fail "doc has only $rcrows RC-bearing row(s), need at least 3"

if grep -q -E '^[[:space:]]*RC[[:space:]]*:[[:space:]]*[1-9]' "$DOC"; then
    grep -qi 'failure' "$DOC" || fail "a non-zero RC appears but is not reported as a failure"
fi

lines="$(sed -n '$=' "$DOC")"
echo "OK: replacement-acceptance.txt ($lines lines); RC-bearing rows: $rcrows; cites verify-baseline.sh, check-phase3.sh, check-phase4.sh"
exit 0
