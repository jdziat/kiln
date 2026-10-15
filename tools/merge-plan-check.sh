#!/usr/bin/env bash
# merge-plan-check.sh — re-measure the load-bearing numbers of
# docs/driver-status/merge-plan.md. Run from the repository ROOT:
#     bash tools/merge-plan-check.sh
# Exits 0 only while every claim still holds. Read-only; runs no build.
set -u
fail=0
ok()   { printf 'ok    %s\n' "$1"; }
bad()  { printf 'FAIL  %s\n' "$1"; fail=1; }
want() { if [ "$2" = "$3" ]; then ok "$1 ($3)"; else bad "$1: want $2, got $3"; fi; }
# A note is neither a pass nor a failure: something this script cannot judge
# because the artifact simply is not in the tree it is running in.
note() { printf 'note  %s\n' "$1"; }

B22=task/phase-1-evidence-docs-driver-sta-f6549b
B78=task/node-registration-glue-drm-rende-61c6f6
# The plan targets one specific commit; kfd-aql moves, so the target is pinned.
PLAN_HEAD=f0282c1

# --- B: the branch-22 conflict ---
# The plan's decision is TAKE THEIRS (blob f3711022): docs/driver-status/phase1.md
# prints output only that copy can produce. So the load-bearing assertions are
# (a) both sides still exist with those blobs, and (b) phase1.md is identical on
# both sides, which is why this one file is the merge's whole tree change.
b22=$(git rev-parse "$B22:tools/check-npu-identity.sh" 2>/dev/null)
want "branch-22 check-npu-identity.sh is still the 5793B 'theirs' blob" \
     f3711022f219a6a12b55bfce55845badd6d03294 "${b22:-ABSENT}"
ours=$(git rev-parse "$PLAN_HEAD:tools/check-npu-identity.sh" 2>/dev/null)
want "plan-target check-npu-identity.sh is the 14166B 'ours' blob" \
     7b2eb3a1abb5c9d508e1a8ff855625e89b320cab "${ours:-ABSENT}"
want "phase1.md is byte-identical at plan-target and branch-22" \
     "$(git rev-parse "$PLAN_HEAD:docs/driver-status/phase1.md" 2>/dev/null)" \
     "$(git rev-parse "$B22:docs/driver-status/phase1.md" 2>/dev/null)"
want "phase1.md documents the 'ko=' form only 'theirs' prints" 1 \
     "$(git show "$B22:tools/check-npu-identity.sh" 2>/dev/null | grep -c 'check-npu-identity: ko=')"
want "the plan-target copy does NOT print that form" 0 \
     "$(git show "$PLAN_HEAD:tools/check-npu-identity.sh" 2>/dev/null | grep -c 'check-npu-identity: ko=')"
# The plan targets a specific HEAD (the live repo is kfd-aql @ f0282c1). These
# two claims are relative to THAT commit, so they are measured against it
# explicitly, not against whatever HEAD is checked out here.
if git rev-parse -q --verify "$PLAN_HEAD" >/dev/null 2>&1; then
  # Count files whose CONTENT in branch 22 differs from the target HEAD (same-blob
  # adds do not count: that is the whole point — they are already landed).
  extra=0
  for f in $(git diff --name-only "$PLAN_HEAD...$B22" 2>/dev/null | grep -v '^\.build/'); do
    a=$(git rev-parse -q --verify "$PLAN_HEAD:$f" 2>/dev/null || echo ABSENT)
    b=$(git rev-parse -q --verify "$B22:$f" 2>/dev/null || echo ABSENT)
    [ "$a" = "$b" ] || extra=$((extra + 1))
  done
  want "branch 22 content-differs from target HEAD in exactly 1 non-.build file" 1 "$extra"
  want "branch 22 is 1 commit ahead of target HEAD" 1 "$(git rev-list --count "$PLAN_HEAD..$B22" 2>/dev/null)"
  want "branch 22 is 77 commits behind target HEAD" 77 "$(git rev-list --count "$B22..$PLAN_HEAD" 2>/dev/null)"
  if [ "$(git rev-parse HEAD)" = "$(git rev-parse "$PLAN_HEAD")" ]; then
    ok "checked-out HEAD is the plan's target f0282c1"
  else
    printf 'note  HEAD here is %s, not the plan target f0282c1 — the step order applies to f0282c1; re-run in the live repo to check it in place\n' "$(git rev-parse --short HEAD)"
  fi
else
  bad "target HEAD f0282c1 not found in this object store"
fi

# --- C: what branch 78 actually lands ---
want "branch 78 does NOT carry amdoss_gpu_nodes.c" 0 \
     "$(git ls-tree -r --name-only "$B78" 2>/dev/null | grep -c 'driver/amdoss_gpu/amdoss_gpu_nodes.c')"
for f in tools/check-node-registration.sh tools/kfd-name-literal.py; do
  if git ls-tree -r --name-only "$B78" 2>/dev/null | grep -qx "$f"; then ok "branch 78 adds $f"; else bad "branch 78 is missing $f"; fi
done
for f in driver/amdoss_gpu/amdoss_gpu_drv.c driver/amdoss_gpu/amdoss_gpu.h driver/amdoss_gpu/amdoss_gpu_drm.c driver/amdoss_gpu/amdoss_gpu_kfd.c; do
  if git diff --name-only "HEAD...$B78" 2>/dev/null | grep -qx "$f"; then ok "branch 78 modifies $f"; else bad "branch 78 does not modify $f"; fi
done

# --- D: landing order / ahead-behind ---
head=$(git rev-parse HEAD)
mb78=$(git merge-base HEAD "$B78" 2>/dev/null)
if [ "$mb78" = "$head" ]; then
  ok "branch 78 fast-forwards this HEAD (merge-base = HEAD)"
else
  # Only the BRANCH side and the merge-base are stable: kfd-aql grows as merges
  # land, so HEAD-ahead is reported, never asserted.
  ba=$(git rev-list --count "HEAD..$B78" 2>/dev/null)
  printf 'note  branch 78 is %s commits ahead of this HEAD; the stable number is 3 above its base\n' "$ba"
  want "branch 78 carries exactly 3 commits above its base" 3 \
       "$(git rev-list --count "$(git rev-parse "$PLAN_HEAD")..$B78" 2>/dev/null)"
  mb=$(git merge-base HEAD "$B78" 2>/dev/null)
  want "branch 78's merge-base is still f0282c1" "$(git rev-parse "$PLAN_HEAD")" "$mb"
  n=$(git rev-list --count "$(git rev-parse "$PLAN_HEAD")..HEAD" 2>/dev/null)
  printf 'note  HEAD is %s commits ahead of the branch-78 base; this grows as kfd-aql moves\n' "$n"
fi

# --- staged node glue (present in the live repo; absent in a fresh worktree) ---
# The trio may be staged, already committed, or (in a fresh worktree) neither.
# All three states are legitimate; what must never drift is the blob.
want "node-glue nodes.c has blob 0e9daafc wherever it lives" \
     0e9daafc1fd06fce935729a1d59ec90a4b16556a \
     "$(git rev-parse -q --verify HEAD:driver/amdoss_gpu/amdoss_gpu_nodes.c 2>/dev/null \
        || git ls-files -s -- driver/amdoss_gpu/amdoss_gpu_nodes.c | awk '{print $2}' \
        || echo ABSENT)"
if git rev-parse -q --verify HEAD:driver/amdoss_gpu/amdoss_gpu_nodes.c >/dev/null 2>&1; then
  ok "node glue is committed at HEAD — item 2 is done, do not repeat it"
elif git diff --cached --name-only 2>/dev/null | grep -q 'driver/amdoss_gpu/amdoss_gpu_nodes.c'; then
  bad "node glue is staged but not committed — run step 2 before merging anything"
else
  bad "node glue is neither staged nor committed here — see the plan's state block"
fi

# --- cleanup ---
# The exact count drifts — kfd-aql is a live branch. The claim the plan makes is
# that the whole .build/ tree is tracked, not a byte count.
nbuild=$(git ls-files .build/ | wc -l)
printf 'note  tracked .build/ files: %s (210 when the plan was measured)\n' "$nbuild"
if [ "$nbuild" -gt 100 ]; then
  ok "the .build/ tree is still tracked wholesale (the plan's recommended untrack has not landed here)"
elif [ "$nbuild" -eq 0 ]; then
  ok "the .build/ tree is untracked (the plan's recommendation landed here)"
  entry=$(find .build -mindepth 1 -print 2>/dev/null | head -1)
  if [ -n "$entry" ] && git check-ignore -q "$entry"; then
    ok "the .build/ ignore rule matches a real entry"
  else
    bad "the .build/ tree is untracked but no ignore rule matches it"
  fi
else
  bad "tracked .build/ is partial: $nbuild (an untrack landed only part-way)"
fi
if git ls-files --error-unmatch PLAN.md >/dev/null 2>&1; then ok "PLAN.md is tracked"; else bad "PLAN.md is not tracked"; fi
if [ -e PLAN.md.yours ]; then bad "PLAN.md.yours is back"; else ok "PLAN.md.yours absent"; fi
if git check-ignore -q PLAN.md.yours; then ok "PLAN.md.yours is ignored"; else bad "PLAN.md.yours is not ignored"; fi
if git ls-files | grep -qx 'tests/fixtures/npu_swiglu_hang.insts.bin'; then ok "SwiGLU hang image is tracked"; else bad "SwiGLU hang image missing"; fi

echo
# --- the part memos: present, and carrying the facts this plan folded in ---
# The plan document and the part memos are artifacts of THIS task, not of the
# repo, so they may simply not be in whatever tree this script is run from. When
# absent that is a NOTE (carry them), never a FAIL: the repo-identity checks
# above are the ones that must hold wherever this script runs.
soft_doc () {
  if [ -f "$1" ]; then ok "plan artifact present: $1"
  else note "plan artifact not in this working tree: $1"; fi
}
soft_doc docs/driver-status/merge-plan.md
soft_doc docs/merge-plan/branch22-conflict.md
soft_doc docs/merge-plan/branch78-node-glue.md
soft_doc docs/merge-plan/landing-order.md
if [ -f docs/merge-plan/branch22-conflict.md ] && \
   grep -q f3711022f219a6a12b55bfce55845badd6d03294 docs/merge-plan/branch22-conflict.md; then
  ok "memo B names the kept copy (theirs, f3711022)"
fi
if [ -f docs/driver-status/merge-plan.md ] && \
   grep -q "keep HEAD's copy" docs/driver-status/merge-plan.md; then
  bad "the plan still says \"keep HEAD's copy\" in section 2 - part B corrected it"
else
  ok "the plan's section 2 does not contradict the part-B finding"
fi

if [ "$fail" -eq 0 ]; then echo "merge-plan-check: OK (all claims still hold)"; else echo "merge-plan-check: FAILED"; fi
exit "$fail"
