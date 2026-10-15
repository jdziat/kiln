#!/usr/bin/env bash
# Assert the working-tree hygiene the project requires:
#   1. no PLAN.md.yours / *.yours path is tracked
#   2. .gitignore carries the rule that keeps them out
#   3. no scratch copy of them is left on disk
#   4. the SwiGLU hang fixture the recovery test reads is present and tracked
#
#   bash tools/check-hygiene.sh
set -u
cd "$(dirname "$0")/.." || exit 1
rc=0

echo "1. tracked scratch plan copies"
hit="$(git ls-files | grep -i 'yours' || true)"
if [ -z "$hit" ]; then echo "   none tracked  OK"; else echo "   TRACKED:"; printf '     %s\n' $hit; rc=1; fi

echo "2. ignore rule"
if git check-ignore -q PLAN.md.yours 2>/dev/null; then echo "   PLAN.md.yours is ignored  OK"; else echo "   .gitignore does not cover PLAN.md.yours"; rc=1; fi

echo "3. scratch copies on disk"
found="$(find . -path ./.git -prune -o -name '*.yours' -print 2>/dev/null | head)"
if [ -z "$found" ]; then echo "   none on disk  OK"; else echo "   PRESENT:"; printf '     %s\n' $found; rc=1; fi

echo "4. SwiGLU recovery fixture"
for f in tests/fixtures/npu_swiglu_hang.pdi tests/fixtures/npu_swiglu_hang.insts.bin; do
	if [ -f "$f" ] && git ls-files --error-unmatch "$f" >/dev/null 2>&1; then
		printf '   %-46s present and tracked  OK\n' "$f"
	else
		printf '   %-46s MISSING or untracked\n' "$f"; rc=1
	fi
done

if [ "$rc" -eq 0 ]; then echo "PASS: hygiene holds."; else echo "FAIL: see the lines above."; fi
exit "$rc"
