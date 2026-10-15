#!/usr/bin/env bash
# ONE COMMAND: replace the vendor GPU driver with this repo's build.
#
#   sudo bash tools/load-replacement-gpu.sh            # swap + verify
#   bash tools/load-replacement-gpu.sh --preflight     # check only, change nothing
#   sudo bash tools/load-replacement-gpu.sh --rollback # back to the vendor driver
#
# Order: preflight (kernel/vermagic/wedged-module check) -> unload vendor
# amdgpu+amdxcp -> insmod this repo's amdxcp.ko then amdgpu.ko -> verify PCI
# bind, /dev/dri/renderD128, /dev/kfd, live srcversion, dmesg -> roll back on
# any failure. Never edits the on-disk module tree.
set -u
cd "$(dirname "$0")/.." || exit 1
REPO="$PWD"
KVER="$(uname -r)"
WANT_KVER="${WANT_KVER:-7.0.0-38-generic}"
OT="${REPLACEMENT_OT:-$REPO/build/replacement/ot}"
AMDGPU="$OT/drivers/gpu/drm/amd/amdgpu/amdgpu.ko"
AMDXCP="$OT/drivers/gpu/drm/amd/amdxcp/amdxcp.ko"
GPU_PCI="${GPU_PCI:-0000:c5:00.0}"
FAIL=0
say() { printf '%s\n' "$*"; }
hr()  { printf '%s\n' "------------------------------------------------------------------"; }
bad() { say "  FAIL: $*"; FAIL=1; }

rollback() {
	hr; say "ROLLBACK: restoring the vendor GPU driver"
	for m in amdgpu amdxcp; do
		lsmod | grep -q "^$m " && { timeout 60 rmmod "$m" 2>&1 | sed 's/^/  /'; }
	done
	timeout 60 modprobe amdgpu 2>&1 | sed 's/^/  /'
	sleep 2
	local who; who="$(readlink "/sys/bus/pci/devices/$GPU_PCI/driver" 2>/dev/null || true)"
	local st;  st="$(awk '$1=="amdgpu"{print $5}' /proc/modules)"
	say "  after rollback: $GPU_PCI driver       = ${who:-<none>}"
	say "  after rollback: amdgpu module state   = ${st:-<not loaded>}"
	say "  after rollback: amdgpu srcversion     = $(cat /sys/module/amdgpu/srcversion 2>/dev/null || echo '<not loaded>')"
	# Only claim success on observable facts: the vendor module is Live under its
	# own name, and the GPU is actually bound to it. A module in a load/unload
	# state has never run its init, so its identity proves nothing.
	if [ "$st" != "Live" ]; then
		say "  NOT RESTORED: amdgpu is '${st:-<not loaded>}', not Live."
		say "                (a module in Unloading/Loading cannot be reloaded this boot;"
		say "                 the GPU stays unbound until a reboot)"
		return 1
	fi
	case "$who" in
		*amdgpu) say "  OK: vendor module Live and $GPU_PCI bound to it";;
		*)       say "  NOT RESTORED: amdgpu is Live but $GPU_PCI is bound to '${who:-<none>}'"
		         return 1;;
	esac
	return 0
}

if [ "${1:-}" = "--rollback" ]; then
	if rollback; then exit 0; else exit 1; fi
fi

hr; say "preflight"
[ "$KVER" = "$WANT_KVER" ] || bad "running kernel is $KVER, expected $WANT_KVER"
say "  kernel            : $KVER"
for ko in "$AMDXCP" "$AMDGPU"; do
	[ -f "$ko" ] || bad "missing $ko (run tools/check-loadable-replacement.sh first)"
done
if [ -f "$AMDGPU" ]; then
	vm="$(modinfo -F vermagic "$AMDGPU" | sed 's/[[:space:]]*$//')"
	if [ "$vm" = "$KVER SMP preempt mod_unload modversions" ]; then
		say "  vermagic          : $vm (matches)"
	else
		bad "vermagic '$vm' does not match $KVER"
	fi
	say "  our srcversion    : $(modinfo -F srcversion "$AMDGPU")"
fi

wedged=""
for m in amdgpu amdxcp amdoss_gpu; do
	st="$(awk -v m="$m" '$1==m{print $5}' /proc/modules)"
	case "$st" in
		Unloading|Loading) wedged="$wedged $m($st)";;
	esac
done
if [ -n "$wedged" ]; then
	bad "module(s) stuck in a load/unload state:$wedged"
	say "        -> the kernel cannot load or unload these again this boot."
	say "        -> reboot, then run: sudo bash tools/load-replacement-gpu.sh"
fi
if lsmod | grep -q '^amdgpu ' && [ -z "$wedged" ]; then
	holds="$(fuser -v /dev/dri/* 2>&1 | awk 'NR>1 && NF>1 {print $1}' | sort -u | tr '\n' ' ')"
	if [ -z "$holds" ]; then say "  /dev/dri holders  : <none>"; else say "  /dev/dri holders  : $holds (stop them if rmmod fails)"; fi
fi
if [ "${1:-}" = "--preflight" ]; then
	hr
	if [ "$FAIL" -eq 0 ]; then say "PREFLIGHT OK - load can proceed."; else say "PREFLIGHT BLOCKED - fix the FAIL lines above."; fi
	exit "$FAIL"
fi

hr; say "swapping vendor -> this repo's build"
for m in amdgpu amdxcp; do
	if lsmod | grep -q "^$m "; then
		timeout 120 rmmod "$m" 2>&1 | sed 's/^/  /'
		if lsmod | grep -q "^$m "; then bad "rmmod $m did not take (still resident)"; rollback; exit 1; fi
		say "  unloaded $m"
	fi
done
for ko in "$AMDXCP" "$AMDGPU"; do
	n="$(basename "${ko%.ko}")"
	timeout 120 insmod "$ko" 2>&1 | sed 's/^/  /'
	if lsmod | grep -q "^$n "; then say "  loaded   $n"; else bad "insmod $ko did not take"; rollback; exit 1; fi
done

hr; say "verify"
who="$(readlink "/sys/bus/pci/devices/$GPU_PCI/driver" 2>/dev/null || true)"
case "$who" in *amdgpu) say "  $GPU_PCI bound to amdgpu  OK";; *) bad "$GPU_PCI not bound to amdgpu (driver='${who:-<none>}')";; esac
live="$(cat /sys/module/amdgpu/srcversion 2>/dev/null)"
ours="$(modinfo -F srcversion "$AMDGPU")"
if [ "$live" = "$ours" ]; then say "  live srcversion   : $live (ours)  OK"; else bad "live srcversion '$live' is not ours ('$ours')"; fi
if [ -e /dev/kfd ]; then say "  /dev/kfd          : present  OK"; else bad "/dev/kfd missing"; fi
if [ -e /dev/dri/renderD128 ]; then say "  /dev/dri/renderD128: present  OK"; else bad "/dev/dri/renderD128 missing"; fi
errs="$(dmesg --level=err,warn 2>/dev/null | grep -i amdgpu | grep -viE 'taint' | tail -5)"
if [ -z "$errs" ]; then
	say "  dmesg             : no amdgpu err/warn  OK"
else
	say "  dmesg             :"; printf '    %s\n' "$errs"; bad "dmesg carries amdgpu errors"
fi

hr
if [ "$FAIL" -eq 0 ]; then
	say "PASS: $GPU_PCI runs this repo's amdgpu ($ours), vermagic $KVER, clean dmesg."
	say "      One command back to the vendor driver: sudo bash $0 --rollback"
else
	say "FAIL: see above."; rollback; exit 1
fi
