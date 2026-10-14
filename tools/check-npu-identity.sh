#!/usr/bin/env bash
#
# check-npu-identity.sh - prove the built amdoss module carries OUR identity,
# loads alongside the stock amdxdna driver, and leaves the machine as found.
#
# What it proves, in order (each step prints PASS or FAIL):
#   1. modinfo of the built .ko reports version amdoss-0.1 and a description
#      that is ours, not the string "amdxdna driver".
#   2. the built .ko basename is amdoss.ko and its module name is amdoss, so it
#      is a different module from the stock amdxdna and can coexist with it.
#   3. insmod of that .ko by explicit path succeeds.
#   4. immediately after insmod - before any bind or rebind - the identity file
#      /sys/kernel/debug/amdoss/identity exists, is readable, and its contents
#      match amdoss, amdoss-0.1 and the srcversion reported by
#      /sys/module/amdoss/srcversion (the srcversion cross-check: the identity
#      node must report the running module's real srcversion, not a literal).
#   5. rmmod amdoss succeeds and afterwards the identity path is gone.
#   6. lspci -k shows 1022:17f0 still driven by the stock amdxdna after our
#      rmmod.
#   7. the dmesg output added by our insmod/rmmod window (the dmesg cleanliness
#      check) contains no WARNING, BUG, Oops, panic or call trace.
#
# Safety contract: this script NEVER unbinds, rebinds, or rmmods the live NPU
# driver (amdxdna, bound to 1022:17f0) and never touches the GPU. It only
# insmods our own differently-named module by explicit path and removes it
# again. State is restored on any failure through an EXIT trap.
#
# Usage:  sudo tools/check-npu-identity.sh            (sudo is used internally)
#         AMDOSS_KO=/abs/path/amdoss.ko tools/check-npu-identity.sh
#
# Exit status: 0 only when every step passed.

set -u -o pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

MODNAME="amdoss"
MODVERSION="amdoss-0.1"
STOCK_MODNAME="amdxdna"
STOCK_KO="/lib/modules/$(uname -r)/updates/dkms/amdxdna.ko"
IDENTITY_DBGFS="/sys/kernel/debug/amdoss/identity"
IDENTITY_DBGFS_DIR="/sys/kernel/debug/amdoss"
SYSFS_IDENTITY="/sys/module/amdoss/identity"
SYSFS_SRCVERSION="/sys/module/amdoss/srcversion"
NPU_PCI="1022:17f0"

FAILED=0
LOADED=0
WINDOW_START_TS=0

# ---------------------------------------------------------------------------
# privilege handling: run with sudo where needed, non-interactively.
# ---------------------------------------------------------------------------
if [ "$(id -u)" -eq 0 ]; then
    PRIV=()
else
    PRIV=(sudo -n)
fi
run_priv() { "${PRIV[@]}" "$@"; }

say()  { printf '%s\n' "$*"; }
pass() { printf 'PASS: %s\n' "$*"; }
fail() { printf 'FAIL: %s\n' "$*"; FAILED=$((FAILED + 1)); }
warn() { printf 'WARN: %s\n' "$*"; }

# Restore state on any exit path: if we loaded the module and are still loaded,
# unload it again. Never touches amdxdna.
restore_state() {
    if [ "$LOADED" -eq 1 ]; then
        say "restore: removing $MODNAME (leaving the machine as found)"
        run_priv rmmod "$MODNAME" 2>/dev/null || true
        LOADED=0
    fi
}
trap restore_state EXIT

# ---------------------------------------------------------------------------
# Locate the built module (build/amdoss.ko from tools/build-npu-module.sh).
# ---------------------------------------------------------------------------
KO="${AMDOSS_KO:-}"
if [ -z "$KO" ]; then
    for cand in "$REPO_ROOT/build/$MODNAME.ko" "$REPO_ROOT/build/$MODNAME/$MODNAME.ko" \
                "$REPO_ROOT/driver/amdxdna/$MODNAME.ko"; do
        if [ -f "$cand" ]; then KO="$cand"; break; fi
    done
fi
if [ -z "$KO" ] || [ ! -f "$KO" ]; then
    say "FATAL: built module not found (looked for build/$MODNAME.ko under $REPO_ROOT)."
    say "       Build it first: tools/build-npu-module.sh"
    exit 2
fi
say "== check-npu-identity: repo=$REPO_ROOT ko=$KO =="

if ! run_priv true 2>/dev/null; then
    say "FATAL: need root to insmod/rmmod; 'sudo -n true' failed. Run as root or grant non-interactive sudo."
    exit 2
fi

# Precondition: our module must not already be loaded, or the observation
# window is not ours. (amdxdna being loaded is expected and is never touched.)
if lsmod | awk '{print $1}' | grep -qx "$MODNAME"; then
    say "FATAL: $MODNAME is already loaded; unload it first (sudo rmmod $MODNAME) so the window is attributable."
    exit 2
fi

STOCK_LOADED_BEFORE=$(lsmod | awk '{print $1}' | grep -cx "$STOCK_MODNAME" || true)
STOCK_SRCV_BEFORE=""
[ -r "/sys/module/$STOCK_MODNAME/srcversion" ] && STOCK_SRCV_BEFORE=$(cat "/sys/module/$STOCK_MODNAME/srcversion")

# ---------------------------------------------------------------------------
# Step 1: modinfo version and description.
# ---------------------------------------------------------------------------
MOD_VERSION=$(modinfo -F version "$KO" 2>/dev/null || true)
MOD_DESC=$(modinfo -F description "$KO" 2>/dev/null || true)
say "-- step 1: modinfo version=$MOD_VERSION description=$MOD_DESC"
if [ "$MOD_VERSION" = "$MODVERSION" ]; then
    pass "step 1a: modinfo version is $MODVERSION"
else
    fail "step 1a: modinfo version is '${MOD_VERSION:-<none>}', expected '$MODVERSION'"
fi
if [ -z "$MOD_DESC" ]; then
    fail "step 1b: modinfo description is empty"
elif [ "$(printf '%s' "$MOD_DESC" | tr -d '[:space:]')" = "amdxdnadriver" ]; then
    fail "step 1b: modinfo description is the stock string 'amdxdna driver'; it must be ours"
else
    pass "step 1b: modinfo description is ours: '$MOD_DESC'"
fi

# ---------------------------------------------------------------------------
# Step 2: basename and module name are ours, and distinct from the stock name.
# ---------------------------------------------------------------------------
KO_BASE=$(basename "$KO")
MOD_NAME=$(modinfo -F name "$KO" 2>/dev/null || true)
STOCK_NAME=""
if [ -f "$STOCK_KO" ]; then
    STOCK_NAME=$(modinfo -F name "$STOCK_KO" 2>/dev/null || true)
fi
say "-- step 2: basename=$KO_BASE name=$MOD_NAME stock_name=${STOCK_NAME:-<missing>}"
if [ "$KO_BASE" = "$MODNAME.ko" ]; then
    pass "step 2a: built .ko basename is $MODNAME.ko"
else
    fail "step 2a: built .ko basename is '$KO_BASE', expected '$MODNAME.ko'"
fi
if [ "$MOD_NAME" = "$MODNAME" ]; then
    pass "step 2b: module name is $MODNAME"
else
    fail "step 2b: module name is '${MOD_NAME:-<none>}', expected '$MODNAME'"
fi
if [ -f "$STOCK_KO" ] && [ "$STOCK_NAME" = "$STOCK_MODNAME" ] && [ "$MOD_NAME" != "$STOCK_MODNAME" ]; then
    pass "step 2c: '$MOD_NAME' != stock '$STOCK_NAME' ($STOCK_KO), so the two can coexist"
else
    fail "step 2c: could not prove module-name distinctness from stock $STOCK_MODNAME (stock_ko=$STOCK_KO, stock_name='${STOCK_NAME:-<none>}')"
fi

# ---------------------------------------------------------------------------
# Step 3: insmod by explicit path.
# ---------------------------------------------------------------------------
say "-- step 3: insmod $KO"
# The exact left edge of our observation window: the dmesg clock is its own
# monotonic clock (not /proc/uptime), so the boundary is the newest timestamp
# already in the ring at this moment. Any later line is ours.
WINDOW_START_TS=$(run_priv dmesg 2>/dev/null | sed -n 's/^\[\( *[0-9][0-9]*\)\.\([0-9]*\)\].*/\1.\2/p' | tail -n1)
WINDOW_START_TS="${WINDOW_START_TS:-0}"
INSMOD_ERR=$(run_priv insmod "$KO" 2>&1)
INSMOD_RC=$?
if [ "$INSMOD_RC" -eq 0 ] && [ -d "/sys/module/$MODNAME" ]; then
    LOADED=1
    pass "step 3: insmod by explicit path succeeded (/sys/module/$MODNAME present)"
else
    fail "step 3: insmod failed (rc=$INSMOD_RC): ${INSMOD_ERR:-<no stderr>}"
    # Distinguish the common Secure Boot rejection so the reader is not misled.
    if run_priv dmesg 2>/dev/null | tail -n 20 | grep -qE 'module verification failed|Key was rejected by service|Loading of unsigned module is rejected'; then
        warn "the kernel rejected the module signature (Secure Boot module verification). Sign it or boot with enforcement off; this is not an identity defect."
    fi
fi

# ---------------------------------------------------------------------------
# Step 4: identity file, read immediately after insmod, before any rebind.
# ---------------------------------------------------------------------------
if [ "$LOADED" -eq 1 ]; then
    say "-- step 4: reading $IDENTITY_DBGFS (no bind/rebind is performed by this script)"
    if run_priv test -e "$IDENTITY_DBGFS" && run_priv test -r "$IDENTITY_DBGFS"; then
        ID_BODY=$(run_priv cat "$IDENTITY_DBGFS" 2>/dev/null || true)
        ID_NAME=$(printf '%s\n' "$ID_BODY" | sed -n 's/^[[:space:]]*name:[[:space:]]*//p' | head -n1)
        ID_VERSION=$(printf '%s\n' "$ID_BODY" | sed -n 's/^[[:space:]]*version:[[:space:]]*//p' | head -n1)
        ID_SRCV=$(printf '%s\n' "$ID_BODY" | sed -n 's/^[[:space:]]*srcversion:[[:space:]]*//p' | head -n1)
        SYS_SRCV=$(run_priv cat "$SYSFS_SRCVERSION" 2>/dev/null || true)
        say "   identity: name='$ID_NAME' version='$ID_VERSION' srcversion='$ID_SRCV'"
        say "   /sys/module/$MODNAME/srcversion='$SYS_SRCV'"
        if [ "$ID_NAME" = "$MODNAME" ]; then
            pass "step 4a: identity file exists, is readable, and reports name=$MODNAME"
        else
            fail "step 4a: identity name is '${ID_NAME:-<none>}', expected '$MODNAME'"
        fi
        if [ "$ID_VERSION" = "$MODVERSION" ]; then
            pass "step 4b: identity reports version=$MODVERSION"
        else
            fail "step 4b: identity version is '${ID_VERSION:-<none>}', expected '$MODVERSION'"
        fi
        if [ -n "$ID_SRCV" ] && [ -n "$SYS_SRCV" ] && [ "$ID_SRCV" = "$SYS_SRCV" ]; then
            pass "step 4c: srcversion cross-check holds: identity '$ID_SRCV' == /sys/module/$MODNAME/srcversion '$SYS_SRCV'"
        else
            fail "step 4c: srcversion cross-check failed: identity '${ID_SRCV:-<none>}' vs /sys/module/$MODNAME/srcversion '${SYS_SRCV:-<none>}'"
        fi
        # The sysfs twin is the debugfs-independent surface; report it too.
        if run_priv test -r "$SYSFS_IDENTITY"; then
            say "   sysfs twin ($SYSFS_IDENTITY): $(run_priv cat "$SYSFS_IDENTITY" 2>/dev/null | tr '\n' '|')"
        fi
    else
        fail "step 4: identity file $IDENTITY_DBGFS does not exist or is not readable (debugfs mounted? $(grep -c ' /sys/kernel/debug ' /proc/mounts) mount entries)"
    fi
else
    fail "step 4: not evaluated - insmod did not succeed, so the identity node was never created"
fi

# ---------------------------------------------------------------------------
# Step 5: rmmod, then the identity path is gone.
# ---------------------------------------------------------------------------
if [ "$LOADED" -eq 1 ]; then
    say "-- step 5: rmmod $MODNAME"
    RMMOD_ERR=$(run_priv rmmod "$MODNAME" 2>&1)
    RMMOD_RC=$?
    if [ "$RMMOD_RC" -eq 0 ]; then
        LOADED=0
        pass "step 5a: rmmod $MODNAME succeeded"
    else
        fail "step 5a: rmmod $MODNAME failed (rc=$RMMOD_RC): ${RMMOD_ERR:-<no stderr>}"
    fi
    if [ "$RMMOD_RC" -eq 0 ] && ! run_priv test -e "$IDENTITY_DBGFS" && [ ! -e "$SYSFS_IDENTITY" ]; then
        pass "step 5b: identity path is gone after rmmod ($IDENTITY_DBGFS and $SYSFS_IDENTITY absent)"
    else
        fail "step 5b: identity path still present after rmmod ($IDENTITY_DBGFS dir=$(run_priv test -e "$IDENTITY_DBGFS_DIR" && echo present || echo absent), $SYSFS_IDENTITY=$( [ -e "$SYSFS_IDENTITY" ] && echo present || echo absent ))"
    fi
else
    fail "step 5: not evaluated - module was not loaded by this script"
fi

# ---------------------------------------------------------------------------
# Step 6: the stock amdxdna is still bound to 1022:17f0, untouched.
# ---------------------------------------------------------------------------
say "-- step 6: lspci -k -d $NPU_PCI"
LSPCI_OUT=$(lspci -k -nn -d "$NPU_PCI" 2>/dev/null || true)
say "$LSPCI_OUT"
if printf '%s\n' "$LSPCI_OUT" | grep -q "Kernel driver in use: $STOCK_MODNAME"; then
    pass "step 6: $NPU_PCI is still driven by the stock $STOCK_MODNAME after our rmmod"
else
    fail "step 6: $NPU_PCI is not driven by $STOCK_MODNAME after our rmmod (lspci output above)"
fi
STOCK_LOADED_AFTER=$(lsmod | awk '{print $1}' | grep -cx "$STOCK_MODNAME" || true)
STOCK_SRCV_AFTER=""
[ -r "/sys/module/$STOCK_MODNAME/srcversion" ] && STOCK_SRCV_AFTER=$(cat "/sys/module/$STOCK_MODNAME/srcversion")
if [ "$STOCK_LOADED_BEFORE" = "$STOCK_LOADED_AFTER" ] && [ "$STOCK_SRCV_BEFORE" = "$STOCK_SRCV_AFTER" ]; then
    pass "step 6b: stock $STOCK_MODNAME presence/srcversion unchanged ($STOCK_SRCV_BEFORE)"
else
    fail "step 6b: stock $STOCK_MODNAME changed: loaded $STOCK_LOADED_BEFORE->$STOCK_LOADED_AFTER, srcversion '$STOCK_SRCV_BEFORE'->'$STOCK_SRCV_AFTER'"
fi

# ---------------------------------------------------------------------------
# Step 7: dmesg cleanliness over exactly our insmod/rmmod window.
# ---------------------------------------------------------------------------
say "-- step 7: dmesg cleanliness over the insmod/rmmod window (boundary t=${WINDOW_START_TS}s)"
# The ring buffer may be saturated, so a line count is not a window: select the
# lines whose monotonic timestamp is at or after the moment before insmod.
WINDOW=$(run_priv dmesg 2>/dev/null | awk -v t="$WINDOW_START_TS" '
    match($0, /^\[[ ]*[0-9]+\.[0-9]+\]/) {
        ts = substr($0, RSTART + 1, RLENGTH - 2) + 0;
        if (ts > t) print;
    }')
WINDOW_LINES=$(printf '%s\n' "$WINDOW" | grep -c . || true)
say "   window: $WINDOW_LINES line(s) of kernel log newer than the pre-insmod boundary t=${WINDOW_START_TS}s"
if [ "$WINDOW_LINES" -gt 0 ]; then
    printf '%s\n' "$WINDOW" | sed 's/^/   | /'
fi
BAD=$(printf '%s\n' "$WINDOW" | grep -nE 'WARNING|BUG:|Oops|panic|Call Trace' || true)
if [ -z "$BAD" ]; then
    pass "step 7: no WARNING, BUG, Oops, panic or call trace in the insmod/rmmod window"
else
    fail "step 7: the insmod/rmmod window contains unclean output: $(printf '%s' "$BAD" | tr '\n' ';')"
fi

# ---------------------------------------------------------------------------
say "== summary =="
if [ "$FAILED" -eq 0 ]; then
    say "check-npu-identity: OK (all steps passed)"
    exit 0
fi
say "check-npu-identity: FAIL ($FAILED failed step(s))"
exit 1
