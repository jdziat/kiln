#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# tools/check-drv-gpu-drm-ioctls-selftest.sh - self-test for
# tools/check-drv-gpu-drm-ioctls.sh.
#
# It builds throwaway fixture trees under one mktemp -d directory and points the
# checker at them with its optional first argument, so the real tree is never
# edited.  The real driver/amdoss_gpu/amdoss_gpu_drm.c and amdoss_gpu_drm.h are
# checksummed before and after and must be unchanged.
#
#   case 1: synthetic, complete decoders table   -> checker exits 0
#   case 2: one entry removed from that table    -> checker exits nonzero and
#                                                   prints the missing name
#   case 3: fixture with no table at all         -> checker exits nonzero
#
# Prints one PASS/N line per case and exits nonzero if any case fails.

set -u

REPO_ROOT=$(cd "$(dirname "$0")/.." && pwd)
CHECKER="$REPO_ROOT/tools/check-drv-gpu-drm-ioctls.sh"
REAL_DRM_C="$REPO_ROOT/driver/amdoss_gpu/amdoss_gpu_drm.c"
REAL_DRM_H="$REPO_ROOT/driver/amdoss_gpu/amdoss_gpu_drm.h"

pass=0
fail=0
total=3

say_pass() { pass=$((pass + 1)); printf 'PASS/%d %s\n' "$total" "$1"; }
say_fail() { fail=$((fail + 1)); printf 'FAIL/%d %s\n' "$total" "$1"; }

if [ ! -f "$CHECKER" ]; then
	echo "FAIL/$total checker not found: $CHECKER" >&2
	exit 1
fi
if [ ! -f "$REAL_DRM_C" ]; then
	echo "FAIL/$total real driver file not found: $REAL_DRM_C" >&2
	exit 1
fi

before_c=$(cksum "$REAL_DRM_C")
before_h=$(cksum "$REAL_DRM_H")

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# Measured names: the ones the real project suite drives, taken by re-running
# the same regex over the real tree, plus a bare NPU prefix and the MAX_ARG
# macro tail, so a fixture reproduces the substring artifact the real copy
# carries.
grep -rhoE 'DRM_IOCTL_[A-Z0-9_]+' "$REPO_ROOT/tests" "$REPO_ROOT/tools" "$REPO_ROOT/src" 2>/dev/null | sort -u > "$work/names"
printf 'DRM_IOCTL_AMDXDNA_\n' >> "$work/names"
printf 'AMDOSS_GPU_DRM_IOCTL_MAX_ARG\n' >> "$work/names"
sort -u -o "$work/names" "$work/names"

# The render-node commands a fixture table must carry: everything that is
# neither an NPU-node command nor the DRM_IOCTL_MAX_ARG macro tail.  The tail is
# matched as a substring, because the appended AMDOSS_GPU_DRM_IOCTL_MAX_ARG name
# and the suffix the regex extracts from the fixture source it makes the checker
# see are both artifacts of that one macro.
grep -vE '^DRM_IOCTL_AMDXDNA_' "$work/names" | grep -v 'DRM_IOCTL_MAX_ARG' | sort -u > "$work/cmds"
cmd_count=$(grep -c . "$work/cmds")
expected_non_npu=$((cmd_count + 1))

# write_fixture <dir> <omit-name, or -> for none>
write_fixture() {
	fdir=$1
	fomit=$2
	mkdir -p "$fdir/tests" "$fdir/tools" "$fdir/src" "$fdir/driver/amdoss_gpu"
	{
		echo '/* SPDX-License-Identifier: MIT */'
		echo '/* synthetic fixture: the DRM commands the project suite drives */'
		while IFS= read -r n; do
			[ -n "$n" ] || continue
			printf '/* drives %s */\n' "$n"
		done < "$work/names"
		echo 'u32 max_arg = AMDOSS_GPU_DRM_IOCTL_MAX_ARG;'
	} > "$fdir/tests/drv-gpu-drm.c"
	{
		echo '/* SPDX-License-Identifier: MIT */'
		echo '/* synthetic fixture: the frozen decoder table contract */'
		echo 'const struct amdoss_gpu_drm_decoder amdoss_gpu_drm_decoders[] = {'
		while IFS= read -r n; do
			[ -n "$n" ] || continue
			[ "$n" = "$fomit" ] && continue
			handler=$(printf '%s' "$n" | tr 'A-Z' 'a-z' | tr -cd 'a-z0-9_')
			printf '\t{ "%s", amdoss_gpu_drm_decode_%s },\n' "$n" "$handler"
		done < "$work/cmds"
		echo '};'
	} > "$fdir/driver/amdoss_gpu/amdoss_gpu_drm.c"
}

run_checker() {
	cout=$(bash "$CHECKER" "$1" 2>&1)
	crc=$?
	return 0
}

# --- case 1: complete table -> exit 0 -------------------------------------
write_fixture "$work/case1-complete" '-'
run_checker "$work/case1-complete"
if [ "$crc" -eq 0 ]; then
	if printf '%s' "$cout" | grep -q "non-AMDXDNA measured names = $expected_non_npu = $cmd_count commands + 1 substring artifact (DRM_IOCTL_MAX_ARG)" && printf '%s' "$cout" | grep -q "covered $cmd_count/$cmd_count render-node commands"; then
		say_pass "complete decoders table exits 0 with the expected summary"
	else
		say_fail "complete table exited 0 but the summary was wrong: $(printf '%s' "$cout" | head -3 | tr '\n' '|')"
	fi
else
	say_fail "complete table did not exit 0 (rc=$crc): $(printf '%s' "$cout" | head -3 | tr '\n' '|')"
fi

# --- case 2: one entry removed -> nonzero and the name printed -------------
omit_name=$(head -1 "$work/cmds")
write_fixture "$work/case2-missing" "$omit_name"
run_checker "$work/case2-missing"
if [ "$crc" -ne 0 ]; then
	if printf '%s' "$cout" | grep -q "$omit_name" && printf '%s' "$cout" | grep -q 'no decoder entry in amdoss_gpu_drm_decoders'; then
		say_pass "table missing $omit_name exits nonzero and prints the missing name"
	else
		say_fail "table missing $omit_name exited nonzero but did not print the missing name: $(printf '%s' "$cout" | head -3 | tr '\n' '|')"
	fi
else
	say_fail "table missing $omit_name exited 0 (must be nonzero)"
fi

# --- case 3: no table at all -> nonzero -----------------------------------
write_fixture "$work/case3-notable" '-'
{
	echo '/* SPDX-License-Identifier: MIT */'
	echo '/* synthetic fixture: this copy has no decoders table at all */'
	echo 'int amdoss_gpu_drm_nothing_here(void) { return 0; }'
} > "$work/case3-notable/driver/amdoss_gpu/amdoss_gpu_drm.c"
run_checker "$work/case3-notable"
if [ "$crc" -ne 0 ]; then
	if printf '%s' "$cout" | grep -q "decoder table absent"; then
		say_pass "copy with no decoders table exits nonzero and says the table is absent"
	else
		say_fail "copy with no decoders table exited nonzero but did not say so: $(printf '%s' "$cout" | head -3 | tr '\n' '|')"
	fi
else
	say_fail "copy with no decoders table exited 0 (must be nonzero)"
fi

# --- the real tree must be untouched --------------------------------------
if [ "$before_c" != "$(cksum "$REAL_DRM_C")" ] || [ "$before_h" != "$(cksum "$REAL_DRM_H")" ]; then
	say_fail "real tree changed: amdoss_gpu_drm.c or amdoss_gpu_drm.h differs after the self-test"
fi

echo "selftest: $pass/$total fixture case(s) passed"
if [ "$fail" -ne 0 ]; then
	echo "selftest FAILED: $fail case(s)"
	exit 1
fi
echo "selftest PASS"
exit 0
