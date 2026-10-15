#!/usr/bin/env bash
# tools/check-phase1.sh - rerunnable acceptance instrument for PLAN-driver.md
# Phase 1: "bind our own module (owned identity)".
#
# PLAN-driver.md names a tools/check-phaseN.sh per phase. Phases 2-4 have theirs;
# Phase 1 did not, its acceptance living in tools/check-npu-identity.sh. This
# script is the missing thin instrument: it does not re-implement the identity
# checker, it builds the module, runs the real checker, and adds the one Phase 1
# item the checker does not name - the READINESS MEASUREMENT that the identity
# node reports the *running* module's real srcversion (not a literal).
#
# It prints one PASS/FAIL line per Phase 1 item and exits 0 only if all hold.
#
# Usage:  sudo tools/check-phase1.sh        (check-npu-identity.sh uses sudo)
# Safety: never unbinds/rebinds the live amdxdna or the GPU; never writes
# /lib/modules or /sys. Only insmods our own differently-named amdoss.ko and
# removes it again, exactly as check-npu-identity.sh already does.
set -u -o pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT" || exit 2

KO="${AMDOSS_KO:-$REPO_ROOT/build/amdoss.ko}"
MODVERSION="amdoss-0.1"
NPU_PCI="1022:17f0"
IDENTITY="/sys/kernel/debug/amdoss/identity"
SYSFS_SRCVERSION="/sys/module/amdoss/srcversion"

FAILS=0
ok()   { printf 'PASS: %s\n' "$*"; }
bad()  { printf 'FAIL: %s\n' "$*"; FAILS=$((FAILS+1)); }
hr()   { printf '\n== %s ==\n' "$*"; }

printf 'check-phase1: tree %s\n' "$REPO_ROOT"

# --- 1. build the owned module -------------------------------------------
hr "1. build the owned module (tools/build-npu-module.sh)"
if bash tools/build-npu-module.sh > "$REPO_ROOT/.build/check-phase1-build.log" 2>&1; then
    ok "build-npu-module.sh exit 0"
else
    bad "build-npu-module.sh failed; see .build/check-phase1-build.log"
fi
if [ -f "$KO" ]; then
    ok "artifact present: $KO ($(stat -c%s "$KO") bytes)"
else
    bad "no module artifact at $KO"
fi
V="$(modinfo -F version "$KO" 2>/dev/null)"
[ "$V" = "$MODVERSION" ] && ok "modinfo version is $MODVERSION" \
                         || bad "modinfo version is '${V:-<none>}', expected $MODVERSION"
D="$(modinfo -F description "$KO" 2>/dev/null)"
case "$D" in
    *"amdoss replacement driver"*) ok "modinfo description is ours: '$D'" ;;
    *) bad "modinfo description is not ours: '${D:-<none>}'" ;;
esac
N="$(modinfo -F name "$KO" 2>/dev/null)"
[ "$N" = "amdoss" ] && ok "module name is amdoss (distinct from stock amdxdna)" \
                    || bad "module name is '${N:-<none>}', expected amdoss"

# --- 2. the identity checker (insmod / identity node / rmmod / dmesg) ------
hr "2. tools/check-npu-identity.sh (identity node contract)"
if tools/check-npu-identity.sh; then
    ok "check-npu-identity.sh exit 0 (all identity steps passed)"
else
    bad "check-npu-identity.sh reported a failure"
fi

# --- 3. readiness measurement: identity node == running module srcversion --
hr "3. readiness measurement (identity node reports the RUNNING module)"
# Take the measurement live, so it is in this script's own output: insmod ours,
# read the identity node AND the running module's srcversion, require equality.
if insmod "$KO" 2>/dev/null; then
    if [ -r "$IDENTITY" ]; then
        ok "identity node readable: $IDENTITY"
    else
        bad "identity node not readable at $IDENTITY after insmod"
    fi
    LIVE_SRC="$(cat "$SYSFS_SRCVERSION" 2>/dev/null)"
    NODE_SRC="$(sed -n 's/^srcversion:[[:space:]]*//p' "$IDENTITY" 2>/dev/null)"
    NODE_NAME="$(sed -n 's/^name:[[:space:]]*//p' "$IDENTITY" 2>/dev/null)"
    printf 'readiness: identity node srcversion=%s  running /sys/module/amdoss/srcversion=%s\n' \
        "${NODE_SRC:-<none>}" "${LIVE_SRC:-<none>}"
    if [ -n "$LIVE_SRC" ] && [ "$NODE_SRC" = "$LIVE_SRC" ]; then
        ok "readiness measurement holds: identity node == running module srcversion ($LIVE_SRC)"
    else
        bad "readiness measurement failed: node='${NODE_SRC:-<none>}' != running='${LIVE_SRC:-<none>}'"
    fi
    [ "$NODE_NAME" = "amdoss" ] && ok "identity node reports name=amdoss" \
                                || bad "identity node name is '${NODE_NAME:-<none>}'"
    rmmod amdoss 2>/dev/null && ok "rmmod amdoss succeeded (one-command rollback)" \
                             || bad "rmmod amdoss failed"
else
    bad "insmod of $KO by explicit path failed"
fi

# --- 4. stock NPU driver untouched ---------------------------------------
hr "4. the stock NPU function is untouched"
if lspci -k -d "$NPU_PCI" 2>/dev/null | grep -q 'Kernel driver in use: amdxdna'; then
    ok "$NPU_PCI is still driven by stock amdxdna"
else
    bad "$NPU_PCI is not driven by stock amdxdna (or lspci unavailable)"
fi

# --- verdict -------------------------------------------------------------
hr "verdict"
if [ "$FAILS" -eq 0 ]; then
    echo "VERDICT: PASS - phase 1 acceptance holds (identity, identity node, readiness measurement, rollback)"
    exit 0
fi
echo "VERDICT: FAIL - $FAILS Phase 1 item(s) did not hold"
exit 1
