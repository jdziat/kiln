#!/usr/bin/env bash
# tools/check-srcversion-docs.sh -- guard against stale build identity in docs.
#
#   bash tools/check-srcversion-docs.sh     # exit 0 when every stated build
#                                           # value agrees with the modules on
#                                           # disk RIGHT NOW
#
# The built replacement module set is rebuilt repeatedly; its byte size changes
# on every rebuild and its srcversion changes whenever the sources do. So a
# document that quotes a build size or srcversion as *current* goes stale on the
# next rebuild. This check re-measures the two built modules at run time and
# fails when any document in this tree states a build value that disagrees with
# the measurement, unless the occurrence is explicitly marked as a historical
# snapshot (or the file carries a HISTORICAL SNAPSHOT banner).
#
# Read-only: builds nothing, loads nothing, writes nothing.
# Environment: REPLACEMENT_CLONE overrides the source clone location.
set -o pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

CLONE="${REPLACEMENT_CLONE:-}"
if [ -z "$CLONE" ]; then
	for c in "$REPO/../build-replacement/linux-7.0.14" \
	         "$HOME/code/xdna-driver/build-replacement/linux-7.0.14"; do
		[ -d "$c/drivers/gpu/drm/amd/amdgpu" ] || continue
		CLONE="$(cd "$c" && pwd)"; break
	done
fi
if [ -z "$CLONE" ]; then
	echo "FAIL: replacement clone not found (set REPLACEMENT_CLONE)" >&2
	exit 1
fi

# The shared clone is rebuilt concurrently by other worktrees; while a clean
# rebuild is in flight the .ko files are absent for minutes at a time. Wait
# briefly for them rather than reporting a false failure.
waited=0
while [ "$waited" -lt 120 ]; do
	[ -f "$CLONE/drivers/gpu/drm/amd/amdgpu/amdgpu.ko" ] && \
	[ -f "$CLONE/drivers/gpu/drm/amd/amdxcp/amdxcp.ko" ] && break
	[ "$waited" = 0 ] && echo "check-srcversion-docs: modules absent (rebuild in flight?), waiting up to 120s..." >&2
	sleep 5; waited=$((waited+5))
done
if [ ! -f "$CLONE/drivers/gpu/drm/amd/amdgpu/amdgpu.ko" ] || \
   [ ! -f "$CLONE/drivers/gpu/drm/amd/amdxcp/amdxcp.ko" ]; then
	echo "FAIL: built modules still absent after ${waited}s -- a rebuild is in progress; re-run when it finishes." >&2
	exit 2
fi

# ---- 1. re-measure the built modules, now --------------------------------
MEASURED_SV=""
MEASURED_SZ=""
echo "check-srcversion-docs: re-measuring the built modules under $CLONE"
for m in amdgpu amdxcp; do
	ko="$CLONE/drivers/gpu/drm/amd/$m/$m.ko"
	if [ ! -f "$ko" ]; then
		echo "  $m: MISSING $ko"; exit 1
	fi
	sv="$(modinfo -F srcversion "$ko" 2>/dev/null)"
	sz="$(stat -c '%s' "$ko")"
	vm="$(modinfo -F vermagic "$ko" 2>/dev/null | sed -e 's/[[:space:]]*$//')"
	echo "  $m: size=$sz srcversion=${sv:-<none>} vermagic=$vm"
	[ -n "$sv" ] || { echo "  $m: empty srcversion"; exit 1; }
	MEASURED_SV="$MEASURED_SV $sv"
	MEASURED_SZ="$MEASURED_SZ $sz"
done

# Fixed, source-independent identities that are NOT this build's output: the
# shipped distribution modules and the project's own NPU/GPU modules. Documents
# may quote these freely; they never go stale.
FIXED_SV="9BDBC866F55BF296F1B7FA2 FB3A474BD2C0F09236F28FA \
6F5B77B55CC24D3356DA6B5 EF73BF46660E0F4BB8D5554 BE4FC713A268ADAD940F7BE \
3C5E2F7F5068EB403529A88 F15ACF3B978C3107E3B10E9 352094AB9468838C19EF8BB \
A4B17F0540D7E526513D7ED 6F5B77B55CC24D3356DA6B5"

# A historical marker on the line, or a banner at the top of the file, makes an
# occurrence a labelled snapshot rather than a claim of the current state.
MARK_RE='histor|Histor|HISTOR|snapshot|Snapshot|SNAPSHOT|superseded|stale|no longer|earlier build|previous build|drift|do not quote|not the srcversion'

SCAN_FILES="REPORT-driver.md PLAN-driver.md PLAN.md"
[ -f "$REPO/PLAN-implementation.md" ] && SCAN_FILES="$SCAN_FILES PLAN-implementation.md"
[ -f "$REPO/PLAN-review.md" ] && SCAN_FILES="$SCAN_FILES PLAN-review.md"

banners=0
found=0
bad=0
tmp="$(mktemp)"; trap 'rm -f "$tmp"' EXIT

in_measured() { case " $MEASURED_SV " in *" $1 "*) return 0;; esac; return 1; }
in_fixed()    { case " $FIXED_SV "    in *" $1 "*) return 0;; esac; return 1; }
in_meas_sz()  { case " $MEASURED_SZ " in *" $1 "*) return 0;; esac; return 1; }

# The set of tokens that are build sizes of the replacement set (current or
# stale) -- the values this tree has ever recorded for amdgpu.ko/amdxcp.ko.
STALE_SZ_RE='743271256|743,271,256|743226152|743,226,152|743351128|743003152|381760|381832|382160|382168'

# With arguments, scan only those paths (files, or globs the shell expanded);
# with none, scan the whole tree's documents. Either way the modules are
# re-measured above, so a scoped run is still a real measurement.
list_files() {
	cd "$REPO" || exit 1
	if [ "$#" -gt 0 ]; then
		printf '%s\n' "$@"
		return
	fi
	printf '%s\n' $SCAN_FILES
	[ -d docs ] && find docs -type f \( -name '*.md' -o -name '*.txt' \) -print
}

list_files "$@" | sort -u > "$tmp"
echo "check-srcversion-docs: scanning $(wc -l < "$tmp") documents"

while IFS= read -r f; do
	[ -f "$REPO/$f" ] || continue
	if head -3 "$REPO/$f" 2>/dev/null | grep -qE 'HISTORICAL SNAPSHOT'; then
		banners=$((banners+1)); continue
	fi
	lineno=0
	while IFS= read -r line; do
		lineno=$((lineno+1))
		# srcversion-shaped tokens (21-24 uppercase hex)
		for tok in $(printf '%s' "$line" | grep -oE '\b[0-9A-F]{21,24}\b'); do
			in_measured "$tok" && { found=$((found+1)); continue; }
			in_fixed "$tok"    && continue
			if printf '%s' "$line" | grep -qE "$MARK_RE"; then
				found=$((found+1)); continue
			fi
			echo "FAIL: $f:$lineno states build srcversion $tok, measured:${MEASURED_SV}"
			bad=$((bad+1))
		done
		# recorded replacement-set byte sizes
		for tok in $(printf '%s' "$line" | grep -oE "\b($STALE_SZ_RE)\b" | tr -d ','); do
			in_meas_sz "$tok" && { found=$((found+1)); continue; }
			if printf '%s' "$line" | grep -qE "$MARK_RE"; then
				found=$((found+1)); continue
			fi
			echo "FAIL: $f:$lineno states build size $tok, measured:${MEASURED_SZ}"
			bad=$((bad+1))
		done
	done < "$REPO/$f"
done < "$tmp"

echo "check-srcversion-docs: $found stated build value(s) agree with the modules on disk now; $banners file(s) exempt as HISTORICAL SNAPSHOT"
if [ "$bad" -eq 0 ]; then
	echo "PASS: no document presents a stale build srcversion or size as the current state."
	exit 0
fi
echo "FAIL: $bad stale value(s); remove them, correct them to the measured value, or label them as a historical snapshot."
exit 1
