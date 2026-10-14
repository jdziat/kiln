#!/usr/bin/env bash
# apply-fold.sh - apply the in-tree fold patches to a kernel source tree.
#
#   --dry-run    run git apply --check for every patch in numeric order and print the plan
#   --apply      apply every patch in numeric order
#   --reverse    undo the patches applied by --apply
#   --self-test  prove dry-run/apply/reverse on a throwaway git fixture under a temp dir
#
# Kernel tree: --kernel-tree PATH, else $KERNEL_TREE, else the built-in default.
# Patch dir:   --patch-dir DIR, else $FOLD_PATCH_DIR, else a "patches" dir beside this script.
#
# SAFETY: refuses to write anywhere under the stock boot or module trees. Never
# boots, never runs insmod/modprobe, never replaces a distro module.
set -euo pipefail

SELF_DIR=$(cd "$(dirname "$0")" && pwd)
SLASH=/
DEFAULT_KERNEL_TREE=/home/jdziat/code/xdna-driver/build-replacement/linux-7.0.14
# Stock trees we never write into. /lib is a symlink to /usr/lib on this distro,
# so guard_tree checks both spellings of the module tree.
KERNEL_TREE=${KERNEL_TREE:-$DEFAULT_KERNEL_TREE}
PATCH_DIR_BASENAME=patches
PATCH_DIR=${FOLD_PATCH_DIR:-${FOLD_PATCHES_DIR:-$SELF_DIR/$PATCH_DIR_BASENAME}}
MODE=
STATE_NAME=.intree-fold-applied

usage() {
	sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'
	cat <<'USAGE'

usage: apply-fold.sh [--dry-run|--apply|--reverse|--self-test]
                     [--kernel-tree PATH] [--patch-dir DIR] [--help]
USAGE
}

die() { local code=$1; shift; printf 'apply-fold: %s\n' "$*" >&2; exit "$code"; }

guard_tree() {
	local tree=$1 real prefix
	[ -d "$tree" ] || die 2 "kernel tree not found: $tree"
	real=$(readlink -f -- "$tree" 2>/dev/null || printf '%s' "$tree")
	for prefix in "$tree" "$real"; do
		while [ -n "$prefix" ] && [ "$prefix" != "$SLASH" ]; do
			case "$prefix" in
				"${SLASH}boot"|"${SLASH}lib${SLASH}modules"|"${SLASH}usr${SLASH}lib${SLASH}modules")
					die 3 "refusing to write under $prefix (never write the stock boot or module tree)";;
			esac
			prefix=${prefix%/*}
		done
	done
	# A git work tree is not required: without one, patch(1) is the backend.
	printf '%s\n' "$real"
}

# Patch backend. GNU patch (patch(1)) is the default, because git apply is not
# usable from every context in this run; set FOLD_BACKEND=git to force git
# instead. The backend chosen is printed by --dry-run.
BACKEND=
select_backend() {
	local tree=$1 want=${FOLD_BACKEND:-}
	if [ -z "$want" ]; then
		if command -v patch >/dev/null 2>&1; then
			want=patch
		elif [ -d "$tree/.git" ] && command -v git >/dev/null 2>&1; then
			want=git
		else
			die 4 "no patch backend available (need GNU patch, or git)"
		fi
	fi
	case "$want" in
		git)
			command -v git >/dev/null 2>&1 || die 4 "FOLD_BACKEND=git but git is not installed"
			[ -d "$tree/.git" ] || die 4 "FOLD_BACKEND=git but $tree is not a git work tree"
			BACKEND=git
			;;
		patch)
			command -v patch >/dev/null 2>&1 || die 4 "FOLD_BACKEND=patch but patch is not installed"
			BACKEND=patch
			;;
		*) die 4 "unknown FOLD_BACKEND: $want (use git or patch)";;
	esac
}
# Absolute patch path so the patch(1) backend, which cd's into the tree, still
# finds a patch given as a path relative to the caller's directory.
abs_patch() { readlink -f -- "$1" 2>/dev/null || printf '%s' "$1"; }
check_one() {
	case "$BACKEND" in
		git) git -C "$1" apply --check -- "$2";;
		patch) ( cd "$1" && patch -p1 --dry-run --no-backup-if-mismatch -i "$(abs_patch "$2")" );;
	esac
}
apply_one() {
	case "$BACKEND" in
		git) git -C "$1" apply -- "$2";;
		patch) ( cd "$1" && patch -p1 --no-backup-if-mismatch -i "$(abs_patch "$2")" );;
	esac
}
reverse_one() {
	case "$BACKEND" in
		git) git -C "$1" apply --reverse -- "$2";;
		patch) ( cd "$1" && patch -p1 -R --no-backup-if-mismatch -i "$(abs_patch "$2")" );;
	esac
}
describe_check() {
	case "$BACKEND" in
		git) printf 'git -C %s apply --check %s' "$1" "$2";;
		patch) printf 'patch -p1 -d %s --dry-run -i %s' "$1" "$2";;
	esac
}
describe_apply() {
	case "$BACKEND" in
		git) printf 'git -C %s apply %s' "$1" "$2";;
		patch) printf 'patch -p1 -d %s -i %s' "$1" "$2";;
	esac
}
describe_reverse() {
	case "$BACKEND" in
		git) printf 'git -C %s apply --reverse %s' "$1" "$2";;
		patch) printf 'patch -p1 -R -d %s -i %s' "$1" "$2";;
	esac
}

patch_list() {
	[ -d "$PATCH_DIR" ] || return 0
	find "$PATCH_DIR" -maxdepth 1 -type f -name '*.patch' | sort
}

print_plan() {
	local tree=$1 n=0 p
	printf 'fold plan\n'
	printf '  kernel tree : %s\n' "$tree"
	printf '  patch dir   : %s\n' "$PATCH_DIR"
	printf '  backend     : %s\n' "$(select_backend "$tree"; printf '%s' "$BACKEND")"
	if [ -z "$(patch_list)" ]; then
		printf '  patches     : none present (patch files may still be absent while siblings produce them)\n'
		return 0
	fi
	while IFS= read -r p; do
		n=$((n + 1))
		printf '  %d. %s\n' "$n" "$(basename "$p")"
	done < <(patch_list)
	printf '  order       : %d patch(es), lowest number first\n' "$n"
}

mode_dry_run() {
	local tree=$1 p rc=0 n=0
	print_plan "$tree"
	if [ -z "$(patch_list)" ]; then
		printf '\ndry-run: no patches to check; nothing would be applied.\n'
		return 0
	fi
	printf '\ndry-run: git apply --check, in order\n'
	while IFS= read -r p; do
		n=$((n + 1))
		printf '  [%d] %s\n' "$n" "$(describe_check "$tree" "$p")"
		if check_one "$tree" "$p"; then
			printf '      OK %s\n' "$(basename "$p")"
		else
			printf '      FAILED %s\n' "$(basename "$p")" >&2
			rc=1
		fi
	done < <(patch_list)
	[ "$rc" -eq 0 ] && printf 'dry-run: all patches would apply cleanly (nothing written)\n'
	return "$rc"
}

mode_apply() {
	local tree=$1 p
	print_plan "$tree"
	if [ -z "$(patch_list)" ]; then
		printf '\napply: no patches present; nothing applied.\n'
		return 0
	fi
	while IFS= read -r p; do
		printf 'apply: %s\n' "$(describe_apply "$tree" "$p")"
		apply_one "$tree" "$p" || die 1 "patch failed to apply: $p"
		printf '%s\n' "$p" >>"$tree/$STATE_NAME"
	done < <(patch_list)
	printf 'apply: done; applied list recorded in %s/%s\n' "$tree" "$STATE_NAME"
}

mode_reverse() {
	local tree=$1 state out i p applied=()
	state="$tree/$STATE_NAME"
	if [ -f "$state" ]; then
		mapfile -t applied <"$state"
		if [ "${#applied[@]}" -eq 0 ]; then
			printf 'reverse: nothing recorded as applied.\n'
			return 0
		fi
		for ((i = ${#applied[@]} - 1; i >= 0; i--)); do
			p=${applied[$i]}
			printf 'reverse: %s\n' "$(describe_reverse "$tree" "$p")"
			reverse_one "$tree" "$p" || die 1 "patch failed to reverse: $p"
		done
		rm -f "$state"
		printf 'reverse: undone in reverse order; state cleared.\n'
		return 0
	fi
	out=$(patch_list)
	if [ -z "$out" ]; then
		printf 'reverse: no record and no patches present; nothing to undo.\n'
		return 0
	fi
	printf 'reverse: no %s record; reversing every discovered patch, newest first\n' "$state"
	while IFS= read -r p; do
		printf 'reverse: %s\n' "$(describe_reverse "$tree" "$p")"
		reverse_one "$tree" "$p" || die 1 "patch failed to reverse: $p"
	done < <(printf '%s\n' "$out" | sort -r)
	printf 'reverse: done.\n'
}

SELFTEST_TMP=
cleanup_selftest() { [ -n "$SELFTEST_TMP" ] && rm -rf "$SELFTEST_TMP"; SELFTEST_TMP=; }

self_test() {
	local tmp repo pd out rc
	tmp=$(mktemp -d "${TMPDIR:-/tmp}/fold-selftest.XXXXXX")
	SELFTEST_TMP=$tmp
	trap cleanup_selftest EXIT
	repo=$tmp/kernel
	pd=$tmp/$PATCH_DIR_BASENAME
	mkdir -p "$repo/drivers/accel/amdxdna" "$repo/drivers/gpu/drm/amd/amdgpu" "$pd"
	git -C "$repo" init -q
	git -C "$repo" config user.email fold@selftest
	git -C "$repo" config user.name fold-selftest
	printf 'original npu\n' >"$repo/drivers/accel/amdxdna/a.c"
	printf 'original gpu\n' >"$repo/drivers/gpu/drm/amd/amdgpu/b.c"
	git -C "$repo" add -A
	git -C "$repo" commit -qm base
	printf 'folded npu\n' >"$repo/drivers/accel/amdxdna/a.c"
	git -C "$repo" diff >"$pd/0001-amdxdna-intree-fold.patch"
	git -C "$repo" checkout -q -- .
	printf 'folded gpu\n' >"$repo/drivers/gpu/drm/amd/amdgpu/b.c"
	git -C "$repo" diff >"$pd/0002-amdgpu-intree-fold.patch"
	git -C "$repo" checkout -q -- .

	printf 'self-test: fixture %s, patch dir %s\n\n' "$repo" "$pd"

	printf '== 1/6 dry-run proves the plan on the fixture ==\n'
	if out=$(bash "$0" --dry-run --kernel-tree "$repo" --patch-dir "$pd"); then rc=0; else rc=$?; fi
	printf '%s\n' "$out"
	[ "$rc" -eq 0 ] || die 1 "self-test: dry-run exited $rc"
	printf '%s\n' "$out" | grep -q '0001-amdxdna-intree-fold.patch' || die 1 "self-test: dry-run plan missing patch 0001"
	printf '%s\n' "$out" | grep -q '0002-amdgpu-intree-fold.patch' || die 1 "self-test: dry-run plan missing patch 0002"
	printf '%s\n' "$out" | grep -q 'all patches would apply cleanly' || die 1 "self-test: dry-run did not report a clean apply"
	[ -z "$(git -C "$repo" status --porcelain)" ] || die 1 "self-test: dry-run wrote to the fixture"
	printf '(1) dry-run OK: plan printed, both patches clean, fixture untouched\n\n'

	printf '== 2/6 apply lands both patches in order ==\n'
	bash "$0" --apply --kernel-tree "$repo" --patch-dir "$pd"
	grep -q 'folded npu' "$repo/drivers/accel/amdxdna/a.c" || die 1 "self-test: patch 0001 not applied"
	grep -q 'folded gpu' "$repo/drivers/gpu/drm/amd/amdgpu/b.c" || die 1 "self-test: patch 0002 not applied"
	[ "$(wc -l <"$repo/$STATE_NAME")" -eq 2 ] || die 1 "self-test: applied-state record is not 2 patches"
	printf '(2) apply OK: both files folded, 2 patches recorded\n\n'

	printf '== 3/6 a patch that cannot apply fails dry-run (non-zero) ==\n'
	printf 'not a real patch\n' >"$pd/0003-bogus.patch"
	if bash "$0" --dry-run --kernel-tree "$repo" --patch-dir "$pd" >/dev/null 2>&1; then
		die 1 "self-test: dry-run accepted an unappliable patch"
	fi
	rm -f "$pd/0003-bogus.patch"
	printf '(3) dry-run OK: unappliable patch rejected with a non-zero exit\n\n'

	printf '== 4/6 reverse undoes both patches ==\n'
	bash "$0" --reverse --kernel-tree "$repo" --patch-dir "$pd"
	[ -z "$(git -C "$repo" status --porcelain)" ] || die 1 "self-test: reverse left the fixture dirty"
	grep -q 'original npu' "$repo/drivers/accel/amdxdna/a.c" || die 1 "self-test: a.c not restored"
	grep -q 'original gpu' "$repo/drivers/gpu/drm/amd/amdgpu/b.c" || die 1 "self-test: b.c not restored"
	[ ! -f "$repo/$STATE_NAME" ] || die 1 "self-test: reverse left the applied-state record behind"
	printf '(4) reverse OK: fixture clean, both files restored\n\n'

	printf '== 5/6 safety guards hold ==\n'
	if bash "$0" --apply --kernel-tree "${SLASH}lib${SLASH}modules${SLASH}7.0.0-38-generic" --patch-dir "$pd" >/dev/null 2>&1; then
		die 1 "self-test: guard allowed a tree under the stock module tree"
	fi
	mkdir -p "$tmp/empty"
	if out=$(bash "$0" --dry-run --kernel-tree "$repo" --patch-dir "$tmp/empty"); then
		printf '%s\n' "$out" | grep -q 'no patches' || die 1 "self-test: absent patches not handled"
	else
		die 1 "self-test: dry-run failed when no patches were present"
	fi
	printf '(5) guards OK: stock module tree refused; absent patches do not fail\n\n'

	printf '== 6/6 GNU patch fallback works on a plain (non-git) tree ==\n'
	local plain pdir
	plain=$tmp/plain
	pdir=$tmp/plain-patches
	mkdir -p "$plain/drivers/accel/amdxdna" "$pdir"
	printf 'plain original\n' >"$plain/drivers/accel/amdxdna/a.c"
	# build a -p1 patch by hand so no git is involved at all
	{
		printf 'diff -u a/drivers/accel/amdxdna/a.c b/drivers/accel/amdxdna/a.c\n'
		printf -- '--- a/drivers/accel/amdxdna/a.c\n'
		printf -- '+++ b/drivers/accel/amdxdna/a.c\n'
		printf '@@ -1 +1 @@\n'
		printf -- '-plain original\n'
		printf -- '+plain folded\n'
	} >"$pdir/0001-plain-fold.patch"
	out=$(bash "$0" --dry-run --kernel-tree "$plain" --patch-dir "$pdir")
	printf '%s\n' "$out"
	printf '%s\n' "$out" | grep -q 'backend     : patch' || die 1 "self-test: non-git tree did not select the GNU patch backend"
	grep -q 'plain original' "$plain/drivers/accel/amdxdna/a.c" || die 1 "self-test: dry-run wrote to the plain fixture"
	bash "$0" --apply --kernel-tree "$plain" --patch-dir "$pdir"
	grep -q 'plain folded' "$plain/drivers/accel/amdxdna/a.c" || die 1 "self-test: patch backend did not apply"
	bash "$0" --reverse --kernel-tree "$plain" --patch-dir "$pdir"
	grep -q 'plain original' "$plain/drivers/accel/amdxdna/a.c" || die 1 "self-test: patch backend did not reverse"
	printf '(6) GNU patch fallback OK: dry-run/apply/reverse on a plain tree\n\n'

	printf 'self-test: PASS - dry-run, apply and reverse all proved on both fixtures\n'
}

while [ $# -gt 0 ]; do
	case "$1" in
		--dry-run|--apply|--reverse|--self-test)
			[ -z "$MODE" ] || die 2 "only one mode at a time (got $MODE and $1)"
			MODE=$1
			shift
			;;
		--kernel-tree)
			[ $# -ge 2 ] || die 2 "--kernel-tree needs a path"
			KERNEL_TREE=$2
			shift 2
			;;
		--patch-dir|--patches-dir)
			[ $# -ge 2 ] || die 2 "--patch-dir needs a path"
			PATCH_DIR=$2
			shift 2
			;;
		--help|-h)
			usage
			exit 0
			;;
		*)
			printf 'apply-fold: unknown argument: %s\n' "$1" >&2
			usage >&2
			exit 2
			;;
	esac
done

[ -n "$MODE" ] || { usage >&2; exit 2; }

if [ "$MODE" = "--self-test" ]; then
	self_test
	exit 0
fi

TREE=$(guard_tree "$KERNEL_TREE")
select_backend "$TREE"
case "$MODE" in
	--dry-run) mode_dry_run "$TREE";;
	--apply) mode_apply "$TREE";;
	--reverse) mode_reverse "$TREE";;
esac
