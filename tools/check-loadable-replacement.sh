#!/usr/bin/env bash
# One rerunnable command: produce the amdgpu-replacement .ko for the running
# kernel and print its vermagic and srcversion beside the shipped reference.
#
#   bash tools/check-loadable-replacement.sh            # build if needed, then report
#   REPLACEMENT_FETCH=1 bash tools/check-loadable-replacement.sh   # fetch source first
#
# Writes only under this repo's build-replacement/ and build/replacement/.
# Never loads, unloads or installs a module.
set -u
cd "$(dirname "$0")/.." || exit 1
REPO="$PWD"
KVER="$(uname -r)"
KDIR="/lib/modules/$KVER/build"
SYMVERS="$KDIR/Module.symvers"
REF_AMDGPU="${REF_AMDGPU:-9BDBC866F55BF296F1B7FA2}"
SRC="$REPO/build-replacement/linux-7.0.14"
OT="$REPO/build/replacement/ot"
TARBALL="$REPO/build-replacement/linux-7.0.14.tar.xz"
URL="https://cdn.kernel.org/pub/linux/kernel/v7.x/linux-7.0.14.tar.xz"
rc=0

hr() { printf '%s\n' "------------------------------------------------------------------"; }

hr
echo "loadable replacement module — $KVER"
echo "repo        : $REPO"
echo "kernel build: $KDIR"
[ -r "$SYMVERS" ] || { echo "FAIL: no $SYMVERS (kernel headers not installed)"; exit 1; }
echo "symvers     : $(stat -c '%s bytes  %y' "$SYMVERS")"

# ---- 1. source ---------------------------------------------------------
if [ ! -f "$SRC/drivers/gpu/drm/amd/amdgpu/amdgpu_trace.h" ]; then
	mkdir -p "$REPO/build-replacement"
	if [ ! -f "$TARBALL" ]; then
		echo "fetching upstream stable v7.0.14 ..."
		curl -fsSL -o "$TARBALL.part" "$URL" || { echo "FAIL: download"; exit 1; }
		mv "$TARBALL.part" "$TARBALL"
	fi
	echo "extracting $TARBALL ..."
	tar -C "$REPO/build-replacement" -xf "$TARBALL" || { echo "FAIL: extract"; exit 1; }
fi
[ -f "$SRC/Makefile" ] || { echo "FAIL: $SRC/Makefile missing"; exit 1; }
echo "sources     : upstream stable v$(sed -n 's/^VERSION = //p;s/^PATCHLEVEL = //p;s/^SUBLEVEL = //p' "$SRC/Makefile" | paste -sd. -) at $SRC"

# ---- 2. out-of-tree build ---------------------------------------------
mkdir -p "$OT/drivers/gpu/drm/amd" "$SRC/inc1/inc2"
ln -sfn "$SRC/drivers/gpu/drm/amd" "$OT/drivers/gpu/drm/amd"
cat > "$OT/Makefile" <<'MK'
obj-m := $(addsuffix /, $(shell cd $(srctree)/$(src) 2>/dev/null >/dev/null; echo drivers/gpu/drm/amd/amdgpu drivers/gpu/drm/amd/amdxcp))
MK
# Prefer the repo's own harness when it exists; it normalises the trace headers.
BUILD_LOG="$REPO/build/replacement/build.log"
mkdir -p "$REPO/build/replacement"
if [ -n "${REPLACEMENT_FORCE_BUILD:-}" ] || [ ! -f "$SRC/drivers/gpu/drm/amd/amdgpu/amdgpu.ko" ]; then
	echo "note: run tools/build-replacement-gpu.sh for a managed build; doing the raw make here"
	for t in amdgpu/amdgpu_trace.h display/amdgpu_dm/amdgpu_dm_trace.h; do
		f="$SRC/drivers/gpu/drm/amd/$t"
		grep -q '^#define TRACE_INCLUDE_PATH \.$' "$f" || \
			sed -i 's|^#define TRACE_INCLUDE_PATH .*|#define TRACE_INCLUDE_PATH .|' "$f"
	done
	( cd "$OT" && make -C "$KDIR" M="$PWD" \
		KCFLAGS="-I$SRC/inc1/inc2" modules -j"$(nproc)" ) >"$BUILD_LOG" 2>&1
	brc=$?
	echo "build       : make -C $KDIR M=$OT KCFLAGS=-I$SRC/inc1/inc2 modules -j$(nproc)  -> rc=$brc"
	[ "$brc" -eq 0 ] || { echo "FAIL: build failed; tail:"; tail -20 "$BUILD_LOG"; exit 1; }
fi

# ---- 3. identity beside the shipped reference -------------------------
echo
printf '%-14s %-12s %-26s %s\n' MODULE SIZE SRCVERSION NOTE
for m in amdgpu amdxcp; do
	ko="$SRC/drivers/gpu/drm/amd/$m/$m.ko"
	if [ ! -f "$ko" ]; then echo "FAIL: $ko missing"; rc=1; continue; fi
	sv="$(modinfo -F srcversion "$ko")"
	vm="$(modinfo -F vermagic "$ko" | sed 's/[[:space:]]*$//')"
	sz="$(stat -c '%s' "$ko")"
	note=""
	if [ "$m" = amdgpu ]; then
		[ "$sv" = "$REF_AMDGPU" ] && note="identical to shipped" \
			|| note="differs from shipped $REF_AMDGPU"
	fi
	printf '%-14s %-12s %-26s %s\n' "$m" "$sz" "$sv" "$note"
	[ "$vm" = "$KVER SMP preempt mod_unload modversions" ] || { echo "               vermagic MISMATCH: '$vm'"; rc=1; }
done
echo
echo "vermagic    : $(modinfo -F vermagic "$SRC/drivers/gpu/drm/amd/amdgpu/amdgpu.ko" | sed 's/[[:space:]]*$//')"
echo "shipped ref : srcversion $REF_AMDGPU  ($(modinfo -n amdgpu 2>/dev/null || echo 'shipped module not resolvable'))"

# ---- 4. link audit against the running kernel --------------------------
python3 - "$SRC/drivers/gpu/drm/amd/amdgpu/amdgpu.ko" "$SYMVERS" <<'PY'
import subprocess,sys
ko,sym=sys.argv[1],sys.argv[2]
need={}
for l in subprocess.run(["modprobe","--dump-modversions",ko],capture_output=True,text=True).stdout.splitlines():
    p=l.split()
    if len(p)>=2: need[p[1]]=p[0]
have={}
for l in open(sym):
    p=l.split()
    if len(p)>=4: have[p[1]]=p[0]
missing=[s for s in need if s not in have]
mism=[s for s in need if s in have and have[s].lower()!=need[s].lower()]
print("link audit  : %d symbols needed, %d missing, %d CRC mismatch" % (len(need),len(missing),len(mism)))
for s in sorted(missing)[:10]: print("   MISSING",s)
for s in sorted(mism)[:10]:   print("   CRC   ",s)
sys.exit(1 if (missing or mism) else 0)
PY
arc=$?
[ "$arc" -eq 0 ] || rc=1

hr
if [ "$rc" -eq 0 ]; then
	echo "PASS: replacement amdgpu.ko builds for $KVER, identity printed beside the shipped reference,"
	echo "      and every symbol it needs resolves in $SYMVERS (0 missing, 0 CRC mismatch)."
	echo "      Nothing was loaded, unloaded or installed."
else
	echo "FAIL: see above."
fi
exit "$rc"
