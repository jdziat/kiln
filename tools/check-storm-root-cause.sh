#!/usr/bin/env bash
# check-storm-root-cause.sh — exits 0 only if the resolve-storm root cause is gone.
#
# Root cause: .build/ (generated build output) was TRACKED while matching no
# .gitignore rule, so every task landing conflicted over generated files and
# codeaf re-armed automated resolve rounds. Fix: ignore /.build/ and drop it
# from the index (never from disk — tools read those files).
#
# PASS requires BOTH:
#   1. `git ls-files .build` prints nothing (nothing under .build/ is tracked)
#   2. .gitignore ignores a real .build/ entry: `git check-ignore -q .build/<entry>` succeeds
set -u

# Work from the repo that contains this script, so the check is the same run
# from the copy root or from anywhere else.
here=$(cd "$(dirname "$0")" && pwd)
root=$(git -C "$here" rev-parse --show-toplevel 2>/dev/null) || \
  root=$(git rev-parse --show-toplevel 2>/dev/null) || {
    echo "FAIL: not inside a git repository"; exit 1; }
cd "$root" || { echo "FAIL: cannot cd to $root"; exit 1; }

rc=0
tracked=$(git ls-files .build)
if [ -n "$tracked" ]; then
  echo "FAIL: .build/ is still tracked — $(printf '%s\n' "$tracked" | wc -l) path(s):"
  printf '%s\n' "$tracked" | head -5
  rc=1
else
  echo "PASS: git ls-files .build prints nothing (0 tracked paths)"
fi

if [ ! -d .build ]; then
  echo "FAIL: .build/ is not on disk (it must stay: tools read it)"; rc=1
else
  entry=$(find .build -mindepth 1 -print 2>/dev/null | head -1)
  if [ -z "$entry" ]; then
    echo "FAIL: .build/ has no real entry to test the ignore rule against"; rc=1
  elif git check-ignore -q "$entry"; then
    echo "PASS: ignore rule matches a real entry — $(git check-ignore -v "$entry")"
  else
    echo "FAIL: no ignore rule matches $entry"; rc=1
  fi
fi

if [ "$rc" -eq 0 ]; then
  echo "OK: root cause removed (.build/ ignored and untracked, still on disk)"
else
  echo "ROOT CAUSE STILL PRESENT"
fi
exit $rc
