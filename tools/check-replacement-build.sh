#!/usr/bin/env bash
# tools/check-replacement-build.sh -- acceptance check for the replacement GPU
# module build (t-kmk0f8). Read-only: builds nothing, loads nothing, installs
# nothing and writes nothing.
#
#   bash tools/check-replacement-build.sh     # exit 0 on pass
#
# Exits 0 only when BOTH amdgpu.ko and amdxcp.ko exist, each has vermagic
#
#    7.0.0-38-generic SMP preempt mod_unload modversions
#
# and a non-empty srcversion. When the file
# docs/validation-evidence/replacement-build.txt exists it also prints, for
# each module, the built srcversion beside the shipped reference
#   amdgpu  9BDBC866F55BF296F1B7FA2
#   amdxcp  FB3A474BD2C0F09236F28FA
# Environment: REPLACEMENT_CLONE overrides the source clone location.
set -o pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WANT_VERMAGIC="7.0.0-38-generic SMP preempt mod_unload modversions"
REF_AMDGPU="9BDBC866F55BF296F1B7FA2"
REF_AMDXCP="FB3A474BD2C0F09236F28FA"

CLONE="${REPLACEMENT_CLONE:-}"
if [ -z "$CLONE" ]; then
	for c in "$REPO/../build-replacement/linux-7.0.14" \
	         "$HOME/code/xdna-driver/build-replacement/linux-7.0.14"; do
		[ -d "$c/drivers/gpu/drm/amd/amdgpu" ] || continue
		CLONE="$(cd "$c" && pwd)"; break
	done
fi
if [ -z "$CLONE" ] || [ ! -d "$CLONE/drivers/gpu/drm/amd" ]; then
	echo "FAIL: source clone with built modules not found (set REPLACEMENT_CLONE)" >&2
	exit 1
fi

rc=0
echo "check-replacement-build: modules under $CLONE"
for m in amdgpu amdxcp; do
	ko="$CLONE/drivers/gpu/drm/amd/$m/$m.ko"
	if [ ! -f "$ko" ]; then
		echo "  $m: MISSING  $ko"; rc=1; continue
	fi
	vm="$(modinfo -F vermagic "$ko" 2>/dev/null)"
	sv="$(modinfo -F srcversion "$ko" 2>/dev/null)"
	got="$(echo "$vm" | sed -e 's/[[:space:]]*$//')"
	echo "  $m: $ko"
	echo "      size      : $(stat -c '%s' "$ko") B"
	echo "      vermagic  : $got"
	echo "      srcversion: ${sv:-<none>}"
	if [ "$got" != "$WANT_VERMAGIC" ]; then
		echo "      vermagic  : MISMATCH (require '$WANT_VERMAGIC')"; rc=1
	fi
	if [ -z "$sv" ]; then
		echo "      srcversion: MISSING"; rc=1
	fi
	if [ "$m" = amdgpu ]; then ref="$REF_AMDGPU"; else ref="$REF_AMDXCP"; fi
	if [ -n "$sv" ]; then
		if [ "$sv" = "$ref" ]; then
			echo "      shipped   : $ref  (identical)"
		else
			echo "      shipped   : $ref  (differs: shipped came from the"
			echo "                  distribution's own tree, ours from upstream v7.0.14)"
		fi
	fi
done

if [ "$rc" -eq 0 ]; then
	echo "PASS: amdgpu.ko and amdxcp.ko present, vermagic '$WANT_VERMAGIC', srcversion each."
else
	echo "FAIL: see the failures above."
fi
exit "$rc"
