#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# tools/check-drv-gpu-drm-ioctls.sh - prove that every render-node DRM_IOCTL_*
# the project suite drives has a named decoder in driver/amdoss_gpu/amdoss_gpu_drm.c.
#
# FROZEN CONTRACT, implemented by driver/amdoss_gpu/amdoss_gpu_drm.c:
#
#   const struct amdoss_gpu_drm_decoder amdoss_gpu_drm_decoders[] = {
#           { "DRM_IOCTL_VERSION", amdoss_gpu_drm_decode_version },
#           ...
#   };
#
# one entry per render-node command, each carrying the exact UAPI macro name as
# a string literal and a non-NULL handler.  This checker reads only those string
# literals and never edits driver/ or tests/.
#
# Usage: check-drv-gpu-drm-ioctls.sh [root]
#   root defaults to the repository root computed from this script's location.
#   The self-test points it at a throwaway fixture tree instead.
#
# Exit 0 only when every measured render-node command is covered.  Exit nonzero
# with a printed reason for every missing name, and also when the decoders table
# is absent - never 0 in that case.

set -u

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
ROOT=${1:-$(cd "$SCRIPT_DIR/.." && pwd)}

DRM_C="$ROOT/driver/amdoss_gpu/amdoss_gpu_drm.c"

if [ ! -d "$ROOT" ]; then
	echo "error: root directory not found: $ROOT" >&2
	exit 2
fi
if [ ! -f "$DRM_C" ]; then
	echo "error: driver/amdoss_gpu/amdoss_gpu_drm.c not found under $ROOT" >&2
	exit 2
fi

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# ---------------------------------------------------------------------------
# 1. MEASURE, never hardcode.  The same regex the work order names is re-run
#    here over tests/, tools/ and src/ of the root under test.
# ---------------------------------------------------------------------------
grep -rhoE 'DRM_IOCTL_[A-Z0-9_]+' \
	"$ROOT/tests" "$ROOT/tools" "$ROOT/src" 2>/dev/null \
	| sort -u > "$work/measured" || true

measured_total=$(wc -l < "$work/measured" | tr -d ' ')
if [ "$measured_total" -eq 0 ]; then
	echo "error: measured no DRM_IOCTL_* names under $ROOT/{tests,tools,src}" >&2
	exit 2
fi

# NPU-node commands are out of scope.  Derived at runtime by prefix; no NPU
# name is listed as a literal here.
grep -E '^DRM_IOCTL_AMDXDNA_' "$work/measured" > "$work/npu" || true

# Everything that is not an NPU-node command.
grep -vE '^DRM_IOCTL_AMDXDNA_' "$work/measured" > "$work/non_npu" || true
non_npu_count=$(wc -l < "$work/non_npu" | tr -d ' ')

# The single literal exception.  DRM_IOCTL_MAX_ARG is not a command: it is the
# tail of the macro AMDOSS_GPU_DRM_IOCTL_MAX_ARG (driver/amdoss_gpu/
# amdoss_gpu_drm.h, exercised at tests/drv-gpu-drm.c:99), so the regex above
# matches its suffix.  It is a substring artifact and is never counted as a
# command that needs a decoder.
artifact='DRM_IOCTL_MAX_ARG'
grep -vx "$artifact" "$work/non_npu" > "$work/commands" || true
commands_count=$(wc -l < "$work/commands" | tr -d ' ')
artifact_count=$(grep -cx "$artifact" "$work/non_npu" || true)

# ---------------------------------------------------------------------------
# 2. PARSE the decoders table.  Bounded: from the `amdoss_gpu_drm_decoders[]`
#    line to the line closing its `};`.
# ---------------------------------------------------------------------------
awk '
	!inblk && index($0, "amdoss_gpu_drm_decoders") > 0 && index($0, "[") > 0 {
		inblk = 1
	}
	inblk {
		print
		opens = gsub(/{/, "{")
		closes = gsub(/}/, "}")
		depth += opens - closes
		if (opens > 0) started = 1
		if (started && depth <= 0) exit
	}
' "$DRM_C" > "$work/table"

table_absent=0
if [ ! -s "$work/table" ]; then
	table_absent=1
fi

# Every DRM_IOCTL_* string literal declared in the table (these are the
# decoders' names).
grep -oE '"DRM_IOCTL_[A-Z0-9_]+"' "$work/table" 2>/dev/null \
	| tr -d '"' | sort -u > "$work/declared" || true
declared_count=$(wc -l < "$work/declared" | tr -d ' ')

# Names whose entry exists but whose handler is NULL are not decoders.
# An entry is one { ... } initializer; flattened so multi-line entries work.
tr '\n' ' ' < "$work/table" | grep -oE '\{[^{}]*\}' > "$work/entries" || true
entry_count=$(wc -l < "$work/entries" | tr -d ' ')
while IFS= read -r entry; do
	[ -n "$entry" ] || continue
	name=$(printf '%s' "$entry" | grep -oE '"DRM_IOCTL_[A-Z0-9_]+"' | head -1 | tr -d '"')
	[ -n "$name" ] || continue
	rest=$(printf '%s' "$entry" | sed -E 's/^\{[^,]*,//; s/\}[[:space:]]*$//; s/[[:space:]]//g')
	if [ -z "$rest" ] || [ "$rest" = "NULL" ]; then
		printf '%s\n' "$name" >> "$work/null_handler"
	fi
done < "$work/entries"

# A declared name with a NULL handler is not a usable decoder.
if [ -s "$work/null_handler" ]; then
	grep -vxF -f "$work/null_handler" "$work/declared" > "$work/declared_ok" || true
else
	cp "$work/declared" "$work/declared_ok"
fi
covered_handlers=$(wc -l < "$work/declared_ok" | tr -d ' ')

# ---------------------------------------------------------------------------
# 3. CLASSIFY each measured render-node command.
# ---------------------------------------------------------------------------
covered=0
missing=0
: > "$work/report"
while IFS= read -r cmd; do
	[ -n "$cmd" ] || continue
	if grep -qxF "$cmd" "$work/declared_ok"; then
		covered=$((covered + 1))
		printf '  [covered] %s\n' "$cmd" >> "$work/report"
	else
		missing=$((missing + 1))
		if grep -qxF "$cmd" "$work/declared"; then
			printf '  [missing] %s (decoder entry present but handler is NULL)\n' "$cmd" >> "$work/report"
		else
			printf '  [missing] %s (no decoder entry in amdoss_gpu_drm_decoders[])\n' "$cmd" >> "$work/report"
		fi
	fi
done < "$work/commands"

# ---------------------------------------------------------------------------
# 4. REPORT.
# ---------------------------------------------------------------------------
echo "render-node DRM_IOCTL decoder coverage: covered $covered/$commands_count render-node commands"
echo "non-AMDXDNA measured names = $non_npu_count = $commands_count commands + $artifact_count substring artifact ($artifact)"
echo "decoder table length reported = $entry_count entries (names with a non-NULL handler = $covered_handlers)"
cat "$work/report"

if [ "$table_absent" -ne 0 ]; then
	echo "FAIL: decoder table absent: driver/amdoss_gpu/amdoss_gpu_drm.c defines no amdoss_gpu_drm_decoders[] table (root $ROOT)"
	exit 1
fi

if [ "$missing" -ne 0 ]; then
	echo "FAIL: $missing render-node command(s) uncovered in driver/amdoss_gpu/amdoss_gpu_drm.c"
	exit 1
fi
exit 0
