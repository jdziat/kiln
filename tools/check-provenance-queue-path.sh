#!/usr/bin/env bash
# Assert that the provenance record AND the report's own evidence row name all
# four moved queue-path sources. Requirement: PROVENANCE.md must list
# aie2_ctx.c, aie2_ctx_runqueue.c, aie2_message.c and aie2_hwctx.c.
#
#   bash tools/check-provenance-queue-path.sh
set -u
cd "$(dirname "$0")/.." || exit 1
PROV=driver/PROVENANCE.md
REPORT=REPORT-driver.md
FILES="aie2_ctx.c aie2_ctx_runqueue.c aie2_message.c aie2_hwctx.c"
rc=0

echo "provenance record: $PROV"
for f in $FILES; do
	n="$(grep -cF -- "$f" "$PROV")"
	if [ "$n" -gt 0 ]; then printf '  %-22s %s occurrence(s)  OK\n' "$f" "$n"
	else printf '  %-22s MISSING\n' "$f"; rc=1; fi
done

echo "report evidence row: $REPORT (item 2.4)"
row="$(grep -m1 '2.4 Moved files named in the provenance record' "$REPORT")"
if [ -z "$row" ]; then echo "  item 2.4 row not found"; rc=1
else
	for f in $FILES; do
		case "$row" in
			*"$f"*) printf '  %-22s named in the row  OK\n' "$f";;
			*)       printf '  %-22s NOT named in the row\n' "$f"; rc=1;;
		esac
	done
fi

if [ "$rc" -eq 0 ]; then
	echo "PASS: all four moved queue-path sources are named in both places."
else
	echo "FAIL: see the lines above."
fi
exit "$rc"
