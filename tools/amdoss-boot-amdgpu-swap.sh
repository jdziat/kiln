#!/bin/bash
#
# amdoss-boot-amdgpu-swap.sh -- boot-time displacement of the stock amdgpu by
# the patched module, driven by an `install` directive in
# /etc/modprobe.d/zz-amdoss-fold-amdgpu.conf.
#
# WHY THIS EXISTS
#   The stock (distro) amdgpu is srcversion 9BDBC866F55BF296F1B7FA2. On ANY
#   teardown -- unbind or rmmod -- it NULL-derefs in isp_genpd_remove_device()
#   with RSI=0 and CR2=ffffffffffffffb8. That is the x86-64 `xor %esi,%esi`
#   the distro build has where the patched build has `lea 0x50(%rdi),%rsi`.
#   The patched module we want loaded at boot is srcversion
#   9BA14057B6024310ABE637B.
#
# HOW IT IS REACHED
#   driver/intree-fold/masking.md: `install` is the ONE directive that
#   overrides name resolution. zz-amdoss-fold-amdgpu.conf therefore makes both
#   the boot-time udev alias autoload and a plain `modprobe amdgpu` run THIS
#   script instead of insmod'ing /lib/modules/<kver>/.../amdgpu.ko.zst.
#
# THE TRAP THIS SOLVES
#   `insmod <path>` does NOT resolve dependencies, so a bare
#   `install amdgpu /sbin/insmod /path/amdgpu.ko` fails at boot on unknown
#   symbols (the patched amdgpu's depends are listed below). This wrapper
#   therefore loads every dependency BY NAME first -- the stock copies of the
#   dependencies are fine, only amdgpu itself is broken -- and only then
#   insmods the PATCHED amdgpu.ko. Worst case the insmod fails and we fall
#   back to `modprobe --ignore-install amdgpu`, i.e. exactly today's behaviour
#   (stock amdgpu loaded by name).
#
# SAFETY
#   * Never writes to /lib/modules (the stock .ko.zst is never replaced).
#   * Never writes to /sys and never alters any service.
#   * Never reboots, never rmmods, never unbinds the live device.
#   * --dry-run prints the exact command sequence and changes nothing.
#
# USAGE
#   amdoss-boot-amdgpu-swap.sh [--dry-run] [module-option ...]
#
#   At boot, kmod appends the `options amdgpu ...` set from
#   /etc/modprobe.d/amdgpu.conf to the install command line, so those options
#   arrive here as "$@" and are handed straight to insmod.
#
# EXIT STATUS
#   0  only when the loaded amdgpu srcversion equals EXPECTED_SRCVERSION
#      (9BA14057B6024310ABE637B) -- i.e. only when the PATCHED module is the
#      one that loaded.
#   1  otherwise: the insmod failed and the stock module was loaded as the
#      fallback, or an already-loaded amdgpu is not the patched one.
#
# ENV
#   AMDOSS_PATCHED_AMDGPU_KO   override the patched module path
#   AMDOSS_EXPECTED_SRCVERSION override the expected srcversion
#   AMDOSS_DEP_MODULES         space-separated override of the dependency list
#
set -u

PATCHED_AMDGPU_KO="${AMDOSS_PATCHED_AMDGPU_KO:-/home/jdziat/code/xdna-driver/build-replacement/linux-7.0.14/drivers/gpu/drm/amd/amdgpu/amdgpu.ko}"
EXPECTED_SRCVERSION="${AMDOSS_EXPECTED_SRCVERSION:-9BA14057B6024310ABE637B}"
MODPROBE="${AMDOSS_MODPROBE:-/sbin/modprobe}"
INSMOD="${AMDOSS_INSMOD:-/sbin/insmod}"
[ -x "$MODPROBE" ] || MODPROBE="$(command -v modprobe || echo modprobe)"
[ -x "$INSMOD" ]   || INSMOD="$(command -v insmod || echo insmod)"

# Dependency names in load order, measured on this host from
# `modprobe --show-depends amdgpu`. The stock copies of these are correct; only
# amdgpu itself carries the isp_genpd_remove_device() bug.
BUILTIN_DEP_MODULES="wmi video i2c-algo-bit rc-core cec drm_display_helper drm_suballoc_helper drm_exec ttm drm_ttm_helper drm_buddy gpu-sched drm_panel_backlight_quirks amdxcp"

DRY_RUN=0
ARGS=()
for a in "$@"; do
    case "$a" in
        --dry-run) DRY_RUN=1 ;;
        *)         ARGS+=("$a") ;;
    esac
done

log() { printf 'amdoss-boot-amdgpu-swap: %s\n' "$*" >&2; }

loaded_srcversion() {
    if [ -r /sys/module/amdgpu/srcversion ]; then
        cat /sys/module/amdgpu/srcversion
    fi
}

# Print the dependency names, in load order, one per line. Derived from the
# live modules.dep when possible, else the built-in list.
dep_names() {
    if [ -n "${AMDOSS_DEP_MODULES:-}" ]; then
        printf '%s\n' $AMDOSS_DEP_MODULES
        return 0
    fi
    local names
    names=$("$MODPROBE" --ignore-install --show-depends amdgpu 2>/dev/null \
        | awk '/^insmod/ { n=$2; sub(/.*\//,"",n); sub(/\.ko($|\.zst$|\.xz$|\.gz$)/,"",n); print n }' \
        | grep -vx 'amdgpu' || true)
    if [ -n "$names" ]; then
        printf '%s\n' "$names"
    else
        printf '%s\n' $BUILTIN_DEP_MODULES
    fi
}

if [ "$DRY_RUN" -eq 1 ]; then
    log "--dry-run: printing the exact command sequence; nothing is changed"
    log "patched module:    $PATCHED_AMDGPU_KO"
    log "expected srcversion: $EXPECTED_SRCVERSION"
    # Fingerprints taken before printing, so the invariant checks below compare
    # the state across the whole dry run.
    modules_before="$(sort /proc/modules 2>/dev/null | md5sum | cut -d' ' -f1)"
    if [ -e /sys/module/amdgpu/srcversion ]; then
        sysver_before="$(stat -c '%Y %s' /sys/module/amdgpu/srcversion 2>/dev/null)"
    else
        sysver_before="<absent>"
    fi
    svc_before="$(systemctl show -p ActiveState systemd-modules-load.service 2>/dev/null || echo '<unavailable>')"
    printf '# step 1: load dependencies by NAME (stock copies are correct)\n'
    while read -r m; do
        [ -n "$m" ] || continue
        printf '%s %s\n' "$MODPROBE" "$m"
    done < <(dep_names)
    printf '# step 2: insmod the PATCHED amdgpu (no dependency resolution here)\n'
    printf '%s %s' "$INSMOD" "$PATCHED_AMDGPU_KO"
    for a in "${ARGS[@]+"${ARGS[@]}"}"; do printf ' %s' "$a"; done
    printf '\n'
    printf '# step 3: print the loaded srcversion and require %s\n' "$EXPECTED_SRCVERSION"
    printf 'cat /sys/module/amdgpu/srcversion\n'
    printf '# --dry-run made no change: no write to /sys, no module loaded, no service touched\n'
    # --- the three invariants, checked rather than asserted ---
    modules_after="$(sort /proc/modules 2>/dev/null | md5sum | cut -d' ' -f1)"
    if [ -e /sys/module/amdgpu/srcversion ]; then
        sysver_after="$(stat -c '%Y %s' /sys/module/amdgpu/srcversion 2>/dev/null)"
    else
        sysver_after="<absent>"
    fi
    svc_after="$(systemctl show -p ActiveState systemd-modules-load.service 2>/dev/null || echo '<unavailable>')"
    rc=0
    if [ "$modules_before" = "$modules_after" ]; then
        printf 'DRY-RUN CHECK ok: no module loaded (/proc/modules fingerprint %s unchanged)\n' "$modules_after"
    else
        printf 'DRY-RUN CHECK FAIL: /proc/modules changed (%s -> %s)\n' "$modules_before" "$modules_after"; rc=1
    fi
    if [ "$sysver_before" = "$sysver_after" ]; then
        printf 'DRY-RUN CHECK ok: nothing written to /sys (/sys/module/amdgpu/srcversion %s unchanged)\n' "$sysver_after"
    else
        printf 'DRY-RUN CHECK FAIL: /sys/module/amdgpu/srcversion changed (%s -> %s)\n' "$sysver_before" "$sysver_after"; rc=1
    fi
    if [ "$svc_before" = "$svc_after" ]; then
        printf 'DRY-RUN CHECK ok: no service changed (systemd-modules-load.service %s unchanged)\n' "$svc_after"
    else
        printf 'DRY-RUN CHECK FAIL: systemd-modules-load.service changed (%s -> %s)\n' "$svc_before" "$svc_after"; rc=1
    fi
    exit "$rc"
fi

# An already-loaded amdgpu cannot be safely displaced: this module's teardown
# NULL-derefs, so there is no rmmod/unbind that repairs it. Report and judge.
already="$(loaded_srcversion)"
if [ -n "$already" ]; then
    log "amdgpu is already loaded; srcversion $already (not insmod-ing)"
    if [ "$already" = "$EXPECTED_SRCVERSION" ]; then
        log "loaded module IS the patched amdgpu; nothing to do"
        exit 0
    fi
    log "loaded module is NOT the patched amdgpu (expected $EXPECTED_SRCVERSION)"
    exit 1
fi

# Step 1: dependencies by name. A failure here is logged but not fatal -- the
# insmod below will report the real problem (unknown symbol).
while read -r m; do
    [ -n "$m" ] || continue
    log "dep: $MODPROBE $m"
    "$MODPROBE" "$m" || log "WARNING: dependency '$m' did not load cleanly"
done < <(dep_names)

# Step 2: the patched amdgpu itself, by explicit path.
log "insmod $PATCHED_AMDGPU_KO ${ARGS[*]:-}"
if ! "$INSMOD" "$PATCHED_AMDGPU_KO" "${ARGS[@]+"${ARGS[@]}"}"; then
    # Step 2b: worst case equals today's behaviour -- load the stock module by
    # name, ignoring this very install directive.
    log "insmod failed; falling back to stock: $MODPROBE --ignore-install amdgpu"
    "$MODPROBE" --ignore-install amdgpu || true
fi

# Step 3: report and decide.
loaded="$(loaded_srcversion)"
log "loaded amdgpu srcversion: ${loaded:-<not loaded>}"
if [ "$loaded" = "$EXPECTED_SRCVERSION" ]; then
    log "OK: the patched amdgpu ($EXPECTED_SRCVERSION) is the one that loaded"
    exit 0
fi
log "FAIL: loaded srcversion '${loaded:-<not loaded>}' != patched $EXPECTED_SRCVERSION"
exit 1
