#!/bin/sh
# Rerunnable acceptance for the GPU half of the in-tree fold (patch 0002).
# Accepts the kernel tree as $1 or $KERNEL_TREE; default is the pristine v7.0.14.
set -u
here=$(cd "$(dirname "$0")" && pwd)
K=${1:-${KERNEL_TREE:-/home/jdziat/code/xdna-driver/build-replacement/linux-7.0.14}}
P="$here/patches/0002-amdgpu-intree-fold.patch"
F="$here/config/amdgpu.fragment"
fail=0
say() { echo "$1 $2"; if [ "$1" = FAIL ]; then fail=1; fi; return 0; }

[ -s "$P" ] || { say FAIL "missing $P"; exit 1; }
[ -s "$F" ] || { say FAIL "missing $F"; exit 1; }
[ -d "$K" ] || { say FAIL "no kernel tree at $K"; exit 1; }

first=$(head -1 "$F")
[ "$first" = "CONFIG_DRM_AMDGPU=y" ] && say PASS "fragment line 1 is CONFIG_DRM_AMDGPU=y" \
  || say FAIL "fragment line 1 is '$first', expected CONFIG_DRM_AMDGPU=y"

T=$(mktemp -d) || { say FAIL mktemp; exit 1; }
trap 'rm -rf "$T"' EXIT
git -C "$K" archive HEAD | tar -x -C "$T" || { say FAIL "pristine extraction failed"; exit 1; }

( cd "$T" && patch -p1 --dry-run -i "$P" >/dev/null 2>&1 ) \
  && say PASS "0002 dry-run applies to a pristine v7.0.14 extraction" \
  || say FAIL "0002 does not apply to a pristine extraction"

( cd "$T" && patch -p1 -i "$P" >/dev/null 2>&1 ) || { say FAIL "real apply failed"; exit 1; }
grep -q amdoss "$T/drivers/gpu/drm/amd/amdgpu/Makefile" \
  && say PASS "patched amdgpu/Makefile references our sources" \
  || say FAIL "amdgpu/Makefile does not reference our sources"
grep -q DRM_AMDOSS_GPU "$T/drivers/gpu/drm/amd/amdgpu/Kconfig" \
  && say PASS "patched amdgpu/Kconfig declares our symbol" \
  || say FAIL "no symbol in amdgpu/Kconfig"
for f in amdoss_gpu_drv.c amdoss_gpu_discovery.c amdoss_gpu_gmc.c amdoss_gpu.h; do
  [ -s "$T/drivers/gpu/drm/amd/amdgpu/amdoss/$f" ] \
    && say PASS "shipped $f present after apply" || say FAIL "shipped $f missing"
done
( cd "$T" && patch -p1 -R -i "$P" >/dev/null 2>&1 ) \
  && say PASS "0002 reverses cleanly (round trip)" || say FAIL "reverse failed"

[ "$fail" = 0 ] && echo "ALL CHECKS PASSED" || echo "CHECKS FAILED"
exit $fail
