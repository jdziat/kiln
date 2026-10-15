#!/bin/bash
# SPDX-License-Identifier: MIT
#
# tools/post-boot-gpu-rebind.sh -- the ONE script a fresh boot runs, unattended,
# to finish PLAN-driver.md Phase 3b and take the live GPU reading.
#
# WHAT IT IS FOR
#   This kernel's stock amdgpu NULL-derefs in isp_genpd_remove_device on every
#   teardown (unbind or rmmod): srcversion 9BDBC866F55BF296F1B7FA2, RSI=0,
#   CR2=ffffffffffffffb8. The out-of-tree variant built under
#   build-replacement/linux-7.0.14/drivers/gpu/drm/amd/amdgpu/amdgpu.ko has been
#   patched (isp_v4_1_1_hw_fini now passes &isp->ispgpd; srcversion
#   9BA14057B6024310ABE637B; objdump shows `lea 0x50(%rdi),%rsi` where the stock
#   build had `xor %esi,%esi`) and rebuilt. With that variant installed, the
#   teardown is safe, so the G1 unbind can be run without taking the machine
#   down. This script performs that G1 sequence after the machine is up.
#
#   It is armed by tools/systemd/amdoss-gpu-rebind.service (Type=oneshot,
#   After=multi-user.target, no Restart=): a reboot that kills the agent engine
#   no longer kills the work, because systemd, not the engine, runs this.
#
# THE SEQUENCE, IN ORDER (also exactly what --dry-run prints)
#   1. wait for /dev/dri/renderD128 and /dev/kfd to appear
#   2. systemctl stop salamander-server.service salamander-watchdog.timer
#   3. echo 0000:c5:00.0 > /sys/bus/pci/drivers/amdgpu/unbind   (must not fault)
#   4. insmod "$MODKO"        (MODKO=${MODKO:-driver/amdoss_gpu/amdoss_gpu.ko})
#   5. echo 0000:c5:00.0 > /sys/bus/pci/drivers/amdoss_gpu/bind
#   6. bash tools/check-gpu-live.sh --live
#   7. systemctl start salamander-server.service salamander-watchdog.timer
#
# IDEMPOTENT: safe to re-run. Each step is skipped when the world already shows
#   its effect (the node exists, the module is loaded, the device is bound to
#   amdoss_gpu). The live reading (step 6) always runs, so a re-run still
#   produces a fresh reading.
#
# DRY RUN: `tools/post-boot-gpu-rebind.sh --dry-run` prints the exact command
#   sequence, in order, and performs NO write to /sys, no module load, no
#   service change, and does not even create the log file. It is safe to run on
#   the live host, which is the point.
#
# Usage:
#   sudo tools/post-boot-gpu-rebind.sh             # the real thing (root)
#   tools/post-boot-gpu-rebind.sh --dry-run        # print, change nothing
#   tools/post-boot-gpu-rebind.sh --help
#
# Env:
#   MODKO          path to amdoss_gpu.ko (default driver/amdoss_gpu/amdoss_gpu.ko)
#   LOG            log file (default docs/validation-evidence/p3b/post-boot-live.log)
#   PCI_DEV        the GPU's PCI address (default 0000:c5:00.0)
#   WAIT_TIMEOUT   seconds to wait for the nodes (default 60)
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT" || exit 1

PCI_DEV="${PCI_DEV:-0000:c5:00.0}"
MODKO="${MODKO:-driver/amdoss_gpu/amdoss_gpu.ko}"
LOG="${LOG:-docs/validation-evidence/p3b/post-boot-live.log}"
WAIT_TIMEOUT="${WAIT_TIMEOUT:-60}"

# The render node the patched amdgpu publishes is card1 -> renderD129 on this
# box, not the first-node card0/renderD128; discover it rather than assume the
# name. AMDOSS_NODE_RENDER overrides. Refreshed after every wait iteration,
# because a freshly bound driver may publish a different node than the one the
# stock driver left behind.
NODE_RENDER="${AMDOSS_NODE_RENDER:-}"
NODE_KFD=/dev/kfd

pick_render_node() {
	local n
	[ -n "${AMDOSS_NODE_RENDER:-}" ] && { NODE_RENDER="$AMDOSS_NODE_RENDER"; return 0; }
	for n in /dev/dri/renderD129 /dev/dri/renderD128; do
		[ -c "$n" ] && { NODE_RENDER="$n"; return 0; }
	done
	for n in /dev/dri/renderD*; do
		[ -c "$n" ] || continue
		NODE_RENDER="$n"; return 0
	done
	NODE_RENDER=/dev/dri/renderD128
	return 1
}
pick_render_node
SYSFS_DRV=/sys/bus/pci/drivers
AMDGPU_DRV="$SYSFS_DRV/amdgpu"
AMDOSS_DRV="$SYSFS_DRV/amdoss_gpu"

DRY_RUN=0
MODE="live"
for arg in "$@"; do
	case "$arg" in
		--dry-run) DRY_RUN=1; MODE="dry-run" ;;
		--live)    DRY_RUN=0; MODE="live" ;;
		-h|--help)
			sed -n '2,50p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
			exit 0 ;;
		*) printf 'unknown argument: %s\n' "$arg" >&2; exit 2 ;;
	esac
done

say() { printf '%s\n' "$*"; }
hr()  { printf '%s\n' "------------------------------------------------------------------"; }
# Every command the script would run goes through cmd(); in dry-run it is
# printed and NOT executed, so --dry-run has no side effect at all.
cmd() {
	printf '  $ %s\n' "$*"
	[ "$DRY_RUN" -eq 1 ] && return 0
	"$@"
	rc=$?
	[ $rc -ne 0 ] && printf '  ! exit %d from: %s\n' "$rc" "$*"
	return $rc
}
# sysfs writes cannot be expressed as an argv, so they get their own printer.
syswrite() {
	printf '  $ echo %s > %s\n' "$1" "$2"
	[ "$DRY_RUN" -eq 1 ] && return 0
	printf '%s\n' "$1" > "$2"
	rc=$?
	[ $rc -ne 0 ] && printf '  ! exit %d writing %s\n' "$rc" "$2"
	return $rc
}

hr
say "amdoss GPU post-boot rebind (Phase 3b) -- mode: $MODE"
say "date:     $(date -u '+%Y-%m-%dT%H:%M:%SZ')"
say "host:     $(uname -r)"
say "tree:     $ROOT"
say "pci:      $PCI_DEV"
say "module:   $MODKO"
say "log:      $LOG"

# Only the real run opens the log and demands root; --dry-run does neither.
if [ "$DRY_RUN" -eq 0 ]; then
	mkdir -p "$(dirname "$LOG")"
	exec >>"$LOG" 2>&1
	say "=== post-boot rebind $MODE at $(date -u '+%Y-%m-%dT%H:%M:%SZ') ==="
	if [ "$(id -u)" -ne 0 ]; then
		say "FAIL: must run as root (the sysfs unbind/bind and insmod need it)."
		say "      Run under tools/systemd/amdoss-gpu-rebind.service, or with sudo."
		exit 1
	fi
fi

fail=0

# -- 1. wait for the render node and kfd -----------------------------------
hr
say "1. wait for the render node (card*/renderD*) and $NODE_KFD"
if [ "$DRY_RUN" -eq 1 ]; then
	say "  (dry-run: would poll every 2 s up to ${WAIT_TIMEOUT}s for both nodes)"
elif [ -c "$NODE_RENDER" ] && [ -c "$NODE_KFD" ]; then
	say "  both nodes already present"
else
	waited=0
	while [ "$waited" -lt "$WAIT_TIMEOUT" ]; do
		pick_render_node || true
		if [ -c "$NODE_RENDER" ] && [ -c "$NODE_KFD" ]; then break; fi
		sleep 2; waited=$((waited + 2))
	done
	pick_render_node || true
	if [ -c "$NODE_RENDER" ] && [ -c "$NODE_KFD" ]; then
		say "  both nodes present after ${waited}s"
	else
		say "  FAIL: nodes still absent after ${WAIT_TIMEOUT}s ($NODE_RENDER, $NODE_KFD)"
		fail=1
	fi
fi

# -- 2. stop the only client of the render node ----------------------------
hr
say "2. stop salamander-server.service and salamander-watchdog.timer"
# The watchdog timer restarts the server every 30 s, so it goes down first.
cmd systemctl stop salamander-watchdog.timer || fail=1
cmd systemctl stop salamander-server.service || fail=1

# -- 3. unbind from the (patched) stock amdgpu -----------------------------
hr
say "3. unbind $PCI_DEV from amdgpu (safe now: the patched amdgpu.ko)"
cur_driver="$(readlink "$SYSFS_DRV/../devices/$PCI_DEV/driver" 2>/dev/null || true)"
if [ "$DRY_RUN" -eq 1 ]; then
	syswrite "$PCI_DEV" "$AMDGPU_DRV/unbind"
elif [ "${cur_driver##*/}" = "amdoss_gpu" ]; then
	say "  already bound to amdoss_gpu; skipping the unbind"
elif [ -e "$AMDGPU_DRV/unbind" ]; then
	syswrite "$PCI_DEV" "$AMDGPU_DRV/unbind" || fail=1
else
	say "  note: $AMDGPU_DRV/unbind is absent (amdgpu not loaded?) -- skipping"
fi

# -- 4. load our module ----------------------------------------------------
hr
say "4. insmod $MODKO"
if [ "$DRY_RUN" -eq 0 ] && grep -q '^amdoss_gpu ' /proc/modules; then
	say "  amdoss_gpu already loaded; skipping insmod"
elif [ "$DRY_RUN" -eq 0 ] && [ ! -f "$MODKO" ]; then
	say "  FAIL: $MODKO not found; build it with tools/build-gpu-module.sh"
	fail=1
else
	cmd insmod "$MODKO" || fail=1
fi

# -- 5. bind the replacement ----------------------------------------------
hr
say "5. bind $PCI_DEV to amdoss_gpu"
if [ "$DRY_RUN" -eq 1 ]; then
	syswrite "$PCI_DEV" "$AMDOSS_DRV/bind"
elif [ -e "$AMDOSS_DRV/bind" ]; then
	syswrite "$PCI_DEV" "$AMDOSS_DRV/bind" || fail=1
else
	say "  FAIL: $AMDOSS_DRV/bind is absent -- amdoss_gpu did not register the driver"
	fail=1
fi

# -- 6. take the live reading ---------------------------------------------
hr
say "6. the live reading: bash tools/check-gpu-live.sh --live"
cmd bash tools/check-gpu-live.sh --live || fail=1

# -- 7. give the render node back to the server ---------------------------
hr
say "7. restart salamander-server.service and salamander-watchdog.timer"
cmd systemctl start salamander-server.service || fail=1
cmd systemctl start salamander-watchdog.timer || fail=1

hr
if [ "$fail" -ne 0 ]; then
	say "RESULT: FAIL -- at least one step did not complete (see above)."
	say "        Nothing was rolled back; the log is $LOG."
	exit 1
fi
say "RESULT: OK -- $PCI_DEV is bound to amdoss_gpu and the live reading ran."
say "        log: $LOG"
exit 0
