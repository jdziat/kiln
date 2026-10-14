#!/usr/bin/env bash
# tools/check-status-doc.sh - structural acceptance for
# docs/driver-implementation-status.md: one row per PLAN-driver.md item, every
# gated row names the person decision required, every implemented row carries a
# rerunnable command.  Exits nonzero on the first failed assertion.
set -u
cd "$(dirname "$0")/.." || exit 1
DOC=docs/driver-implementation-status.md
fail=0
say() { printf '%s\n' "$*"; }

[ -f "$DOC" ] || { echo "FAIL: $DOC missing" >&2; exit 1; }
say "doc: $DOC ($(wc -l < "$DOC") lines)"

items="1.1 1.2 1.3 1.4 1.5 1.6 1.7 2.1 2.2 2.3 2.4 2.5 2.6 3.1 3.2 3.3 3.4 3.5 3.6 3.7 4.1 4.2 4.3 4.4 0.1 A B C D"
missing=""
for it in $items; do
    grep -Eq "^\\| *$it \\|" "$DOC" || missing="$missing $it"
done
if [ -n "$missing" ]; then echo "FAIL: rows missing for plan items:$missing" >&2; fail=1
else say "ok: all 29 plan item rows present (Phase 0, 1-4, PLAN-implementation A-D)"; fi

# gated rows = table rows whose status cell is "gated"; each must name the person
if awk '/^\|/ && tolower($0) ~ /\| *gated/ { if (tolower($0) !~ /person/) { print; bad=1 } } END { exit (bad?1:0) }' "$DOC" >/dev/null; then
    say "ok: every gated row names the person decision"
else
    echo "FAIL: a gated row does not name the person decision:" >&2
    awk '/^\|/ && tolower($0) ~ /\| *gated/ && tolower($0) !~ /person/' "$DOC" >&2
    fail=1
fi

# implemented rows = table rows whose status cell says "implemented"
impl=$(awk '/^\|/ && tolower($0) ~ /\| *implemented/' "$DOC" | wc -l)
implwithcmd=$(awk '/^\|/ && tolower($0) ~ /\| *implemented/ && /`/' "$DOC" | wc -l)
if [ "$implwithcmd" -ge "$impl" ] && [ "$impl" -gt 0 ]; then say "ok: all $impl implemented rows carry a command"; else
    echo "FAIL: $impl implemented rows, only $implwithcmd carry a backticked command" >&2; fail=1; fi

if grep -q 'verify-baseline.sh' "$DOC"; then say "ok: verify-baseline.sh cited"; else echo "FAIL: verify-baseline.sh not cited" >&2; fail=1; fi
if grep -q 'driver/PROVENANCE.md' "$DOC"; then say "ok: provenance record cited"; else echo "FAIL: driver/PROVENANCE.md not cited" >&2; fail=1; fi

if [ "$fail" -eq 0 ]; then echo "check-status-doc: OK"; else echo "check-status-doc: FAIL" >&2; fi
exit $fail
