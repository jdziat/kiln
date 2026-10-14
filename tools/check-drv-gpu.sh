#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Build and run the hardware-independent unit tests of the amdoss GPU module
# (PLAN-driver.md Phase 3b).  These test the logic that does not need the GPU:
# IP-discovery table parsing, BAR/VRAM address maths, the DRM render-node minor
# and the /dev/kfd ABI and ioctl argument validation.
#
# The same sources are built into the kernel module by tools/build-gpu-module.sh
# and into the host library amdoss_gpu_logic here, against driver/amdoss_gpu/shim.
#
# Usage: tools/check-drv-gpu.sh [name ...]   (default: every drv-gpu-* test)
#   name is the test suffix without the drv-gpu- prefix, e.g. "address".
# Exit: 0 when every requested test built, ran, passed and is not a placeholder;
#       nonzero otherwise.  Used by tools/check-phase3.sh.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build="${AMDOSS_CHECK_BUILD_DIR:-$root/build-drv-gpu}"

if [ "$#" -gt 0 ]; then
	names=("$@")
else
	names=(discovery address drm kfd)
fi

targets=()
for n in "${names[@]}"; do
	targets+=("amdoss-drv-gpu-$n-test")
done

log() { printf '%s\n' "$*"; }

# Several workers may run this at once; serialise the shared build directory so
# two cmake/gmake runs never interleave in it.  One lock per build dir.
if command -v flock >/dev/null 2>&1; then
	mkdir -p "$build"
	exec 9>"$build/.check-drv-gpu.lock"
	flock 9
fi

log "configure: $build"
cmake -S "$root" -B "$build" -DCMAKE_BUILD_TYPE=Debug > "$build.configure.log" 2>&1 || {
	cat "$build.configure.log"; exit 1;
}

log "build: ${targets[*]}"
cmake --build "$build" -j"$(nproc)" --target "${targets[@]}" \
	> "$build.build.log" 2>&1 || { cat "$build.build.log"; exit 1; }

rc=0
for n in "${names[@]}"; do
	out="$build/amdoss-drv-gpu-$n-test"
	runlog="$build/$n.run.log"
	if [ ! -x "$out" ]; then
		log "MISSING: drv-gpu-$n ($out)"; rc=1; continue
	fi
	if ! "$out" > "$runlog" 2>&1; then
		log "FAIL: drv-gpu-$n exited nonzero"; cat "$runlog"; rc=1; continue
	fi
	if grep -q 'PLACEHOLDER' "$runlog"; then
		log "FAIL: drv-gpu-$n has not been implemented yet (placeholder)"; rc=1; continue
	fi
	if grep -q '^FAIL' "$runlog"; then
		log "FAIL: drv-gpu-$n reported a failed assertion"; grep '^FAIL' "$runlog"; rc=1; continue
	fi
	if ! grep -q '^ALL TESTS PASSED' "$runlog"; then
		log "FAIL: drv-gpu-$n ran no assertions"; cat "$runlog"; rc=1; continue
	fi
	log "PASS: drv-gpu-$n"
done
exit "$rc"
