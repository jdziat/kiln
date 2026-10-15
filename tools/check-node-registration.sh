#!/usr/bin/env bash
# tools/check-node-registration.sh -- prove, without hardware, that the amdoss
# GPU module registers the two nodes the userspace library needs:
#
#   (i)   amdoss_gpu.ko references drm_dev_alloc, drm_dev_register,
#         drm_dev_unregister, misc_register and misc_deregister as
#         defined-or-imported symbols, and modpost resolved every symbol the
#         module needs (a missing one is a build error);
#   (ii)  the render-minor and ABI constants the module was built with agree
#         with the macros in driver/amdoss_gpu/amdoss_gpu_drm.h;
#   (iii) the misc-device name "kfd" is present in the module;
#   (iv)  the same translation units still build and pass as the shim library
#         (amdoss_gpu_logic), i.e. the kernel-only blocks did not leak out.
#
# Nothing here loads, binds, unbinds or reboots: it reads amdoss_gpu.ko and
# builds the host library.
#
# Usage: tools/check-node-registration.sh
# Exit:  0 = every assertion holds;  1 = at least one does not.
set -uo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
src="$root/driver/amdoss_gpu"
ko="$src/amdoss_gpu.ko"
hdr="$src/amdoss_gpu_drm.h"

rc=0
pass() { printf 'ok:   %s\n' "$*"; }
fail() { printf 'FAIL: %s\n' "$*"; rc=1; }

# ---- (0) build the module, so the .ko we read is the current source --------
buildlog="$(mktemp)"
if ! bash "$root/tools/build-gpu-module.sh" > "$buildlog" 2>&1; then
	echo "FAIL: tools/build-gpu-module.sh exited nonzero"
	sed -n '1,60p' "$buildlog"
	rm -f "$buildlog"
	exit 1
fi
if [ ! -f "$ko" ]; then
	fail "module artifact missing: $ko"
	rm -f "$buildlog"
	exit 1
fi
pass "module built: $ko"

# ---- (i) every registration symbol is present, and modpost is happy --------
syms="$(nm "$ko" 2>/dev/null)"
for s in drm_dev_alloc drm_dev_register drm_dev_unregister \
	 misc_register misc_deregister; do
	if printf '%s\n' "$syms" | awk -v s="$s" '$NF==s {f=1} END{exit !f}'; then
		pass "symbol referenced in .ko: $s"
	else
		fail "symbol absent from .ko: $s"
	fi
done

# An unresolved symbol is a modpost error; a defined-but-unexported one is a
# modpost warning.  Both must be absent.
if grep -qE 'ERROR: modpost|undefined!' "$buildlog"; then
	fail "modpost reported an undefined symbol"
	grep -E 'ERROR: modpost|undefined!' "$buildlog" | head
else
	pass "modpost resolved every symbol (no undefined!)"
fi
if grep -qiE '^WARNING: modpost' "$buildlog"; then
	fail "modpost emitted a warning"
	grep -iE '^WARNING: modpost' "$buildlog" | head
else
	pass "modpost emitted no warnings"
fi
rm -f "$buildlog"

# ---- (ii) the constants in .ko agree with the header -----------------------
# amdoss_gpu_drm_identity[] is { RENDER_MINOR_BASE, ABI_MAJOR, ABI_MINOR,
# ABI_PATCHLEVEL }: the single source the drm_driver version is filled from, so
# reading it back proves exactly what the module advertises.
hmac() { sed -n "s/^#define[[:space:]]\+$1[[:space:]]\+\([0-9]\+\).*/\1/p" "$hdr" | head -1; }
want="$(hmac AMDOSS_GPU_DRM_RENDER_MINOR_BASE) $(hmac AMDOSS_GPU_DRM_ABI_MAJOR) $(hmac AMDOSS_GPU_DRM_ABI_MINOR) $(hmac AMDOSS_GPU_DRM_ABI_PATCHLEVEL)"

# objdump -t gives "VALUE flags SECTION size NAME"; -h gives
# "Idx NAME SIZE VMA LMA FILEOFF ALGN" -- field offsets that need no guessing.
read -r symval symsec <<EOF
$(objdump -t "$ko" | awk '$NF=="amdoss_gpu_drm_identity"{print $1, $4; exit}')
EOF
read -r secvma secoff <<EOF
$(objdump -h "$ko" | awk -v n="$symsec" '$2==n{print $4, $6; exit}')
EOF
got=""
if [ -n "${symval:-}" ] && [ -n "${secoff:-}" ]; then
	fileoff=$(( 0x$secoff + 0x$symval - 0x$secvma ))
	got="$(dd if="$ko" bs=1 skip="$fileoff" count=16 2>/dev/null | od -An -tu4 | tr -s ' ' | sed 's/^ //;s/ $//')"
fi
if [ -z "$got" ]; then
	fail "could not read amdoss_gpu_drm_identity from $ko"
elif [ "$got" = "$want" ]; then
	pass "render minor + ABI in .ko = [$got], matches $hdr"
else
	fail "constants disagree: .ko=[$got] header=[$want]"
fi
# ...and that the header itself still carries the ABI this module declares, so
# changing a constant and the macro together cannot pass as agreement.
if [ "$want" = "128 1 0 0" ]; then
	pass "identity is the declared ABI: renderD128 base 128, ABI 1.0.0"
else
	fail "identity drifted from the declared ABI: header=[$want] want=[128 1 0 0]"
fi

# The predicted minor must not survive in the field a test reads: the core's
# allocated index is adopted at registration, and the source must name which
# authority wins.
if grep -q 'ddev->render' "$src/amdoss_gpu_drm.c" && \
   grep -q 'AMDOSS_GPU_DRM_RENDER_MINOR_BASE names only the base' "$src/amdoss_gpu_drm.c"; then
	pass "core-allocated render minor adopted (core is authoritative, named)"
else
	fail "render minor is not reconciled with the DRM core's allocation"
fi

# ---- (iii) the misc-device name "kfd" is in the module ---------------------
if printf '%s\n' "$syms" | awk '$NF=="amdoss_gpu_kfd_miscdev"{f=1} END{exit !f}'; then
	pass "misc device symbol present: amdoss_gpu_kfd_miscdev"
else
	fail "misc device symbol absent: amdoss_gpu_kfd_miscdev"
fi
# An exact NUL-delimited "kfd" literal in .rodata.  The helper decodes section
# bytes, so a longer name ("kfdX") or a different one does not match.
if python3 "$root/tools/kfd-name-literal.py" "$ko"; then
	pass 'misc name literal "kfd" present in module .rodata'
else
	fail 'misc name literal "kfd" not found in module .rodata'
fi
if grep -q 'MISC_DYNAMIC_MINOR' "$src/amdoss_gpu_kfd.c"; then
	pass "misc device uses MISC_DYNAMIC_MINOR"
else
	fail "misc device does not use MISC_DYNAMIC_MINOR"
fi

# ---- (iv) the same TUs still build and pass as the shim library ------------
shimlog="$(mktemp)"
if bash "$root/tools/check-drv-gpu.sh" drm kfd > "$shimlog" 2>&1; then
	pass "drm/kfd translation units build and pass as shim library"
else
	fail "shim build/tests failed for drm/kfd translation units"
	sed -n '1,60p' "$shimlog"
fi
grep -E '^(PASS|FAIL):' "$shimlog" | sed 's/^/      /'
rm -f "$shimlog"

if [ "$rc" -eq 0 ]; then
	echo "ALL NODE-REGISTRATION CHECKS PASSED"
else
	echo "NODE-REGISTRATION CHECKS FAILED"
fi
exit "$rc"
