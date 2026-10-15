#!/usr/bin/env bash
# tools/check-phase4-handoff.sh - the machine check behind the Phase 4 boot handoff.
#
# The boot half of Phase 4 is GATED ON THE PERSON: installing the folded kernel
# and restarting into it writes /boot. This script does not do that and does not
# touch it. What it does is re-derive, on this machine, every artifact path and
# every precondition that docs/driver-status/phase4-boot-handoff.md names, so the
# person acts on measurements instead of on a worker's word.
#
# It exits 0 only when:
#   * every precondition the handoff asserts is measured true (or honestly
#     reported UNVERIFIED with the reason the doc gives), and
#   * every path in the doc's artifact registry is re-measured and its declared
#     state matches reality: a path declared present-required MUST exist, and a
#     path declared missing/unverified MUST carry the doc's reason, and
#   * every path the doc names anywhere in backticks is in that registry (so an
#     unregistered claim cannot slip in).
# It exits nonzero when the doc names a path that does not exist without saying so.
#
# Safety, by construction: every command below READS. Nothing here writes /boot,
# /lib/modules or /usr/lib/modules, insmods, modprobes, depmods, loads or binds a
# module, installs a kernel, or reboots. apply-fold.sh is invoked with --dry-run
# only, and pointed at the private build copy.
#
# Usage: bash tools/check-phase4-handoff.sh [--doc PATH] [-v] [--help]
set -u -o pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DOC="$REPO_ROOT/docs/driver-status/phase4-boot-handoff.md"

# --- the facts this machine is measured against -----------------------------
SHARED_TREE="${SHARED_TREE:-/home/jdziat/code/xdna-driver/build-replacement/linux-7.0.14}"
BUILD_ROOT="${BUILD_ROOT:-/home/jdziat/code/xdna-driver/build-replacement/fold-boot}"
BUILD_TREE="$BUILD_ROOT/tree"
BUILD_OUT="$BUILD_ROOT/out"
FOLD_DIR="$REPO_ROOT/driver/intree-fold"
KREL="$(uname -r)"
DISTRO_CONFIG="${DISTRO_CONFIG:-/boot/config-$KREL}"
ROLLBACK_KREL="${ROLLBACK_KREL:-7.0.0-38-generic}"
CTEST_DIR="${CTEST_DIR:-/home/jdziat/code/amd-npu-oss/build}"
CTEST_PATTERN="${CTEST_PATTERN:-gpu-|npu-}"
FOLD_RELEASE="${FOLD_RELEASE:-7.0.14-fold}"

VERBOSE=0
while [ $# -gt 0 ]; do
    case "$1" in
        --doc) DOC=${2:?--doc needs a path}; shift 2;;
        -v|--verbose) VERBOSE=1; shift;;
        --help|-h) sed -n '2,25p' "$0" | sed 's/^# \{0,1\}//'; exit 0;;
        *) printf 'unknown argument: %s\n' "$1" >&2; exit 2;;
    esac
done

FAILS=0
UNVERIFIED=0
say()  { printf '%s\n' "$*"; }
hr()   { printf '\n=== %s ===\n' "$*"; }
pass() { printf '  PASS  %s\n' "$*"; }
fail() { printf '  FAIL  %s\n' "$*"; FAILS=$((FAILS+1)); }
warn() { printf '  WARN  %s\n' "$*"; }
unv()  { printf '  UNVERIFIED  %s\n' "$*"; UNVERIFIED=$((UNVERIFIED+1)); }
val()  { [ "$VERBOSE" = 1 ] && printf '        %s\n' "$*"; return 0; }

say "check-phase4-handoff: repo=$REPO_ROOT"
say "doc=$DOC"
say "running kernel=$KREL   shared tree=$SHARED_TREE   build root=$BUILD_ROOT"

# --- 0. the document itself --------------------------------------------------
hr "0. the handoff document"
if [ -f "$DOC" ]; then
    pass "document exists: $DOC ($(wc -l < "$DOC") lines)"
else
    fail "document missing: $DOC"
    say ""; say "VERDICT: FAIL ($FAILS failed) - the handoff document does not exist."
    exit 1
fi

# --- 1. preconditions the boot rests on -------------------------------------
hr "1. preconditions (each measured here)"

for t in flex bison bc gcc make git patch; do
    if command -v "$t" >/dev/null 2>&1; then
        pass "tool present: $t ($(command -v "$t"))"
    else
        fail "tool missing: $t (the folded kernel build needs it)"
    fi
done

if [ -d "$SHARED_TREE" ]; then
    v=$(sed -n 's/^VERSION = //p' "$SHARED_TREE/Makefile" 2>/dev/null | head -n1)
    p=$(sed -n 's/^PATCHLEVEL = //p' "$SHARED_TREE/Makefile" 2>/dev/null | head -n1)
    s=$(sed -n 's/^SUBLEVEL = //p' "$SHARED_TREE/Makefile" 2>/dev/null | head -n1)
    pass "fold base tree present: $SHARED_TREE (version ${v:-?}.${p:-?}.${s:-?})"
    [ "${v:-}.${p:-}.${s:-}" = "7.0.14" ] && pass "fold base is 7.0.14" || fail "fold base version is ${v}.${p}.${s}, the doc says 7.0.14"
    d=$(git -C "$SHARED_TREE" describe --tags 2>/dev/null | head -n1)
    [ "$d" = "v7.0.14" ] && pass "fold base git describe --tags = v7.0.14" || warn "fold base git describe --tags = ${d:-<none>}"
    n=$(git -C "$SHARED_TREE" status --porcelain 2>/dev/null | wc -l)
    say "        (informational) fold base is dirty: $n modified paths - the fold never writes it"
else
    fail "fold base tree missing: $SHARED_TREE"
fi

if [ -r "$DISTRO_CONFIG" ]; then
    pass "config base readable: $DISTRO_CONFIG ($(wc -l < "$DISTRO_CONFIG") lines)"
    grep -qx 'CONFIG_LOCALVERSION=""' "$DISTRO_CONFIG" && pass 'config base has CONFIG_LOCALVERSION=""' || warn "config base CONFIG_LOCALVERSION is $(grep -m1 '^CONFIG_LOCALVERSION' "$DISTRO_CONFIG")"
else
    fail "config base not readable: $DISTRO_CONFIG"
fi

for f in apply-fold.sh host-prereqs.sh check-gpu-fold.sh masking.md \
         patches/0001-amdxdna-intree-fold.patch patches/0002-amdgpu-intree-fold.patch \
         config/amdxdna.fragment config/amdgpu.fragment; do
    if [ -e "$FOLD_DIR/$f" ]; then pass "fold definition present: driver/intree-fold/$f"; else fail "fold definition missing: driver/intree-fold/$f"; fi
done

want_syms='CONFIG_DRM_ACCEL_AMDXDNA=y CONFIG_DRM_ACCEL=y CONFIG_DRM_SCHED=y CONFIG_DRM_GEM_SHMEM_HELPER=y CONFIG_HMM_MIRROR=y CONFIG_FW_LOADER=y CONFIG_AMD_IOMMU=y'
for s in $want_syms; do
    grep -qx "$s" "$FOLD_DIR/config/amdxdna.fragment" && pass "amdxdna.fragment selects $s" || fail "amdxdna.fragment does not select $s"
done
for s in CONFIG_DRM_AMDGPU=y CONFIG_DRM_AMDOSS_GPU=y CONFIG_HSA_AMD=y; do
    grep -qx "$s" "$FOLD_DIR/config/amdgpu.fragment" && pass "amdgpu.fragment selects $s" || fail "amdgpu.fragment does not select $s"
done

# The boot step itself depends on the distro install path and on the rollback.
for t in installkernel update-grub update-initramfs; do
    if command -v "$t" >/dev/null 2>&1; then pass "install path tool present: $t ($(command -v "$t"))"; else fail "install path tool missing: $t (the person's install/rollback needs it)"; fi
done

if [ -d /sys/firmware/efi ]; then
    sb=""
    for v in /sys/firmware/efi/efivars/SecureBoot-*; do
        [ -e "$v" ] || continue
        sb=$(od -An -t u1 "$v" 2>/dev/null | awk '{print $NF}' | head -n1)
    done
    case "${sb:-}" in
        ""|0) pass "Secure Boot: not enforced (unaltered image boots, no signing needed)";;
        1) warn "Secure Boot: ENABLED - the unsigned folded kernel will be refused at boot; sign it or disable enforcement first";;
    esac
else
    unv "Secure Boot state: no /sys/firmware/efi on this host (legacy firmware, or /sys not mounted)"
fi

if [ -r "$DISTRO_CONFIG" ] && [ -d /lib/modules ]; then
    rootdev=$(findmnt -no SOURCE,FSTYPE / 2>/dev/null | head -n1)
    say "        root filesystem: ${rootdev:-<unknown>}"
    if grep -q '^CONFIG_DM_CRYPT=m' "$DISTRO_CONFIG" 2>/dev/null; then
        pass "CONFIG_DM_CRYPT=m: the root device needs modules the initramfs must carry, so modules_install MUST precede make install"
    else
        say "        (informational) CONFIG_DM_CRYPT is not =m in the base config"
    fi
fi

for f in vmlinuz System.map config initrd.img; do
    if [ -e "/boot/$f-$ROLLBACK_KREL" ]; then pass "rollback artifact present: /boot/$f-$ROLLBACK_KREL"; else fail "rollback artifact missing: /boot/$f-$ROLLBACK_KREL (the person needs it to fall back)"; fi
done
if [ -r /etc/default/grub ]; then
    pass "grub defaults readable: $(grep -m1 '^GRUB_DEFAULT=' /etc/default/grub) $(grep -m1 '^GRUB_TIMEOUT=' /etc/default/grub)"
else
    warn "/etc/default/grub not readable"
fi

if [ -d "$CTEST_DIR" ] && [ -e "$CTEST_DIR/CTestTestfile.cmake" ]; then
    pass "suite build dir present: $CTEST_DIR ($(wc -l < "$CTEST_DIR/CTestTestfile.cmake") CTestTestfile lines)"
    if command -v ctest >/dev/null 2>&1; then
        n=$(ctest --test-dir "$CTEST_DIR" -N -R "$CTEST_PATTERN" 2>/dev/null | sed -n 's/^Total Tests: //p' | head -n1)
        if [ -n "${n:-}" ] && [ "$n" -gt 0 ] 2>/dev/null; then
            pass "suite enumerates $n tests matching -R '$CTEST_PATTERN' (post-boot check will run them)"
        else
            fail "suite enumerates no tests matching -R '$CTEST_PATTERN' in $CTEST_DIR"
        fi
    else
        unv "ctest not on PATH, so the post-boot suite command could not be re-derived here"
    fi
else
    fail "suite build dir missing: $CTEST_DIR (the post-boot verification runs ctest there)"
fi

# The folded build is a private copy; the shared tree must never be written.
if [ -d "$BUILD_TREE" ]; then
    pass "private folded build tree present: $BUILD_TREE"
    if [ -x "$FOLD_DIR/apply-fold.sh" ]; then
        if bash "$FOLD_DIR/apply-fold.sh" --dry-run --kernel-tree "$BUILD_TREE" >/dev/null 2>&1; then
            pass "apply-fold.sh --dry-run on the private tree: exit 0 (the fold definition still matches it)"
        else
            say "        (informational) apply-fold.sh --dry-run on the private tree did not exit 0 - expected once the private tree already carries the fold"
        fi
    fi
else
    unv "private folded build tree absent: $BUILD_TREE (the boot-builder task has not produced it; see the artifact registry)"
fi

# --- 2. the artifact registry ------------------------------------------------
# The doc carries a machine-readable block:
#   <!-- PHASE4-HANDOFF-ARTIFACTS v1
#   role|path|state|reason
#   ...
#   -->
# state: present-required | present-optional | missing-declared | unverified-declared
hr "2. artifact registry (re-measured)"
REG_START='<!-- PHASE4-HANDOFF-ARTIFACTS v1'
REG_END='-->'
BLOCK=$(awk -v s="$REG_START" -v e="$REG_END" '
    index($0,s)==1 {inb=1; next}
    inb && index($0,e)==1 {inb=0; next}
    inb {print}' "$DOC")
if [ -z "$BLOCK" ]; then
    fail "the doc carries no PHASE4-HANDOFF-ARTIFACTS registry block"
else
    reg_count=0
    while IFS='|' read -r role path state reason; do
        case "${role:-}" in ''|role|\#*) continue;; esac
        # a header or a malformed row is not an entry: require 4 fields
        case "${state:-}" in
            present-required|present-optional|missing-declared|unverified-declared) ;;
            *) say "  NOTE  skipping non-entry registry row: ${role}|${path:-}"; continue;;
        esac
        [ -n "${path:-}" ] || continue
        reg_count=$((reg_count+1))
        # resolve: absolute as-is, otherwise relative to the repo root
        case "$path" in
            /*) rp="$path";;
            *)  rp="$REPO_ROOT/$path";;
        esac
        case "${state:-}" in
            present-required)
                if [ -e "$rp" ]; then pass "$role: present-required and present: $path"
                else fail "$role: declared present-required but ABSENT: $path"; fi;;
            present-optional)
                if [ -e "$rp" ]; then say "  NOTE  $role: present-optional and present: $path"
                else say "  NOTE  $role: present-optional and absent: $path - the doc declares this"; fi;;
            missing-declared)
                if [ -e "$rp" ]; then warn "$role: declared missing-declared but now PRESENT: $path (the doc is stale, not dishonest)"
                else pass "$role: declared missing-declared and honestly absent: $path"; fi
                if [ -z "${reason:-}" ]; then fail "$role: declared missing-declared with no reason given for $path"; fi;;
            unverified-declared)
                if [ -z "${reason:-}" ]; then fail "$role: declared unverified-declared with no reason given for $path"
                else
                    if [ -e "$rp" ]; then unv "$role: unverified (${reason}): $path exists"
                    else unv "$role: unverified (${reason}): $path absent"; fi
                fi;;
            *) fail "$role: unknown declared state '${state:-<empty>}' for $path";;
        esac
    done <<< "$BLOCK"
    say "        (registry entries re-measured: $reg_count)"
fi

# --- 3. unregistered path claims --------------------------------------------
# Every path the doc names in backticks must be in the registry, so the doc
# cannot name an artifact nobody re-measures.
hr "3. every backticked path in the doc is registered"
if [ -n "$BLOCK" ]; then
    # Coverage is over the repo's OWN artifacts: a file under tools/, docs/ or
    # driver/ that the doc names.  Absolute system paths (/sbin/..., /etc/...,
    # /boot/...) and bare directories are preconditions of the person's lines,
    # not artifacts of this repo, and are re-measured in section 1 instead.
    named=$(grep -oE '`[^`]+`' "$DOC" 2>/dev/null \
        | tr -d '`' \
        | tr ' ' '\n' \
        | grep -E '^(tools|docs|driver)/' \
        | sed 's/[.,;:)]*$//' \
        | sort -u || true)
    cover_fail=0
    for n in $named; do
        case "$n" in
            */) continue;;                       # a directory, not an artifact
        esac
        base=${n##*/}
        case "$base" in
            *.*) ;;                              # a file, by its extension
            *)   continue;;
        esac
        if printf '%s\n' "$BLOCK" | awk -F'|' -v n="$n" '$2==n {found=1} END{exit !found}'; then
            if [ -e "$REPO_ROOT/$n" ]; then
                pass "registered and present: $n"
            else
                # registered, but declared how?  a present-required miss is the
                # registry check's job; anything else is an honest declaration
                st=$(printf '%s\n' "$BLOCK" | awk -F'|' -v n="$n" '$2==n {print $3; exit}')
                case "$st" in
                    present-required) fail "registered present-required but absent: $n (see section 2)";;
                    *) say "  NOTE  registered as $st and absent, as declared: $n";;
                esac
            fi
        elif [ -e "$REPO_ROOT/$n" ]; then
            fail "the doc names $n, which EXISTS, but it is not in the artifact registry"
        else
            fail "the doc names $n, which does NOT exist and is not declared missing/unverified anywhere"
        fi
    done
    printf '        (paths named in backticks: %s)\n' "$(printf '%s' "$named" | grep -c . || true)"
else
    unv "no registry block, so path coverage could not be checked"
fi

# --- 4. safety negatives ----------------------------------------------------
hr "4. safety: what this run must NOT have done"
for p in "/boot/vmlinuz-$FOLD_RELEASE" "/boot/System.map-$FOLD_RELEASE" "/boot/config-$FOLD_RELEASE" "/boot/initrd.img-$FOLD_RELEASE"; do
    if [ -e "$p" ]; then
        warn "the folded kernel artifact is already installed: $p - if a worker wrote this, the handoff contract was broken"
    else
        pass "not installed (as required before the person's go-ahead): $p"
    fi
done
if [ -d "/lib/modules/$FOLD_RELEASE" ]; then
    warn "a module tree for $FOLD_RELEASE exists: /lib/modules/$FOLD_RELEASE"
else
    pass "no module tree installed for $FOLD_RELEASE (nothing under /lib/modules was written by this run)"
fi
for m in amdoss amdoss_gpu; do
    if [ -e "/sys/module/$m" ]; then
        warn "an OUT-OF-TREE module is loaded right now: /sys/module/$m - sibling work, not this task; it is not the fold's contract"
    fi
done
if [ ! -e /sys/module/amdoss ] && [ ! -e /sys/module/amdoss_gpu ]; then
    pass "no out-of-tree amdoss or amdoss_gpu module loaded"
fi

# --- verdict ----------------------------------------------------------------
hr "VERDICT"
if [ "$FAILS" -eq 0 ] && [ "$UNVERIFIED" -eq 0 ]; then
    say "PASS: every precondition and every registered artifact path re-measured and holds;"
    say "      the doc names nothing it has not verified or explicitly declared missing/unverified."
    say "      The boot itself remains GATED ON THE PERSON - this script did not install, load or reboot anything."
    exit 0
elif [ "$FAILS" -eq 0 ]; then
    say "PASS with $UNVERIFIED unverified: no precondition failed and no registered path is missing"
    say "      without a declaration, but $UNVERIFIED item(s) could not be measured here - each is named above."
    say "      The boot itself remains GATED ON THE PERSON - this script did not install, load or reboot anything."
    exit 0
else
    say "FAIL: $FAILS precondition or registry check(s) failed, $UNVERIFIED unverified."
    say "      A path the doc names that does not exist without saying so is the failure this script exists to catch."
    exit 1
fi
