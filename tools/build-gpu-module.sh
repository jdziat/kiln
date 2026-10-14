#!/usr/bin/env bash
# tools/build-gpu-module.sh -- build driver/amdoss_gpu out-of-tree via Kbuild
# against the running kernel's headers.  Never installs and never loads.
#
# Usage: tools/build-gpu-module.sh
# Exit:  0 = module source compiled, amdoss_gpu.ko produced, no warnings from
#            our own source, module not loaded.
#        non-zero = a step failed (its output is printed).
set -uo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
src="$root/driver/amdoss_gpu"
kdir="/lib/modules/$(uname -r)/build"
ko="$src/amdoss_gpu.ko"

if [ ! -d "$kdir" ]; then
	echo "build-gpu-module: kernel build dir missing: $kdir" >&2
	exit 2
fi
if [ ! -d "$src" ]; then
	echo "build-gpu-module: module source missing: $src" >&2
	exit 2
fi
if [ ! -f "$src/Kbuild" ] && [ ! -f "$src/Makefile" ]; then
	echo "build-gpu-module: no Kbuild/Makefile in $src" >&2
	exit 2
fi

log="$src/build.log"
echo "build-gpu-module: kernel build dir $kdir"
echo "build-gpu-module: module source   $src"

make -C "$kdir" M="$src" modules 2>&1 | tee "$log"
rc=${PIPESTATUS[0]}
if [ "$rc" -ne 0 ]; then
	echo "build-gpu-module: make failed (exit $rc); see $log" >&2
	exit "$rc"
fi

if [ ! -f "$ko" ]; then
	echo "build-gpu-module: make succeeded but $ko was not produced" >&2
	exit 3
fi

# Only warnings originating in our own source count as "new warnings";
# the kernel's own compiler-version note and modpost notes do not.
# gcc reports our source either as an absolute path or relative to the module
# directory; match both, and never count the kernel's own compiler-version note.
if grep -E "(warning|error):" "$log" | grep -E "(amdoss_gpu|$src)"; then
	echo "build-gpu-module: warnings or errors in module source (see above)" >&2
	exit 4
fi

if lsmod | grep -qE '^amdoss_gpu[[:space:]]'; then
	echo "build-gpu-module: amdoss_gpu is loaded; this gate never loads it" >&2
	exit 5
fi

echo "build-gpu-module: OK  $(ls -l "$ko" | awk '{print $5 " bytes  " $9}')"
echo "build-gpu-module: not installed, not loaded (modinfo:)"
modinfo "$ko" 2>/dev/null | grep -E '^(filename|license|description|version):' || true
exit 0
