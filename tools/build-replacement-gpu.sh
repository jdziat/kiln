#!/usr/bin/env bash
# tools/build-replacement-gpu.sh -- reproducible out-of-tree build of the
# replacement GPU module set (amdgpu + amdxcp) from upstream stable v7.0.14
# sources, against the RUNNING kernel's headers.
#
#   bash tools/build-replacement-gpu.sh
#
# NEVER loads a module, NEVER installs one, NEVER writes into the kernel
# modules tree. Idempotent: a rerun with up-to-date objects is a no-op that
# still exits 0 and still prints PASS.
#
#   env knobs
#     REPLACEMENT_CLONE  absolute path to the upstream v7.0.14 source clone
#     REPLACEMENT_OT     out-of-tree build root inside this repo
#     REPLACEMENT_JOBS   make -j value (default 32)
#     REPLACEMENT_CLEAN  1 = drop previous objects and .ko first (full rebuild)
#
# Build model
# -----------
# The clone is a COMPLETE kernel tree, but it is NOT built as a kernel. Each
# module is built as an external module against the installed headers:
#
#     make -C /lib/modules/$(uname -r)/build M=<ot> \
#          KCFLAGS="-I<clone>/inc1/inc2" modules -j<JOBS>
#
# where <ot> is a two-line build root inside this repo whose
# drivers/gpu/drm/amd is a symlink to <clone>/drivers/gpu/drm/amd, so kbuild
# sees the clone's full source set for amdgpu and amdxcp while the .ko link
# against the RUNNING kernel's Module.symvers CRCs and vermagic.
#
# Why the KCFLAGS shim is load bearing -- do not remove it
# --------------------------------------------------------
# amdgpu_trace.h is force-included by amdgpu_trace_points.c starting from
# /usr/src/linux-headers-<kver>/include/trace/define_trace.h, which resolves
# TRACE_INCLUDE_PATH relative to its OWN directory. Upstream sets
#
#   amdgpu_trace.h  TRACE_INCLUDE_PATH ../../drivers/gpu/drm/amd/amdgpu
#
# so the include becomes .../include/trace/../../drivers/gpu/drm/amd/amdgpu/
# amdgpu_trace.h, i.e. a path under the headers that does not exist, AND the
# literal relative path ../../drivers/gpu/drm/amd/amdgpu/amdgpu_trace.h.
# With dirname <clone>/inc1/inc2 that literal path boots with "../.." to
# <clone> exactly, so it resolves. That is the whole shim:
#
#   -I<clone>/inc1/inc2   +   two empty dirs <clone>/inc1/inc2
#
# Without it the build dies with
#   fatal error: ../../drivers/gpu/drm/amd/amdgpu/amdgpu_trace.h: No such file or directory
#
# The script also normalises the two TRACE_INCLUDE_PATH lines back to their
# upstream values, read from the clone's own git HEAD, so the tree is never
# left depending on an absolute path outside the clone.
set -uo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
KVER="$(uname -r)"
KROOT="${REPLACEMENT_KDIR:-/lib/modules/$KVER/build}"
JOBS="${REPLACEMENT_JOBS:-32}"
OT="${REPLACEMENT_OT:-$REPO/build/replacement/ot}"
LOG="$REPO/build/replacement/build.log"

fail() { echo "FAIL: $*" >&2; echo "FAIL: replacement GPU build did not complete."; exit 1; }

# ---- 1. locate the upstream source clone -----------------------------------
CLONE="${REPLACEMENT_CLONE:-}"
if [ -z "$CLONE" ]; then
	for c in "$REPO/build-replacement/linux-7.0.14" \
	         "$REPO/../build-replacement/linux-7.0.14" \
	         "$HOME/code/xdna-driver/build-replacement/linux-7.0.14"; do
		[ -f "$c/drivers/gpu/drm/amd/amdgpu/amdgpu_trace.h" ] || continue
		CLONE="$(cd "$c" && pwd)"; break
	done
fi
[ -n "$CLONE" ] && [ -f "$CLONE/drivers/gpu/drm/amd/amdgpu/amdgpu_trace.h" ] \
	|| fail "upstream v7.0.14 clone not found (set REPLACEMENT_CLONE)"
CLONE="$(cd "$CLONE" && pwd)"
INC="$CLONE/inc1/inc2"

echo "replacement GPU build: clone     $CLONE"
echo "replacement GPU build: headers   $KROOT"
echo "replacement GPU build: buildroot $OT"

[ -d "$KROOT" ] || fail "kernel build dir missing: $KROOT"

# ---- 2. normalise TRACE_INCLUDE_PATH to upstream, from the clone's git HEAD -
restore_trace_path() {
	local rel="$1" f="$CLONE/$1" want have
	[ -f "$f" ] || fail "missing trace header: $f"
	want="$(git -C "$CLONE" show "HEAD:$rel" 2>/dev/null | grep -m1 '^#define TRACE_INCLUDE_PATH')"
	if [ -z "$want" ] && [ ! -d "$CLONE/.git" ]; then
		# tarball clone: the pristine upstream value is TRACE_INCLUDE_PATH .
		want="#define TRACE_INCLUDE_PATH ."
	fi
	[ -n "$want" ] || fail "cannot read upstream TRACE_INCLUDE_PATH for $rel"
	have="$(grep -m1 '^#define TRACE_INCLUDE_PATH' "$f")"
	if [ "$have" = "$want" ]; then
		echo "trace path ok      $rel"
		echo "                   $want"
	else
		echo "trace path fixed   $rel"
		echo "                   before: $have"
		sed -i "s|^#define TRACE_INCLUDE_PATH .*|$want|" "$f"
		echo "                   after : $(grep -m1 '^#define TRACE_INCLUDE_PATH' "$f")"
	fi
}
restore_trace_path drivers/gpu/drm/amd/amdgpu/amdgpu_trace.h
restore_trace_path drivers/gpu/drm/amd/display/amdgpu_dm/amdgpu_dm_trace.h

# ---- 3. the inc1/inc2 shim directories (must exist) ------------------------
mkdir -p "$INC" || fail "cannot create $INC"
echo "shim dirs preset   $INC"

# ---- 4. the build root inside this repo ------------------------------------
mkdir -p "$OT/drivers/gpu/drm" || fail "cannot create $OT/drivers/gpu/drm"
printf 'obj-m += drivers/gpu/drm/amd/amdgpu/\nobj-m += drivers/gpu/drm/amd/amdxcp/\n' > "$OT/Makefile"

LINK="$OT/drivers/gpu/drm/amd"
WANTLINK="$CLONE/drivers/gpu/drm/amd"
if [ -L "$LINK" ]; then
	if [ "$(readlink -f "$LINK")" = "$WANTLINK" ]; then
		echo "symlink ok         $LINK"
	else
		rm -f "$LINK" && ln -s "$WANTLINK" "$LINK"
		echo "symlink repointed  $LINK -> $WANTLINK"
	fi
elif [ -e "$LINK" ]; then
	fail "$LINK exists and is not a symlink; refusing to touch it"
else
	ln -s "$WANTLINK" "$LINK"
	echo "symlink created    $LINK -> $WANTLINK"
fi

for m in amdgpu amdxcp; do
	[ -d "$LINK/$m" ] || fail "module source missing through the symlink: $LINK/$m"
done

# ---- 5. optional full clean ------------------------------------------------
if [ "${REPLACEMENT_CLEAN:-0}" = 1 ]; then
	echo "clean              dropping previous objects and .ko under the module dirs"
	for d in "$LINK/amdgpu" "$LINK/amdxcp" "$LINK/ras"; do
		[ -d "$d" ] || continue
		find "$d" -name '*.o' -delete 2>/dev/null
		find "$d" -name '*.cmd' -delete 2>/dev/null
		find "$d" -name '*.ko' -delete 2>/dev/null
		find "$d" -name '*.mod' -delete 2>/dev/null
	done
	rm -f "$LINK/amdgpu/modules.order" "$LINK/amdxcp/modules.order"
	rm -f "$LINK/amdgpu/Module.symvers" "$LINK/amdxcp/Module.symvers"
	rm -rf "$OT/.tmp_versions"
	rm -f "$OT/modules.order" "$OT/Module.symvers"
	rm -f "$OT/..module-common.o" "$OT/..module-common.o.cmd" "$OT/.module-common.o"
fi

# ---- 6. build --------------------------------------------------------------
mkdir -p "$(dirname "$LOG")"
echo "build              make -C $KROOT M=$OT KCFLAGS=\"-I$CLONE/inc1/inc2\" modules -j$JOBS"
start="$(date +%s.%N)"
make -C "$KROOT" M="$OT" KCFLAGS="-I$CLONE/inc1/inc2" modules -j"$JOBS" >"$LOG" 2>&1
rc=$?
end="$(date +%s.%N)"
wall="$(awk -v a="$start" -v b="$end" 'BEGIN{printf "%.1f", b-a}')"
echo "build              make exit=$rc  wall=${wall}s  log=$LOG"
if [ "$rc" -ne 0 ]; then
	tail -40 "$LOG" >&2
	fail "make exited $rc"
fi

# ---- 7. artifacts and guards ------------------------------------------------
KO_AMDGPU="$CLONE/drivers/gpu/drm/amd/amdgpu/amdgpu.ko"
KO_AMDXCP="$CLONE/drivers/gpu/drm/amd/amdxcp/amdxcp.ko"
for ko in "$KO_AMDGPU" "$KO_AMDXCP"; do
	[ -s "$ko" ] || fail "expected artifact missing or empty: $ko"
	echo "artifact           $(stat -c '%s' "$ko") B  $ko"
done

# This script runs no insmod, no modprobe and no modules_install, and writes
# nothing into the kernel module tree. The running distro amdgpu/amdxcp may be
# loaded; those are not the modules built here.
if lsmod | grep -qE '^amdgpu[[:space:]]'; then
	echo "note               distro amdgpu is loaded; it is not the module built here"
fi
if lsmod | grep -qE '^amdxcp[[:space:]]'; then
	echo "note               distro amdxcp is loaded; it is not the module built here"
fi

echo "wall time          ${wall}s"
echo "PASS: amdgpu.ko and amdxcp.ko built and present (make exit 0, wall ${wall}s)."
exit 0
