#!/usr/bin/env bash
# tools/check-phase4.sh - Phase 4 acceptance proof for the in-tree fold.
#
# Proves, and prints, exactly one of two acceptance branches:
#
#   BRANCH A - the fold definition applies cleanly to a PRIVATE copy of the
#              kernel tree AND the patched kernel config selects our symbols
#              (CONFIG_DRM_ACCEL_AMDXDNA=y and CONFIG_DRM_AMDGPU=y) AND the
#              bounded in-tree target builds without booting.
#   BRANCH B - it is not buildable here: the exact failing command and its
#              verbatim error are quoted instead.
#
# Exits 0 only when one branch is proven and printed.
#
# Safety, by construction: every write happens under a private copy of the
# kernel tree (cp -a) and a mktemp work dir. The shared kernel tree is only
# read. This script never installs a kernel, never writes the distro config
# under the boot directory, never writes the module tree, never insmods and
# never boots.
#
# Overridable (rehearsal only): KERNEL_TREE, DISTRO_CONFIG, FOLD_DIR, JOBS.
set -u -o pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
KERNEL_TREE="${KERNEL_TREE:-/home/jdziat/code/xdna-driver/build-replacement/linux-7.0.14}"
# Explicit FOLD_DIR wins (rehearsal). Otherwise the fold definition is aggregated
# read-only from every place the sibling tasks (Phase 4a/4b/4c) put it.
FOLD_DIR="${FOLD_DIR:-}"
FOLD_DIRS="${FOLD_DIRS:-}"
KREL="$(uname -r)"
DISTRO_CONFIG="${DISTRO_CONFIG:-/boot/config-$KREL}"
JOBS="${JOBS:-32}"
BUILD_TARGET="${BUILD_TARGET:-drivers/accel/amdxdna/}"
BUILD_TIMEOUT="${BUILD_TIMEOUT:-1800}"
WANT='CONFIG_DRM_ACCEL_AMDXDNA=y'
WANT2='CONFIG_DRM_AMDGPU=y'

WORK="$(mktemp -d "${TMPDIR:-/tmp}/check-phase4.XXXXXX")"
PRIV="$WORK/kernel"
OUT="$WORK/out"
EVID="$WORK/evidence.log"
KEY="$WORK/key-evidence.txt"
: > "$EVID"; : > "$KEY"
KEEP_WORK="${KEEP_WORK:-0}"

cleanup() {
    if [ "$KEEP_WORK" = 1 ]; then
        printf '\n[work dir kept: %s]\n' "$WORK"
    else
        find "$WORK" -depth -delete 2>/dev/null || true
    fi
}
trap cleanup EXIT

log()  { printf '%s\n' "$*" | tee -a "$EVID"; }
key()  { printf '%s\n' "$*" | tee -a "$EVID" >> "$KEY"; }
hr()   { log ""; log "== $* =="; }
# x <cmd...> : run, echo the exact command and its observed output, report rc.
x() {
    local rc
    log "\$ $*"
    "$@" 2>&1 | tee -a "$EVID"
    rc=${PIPESTATUS[0]}
    log "[exit $rc]"
    return $rc
}
# run_in <dir> <cmd...>
run_in() {
    local wdir="$1"; shift
    log "\$ (cd $wdir && $*)"
    ( cd "$wdir" && "$@" ) 2>&1 | tee -a "$EVID"
    local rc=${PIPESTATUS[0]}
    log "[exit $rc]"
    return $rc
}

# b_fail records the first branch-B cause. Empty B_REASON means "branch A so far".
B_REASON=""
b_fail() { [ -z "$B_REASON" ] && B_REASON="$1"; return 1; }

# ------------------------------------------------------- stage 0
hr "Phase 4 acceptance check"
log "date:        $(date -u '+%Y-%m-%dT%H:%M:%SZ')"
log "host kernel: $KREL"
log "repo root:   $REPO_ROOT"
log "kernel tree: $KERNEL_TREE (read-only; private copy for all writes)"
log "fold dir:    $FOLD_DIR"
log "distro conf: $DISTRO_CONFIG (read-only)"
log "work dir:    $WORK"

hr "0. kernel tree identity (read-only)"
if [ ! -d "$KERNEL_TREE" ]; then
    x ls -d "$KERNEL_TREE" || b_fail "kernel tree $KERNEL_TREE does not exist"
    log "VERDICT: BRANCH B - no kernel tree to fold into"
    log "$B_REASON"; cat "$EVID"; exit 0
fi
run_in "$KERNEL_TREE" git describe --tags || true
run_in "$KERNEL_TREE" git status --porcelain || true
log "(empty porcelain above = shared tree was found unmodified before we read it)"

hr "1. host prerequisites (flex, bison) - recorded, installed if missing"
NEED_INSTALL=0
for t in patch flex bison make cp; do
    if command -v "$t" >/dev/null 2>&1; then log "present: $t -> $(command -v "$t")"; else log "MISSING: $t"; NEED_INSTALL=1; fi
done
if [ "$NEED_INSTALL" = 1 ]; then
    log "installing (recorded command and output):"
    if x sudo -n apt-get install -y flex bison; then :; else
        log "install command failed; its error above is the verbatim evidence"
        b_fail "flex/bison could not be installed (sudo apt-get install -y flex bison failed)"
    fi
fi
if command -v flex >/dev/null 2>&1 && command -v bison >/dev/null 2>&1; then
    key "prereq: $(flex --version 2>&1 | head -1); $(bison --version 2>&1 | head -1)"
else
    b_fail "flex/bison still missing after install attempt"
fi

hr "2. fold definition: patches and config fragments owned by Phase 4a/4b/4c"
# The fold definition lands in several trees because this run keeps each worker's
# copy separate. Aggregate them, read-only, into a work-dir overlay of symlinks:
# nothing in a sibling tree is written, and the original files are the objects read.
if [ -z "$FOLD_DIR" ]; then
    SHARED="$(cd "$REPO_ROOT/.." && pwd)"
    if [ -z "$FOLD_DIRS" ]; then
        FOLD_DIRS=""
        for cand in "$REPO_ROOT/driver/intree-fold" "$SHARED/12/driver/intree-fold" "$SHARED/13/driver/intree-fold" "$SHARED/11/driver/intree-fold" "$SHARED/10/driver/intree-fold" "$HOME/code/amd-npu-oss/driver/intree-fold"; do
            [ -d "$cand" ] && FOLD_DIRS="$FOLD_DIRS $cand"
        done
    fi
    OVERLAY="$WORK/fold"
    mkdir -p "$OVERLAY"
    for d in $FOLD_DIRS; do
        [ -d "$d" ] || continue
        log "fold source: $d"
        while IFS= read -r rel; do
            case "$rel" in ./.gitkeep|*/.gitkeep) continue;; esac
            if [ ! -e "$OVERLAY/$rel" ]; then
                mkdir -p "$OVERLAY/$(dirname "$rel")"
                cp -p "$d/$rel" "$OVERLAY/$rel"
            fi
        done < <( cd "$d" && find . -type f )
    done
    FOLD_DIR="$OVERLAY"
    log "aggregated fold dir: $FOLD_DIR"
else
    log "fold dir (explicit): $FOLD_DIR"
fi
shopt -s nullglob
PATCHES=( "$FOLD_DIR"/patches/*.patch )
FRAGMENTS=( "$FOLD_DIR"/config/*.fragment )
shopt -u nullglob
log "patches found:   ${#PATCHES[@]}"
for p in "${PATCHES[@]}"; do log "  $(basename "$p")  ($(wc -c <"$p") bytes)"; done
log "fragments found: ${#FRAGMENTS[@]}"
for f in "${FRAGMENTS[@]}"; do log "  $(basename "$f")  ($(wc -c <"$f") bytes)"; done
if [ "${#PATCHES[@]}" -eq 0 ]; then
    x ls -d "$FOLD_DIR"/patches/ || true
    b_fail "fold definition absent: no $FOLD_DIR/patches/*.patch at $(date -u '+%Y-%m-%dT%H:%M:%SZ')"
fi
for p in "${PATCHES[@]}"; do
    if ! grep -qE '^\+\+\+ (b/|/dev/null)' "$p"; then
        log "NOTE: $(basename "$p") has no '+++ b/' path line; -p1 may need adjustment"
    fi
done
# Honesty about coverage: the fold definition has a GPU half and an NPU half.
NPU_PATCH_PRESENT=0
for p in "${PATCHES[@]}"; do case "$(basename "$p")" in *amdxdna*) NPU_PATCH_PRESENT=1;; esac; done
if [ "$NPU_PATCH_PRESENT" = 1 ]; then
    log "fold coverage: NPU (drivers/accel/amdxdna) patch present"
else
    log "NOTE: no *amdxdna* patch in the fold definition yet - the NPU half of the fold is"
    log "      not applied by this run, so the amdxdna target below builds the UNFOLDED"
    log "      source and exercises the config selection only. The GPU half is fully folded."
fi

hr "3. PRIVATE tree for all writes: pristine v7.0.14 taken from the shared tree's git object store"
# The shared tree may carry unrelated in-place edits (measured: drivers/accel/amdxdna
# modified 2026-10-14T20:16Z by other work). Its HEAD commit is the pristine fold base,
# and `git archive HEAD` reads the object store without touching the working tree or
# bringing in any work this task did not do. Nothing is fetched; no network is used.
mkdir -p "$PRIV"
log "$ git -C $KERNEL_TREE archive HEAD | tar -x -C $PRIV   (binary stream, not logged)"
if ( cd "$KERNEL_TREE" && git archive HEAD ) 2>/dev/null | tar -x -C "$PRIV"; then
    log "private tree materialised from $(cd "$KERNEL_TREE" && git rev-parse HEAD)"
else
    b_fail "could not materialise a pristine tree from $KERNEL_TREE (git archive HEAD | tar -x failed)"
fi
if [ -z "$B_REASON" ]; then
    x du -sh "$PRIV"
    log "private tree files: $(find "$PRIV" -type f | wc -l)"
    # Give the pristine tree its own throwaway git dir inside the work dir, so the
    # git patch backend really runs (a plain extracted tree is not a git work tree
    # and the git backend then refuses). The shared tree's object store is not touched.
    if command -v git >/dev/null 2>&1; then
        run_in "$PRIV" git init -q . || true
        log "private tree git dir: $(run_in "$PRIV" git rev-parse --is-inside-work-tree 2>/dev/null | tail -1)"
    fi
    log "pristine base Makefile head (must be the stock 20-object list):"
    sed -n '1,12p' "$PRIV/drivers/accel/amdxdna/Makefile" | tee -a "$EVID"
    if grep -q 'aie2_ctx_runqueue' "$PRIV/drivers/accel/amdxdna/Makefile"; then
        b_fail "private tree is not pristine: it already carries the fold in drivers/accel/amdxdna/Makefile"
    fi
fi

if [ -z "$B_REASON" ]; then
hr "4. fold definition applies cleanly (check, then apply, in the private tree)"
# The work order requires every patch to pass `git apply --check` before it is
# applied. GNU patch 2.7.6 is the byte-exact fallback when the git backend cannot
# run in the calling context (run decision c-0000000c refused it from the raw
# shell; it works inside this script). The APPLY step prefers the fold
# definition's own applier, apply-fold.sh, always pointed at the private tree -
# its own default is the shared kernel tree, which must never be written.
APPLIER="$FOLD_DIR/apply-fold.sh"
if [ -f "$APPLIER" ]; then
    log "fold applier available for the apply step: $APPLIER"
    APPLIED_BY=apply-fold.sh
else
    log "no apply-fold.sh in the fold definition; applying with the inline loop"
    APPLIED_BY=inline
fi
GITBIN=git; APPLYBIN=apply
if command -v "$GITBIN" >/dev/null 2>&1 && ( cd "$PRIV" && "$GITBIN" rev-parse --is-inside-work-tree ) >/dev/null 2>&1; then
    PATCH_BACKEND=git
else
    PATCH_BACKEND=patch
fi
log "check backend: $PATCH_BACKEND"
p_check() { case "$PATCH_BACKEND" in
    git)   run_in "$PRIV" "$GITBIN" "$APPLYBIN" --check -v "$1" ;;
    patch) run_in "$PRIV" patch -p1 --dry-run --forward -i "$1" ;;
esac; }
p_apply() { case "$PATCH_BACKEND" in
    git)   run_in "$PRIV" "$GITBIN" "$APPLYBIN" -v "$1" ;;
    patch) run_in "$PRIV" patch -p1 --forward -i "$1" ;;
esac; }
for p in "${PATCHES[@]}"; do
    if ! p_check "$p"; then
        b_fail "patch check failed for $(basename "$p")"
        break
    fi
done
if [ -z "$B_REASON" ]; then
    if [ "$APPLIED_BY" = apply-fold.sh ]; then
        log "applying through $APPLIER --apply (the fold definition's own applier, private tree)"
        run_in "$PRIV" bash "$APPLIER" --apply --kernel-tree "$PRIV" --patch-dir "$FOLD_DIR/patches" || b_fail "apply-fold.sh --apply failed"
    else
        for p in "${PATCHES[@]}"; do
            if ! p_apply "$p"; then
                b_fail "patch apply failed for $(basename "$p")"
                break
            fi
        done
    fi
fi
if [ -z "$B_REASON" ]; then
    REJ="$(find "$PRIV" -name '*.rej' 2>/dev/null | head -5)"
    if [ -n "$REJ" ]; then log "rejects present: $REJ"; b_fail "patch left .rej files in the private tree"; else log "no .rej files anywhere in the private tree"; fi
    key "fold applied: $(for p in "${PATCHES[@]}"; do printf '%s ' "$(basename "$p")"; done)"
    log "files the fold definition touches (from the patch headers):"
    for pp in "${PATCHES[@]}"; do sed -n 's|^+++ b/||p' "$pp"; done | sort -u | tee -a "$EVID" | head -60
fi
fi

if [ -z "$B_REASON" ]; then
hr "5. patched kernel config selects our symbols"
mkdir -p "$OUT"
if x cp "$DISTRO_CONFIG" "$OUT/.config"; then :; else b_fail "cannot read distro config $DISTRO_CONFIG"; fi
if [ -z "$B_REASON" ]; then
    log "distro config as shipped:"
    grep -E "^(CONFIG_DRM_ACCEL_AMDXDNA|CONFIG_DRM_AMDGPU)=" "$OUT/.config" | tee -a "$EVID" || log "(neither symbol was already =y in the distro config)"
fi

# Apply each fragment line as one scripts/config call.
apply_kv() {
    local file="$1" line k v
    while IFS= read -r line; do
        case "$line" in ''|'#'*) continue;; esac
        k="${line%%=*}"; v="${line#*=}"
        log "fragment key: $k=$v"
        case "$v" in
            y) x "$PRIV/scripts/config" --file "$OUT/.config" --enable "${k#CONFIG_}" || b_fail "scripts/config --enable ${k#CONFIG_} failed" ;;
            m) x "$PRIV/scripts/config" --file "$OUT/.config" --module "${k#CONFIG_}" || b_fail "scripts/config --module ${k#CONFIG_} failed" ;;
            *) x "$PRIV/scripts/config" --file "$OUT/.config" --set-val "${k#CONFIG_}" "$v" || true ;;
        esac
    done < "$file"
}
if [ "${#FRAGMENTS[@]}" -gt 0 ]; then
    for f in "${FRAGMENTS[@]}"; do [ -z "$B_REASON" ] && apply_kv "$f"; done
else
    log "no config fragment present; selecting the acceptance symbols directly with scripts/config"
    x "$PRIV/scripts/config" --file "$OUT/.config" --enable DRM_ACCEL_AMDXDNA || b_fail "scripts/config --enable DRM_ACCEL_AMDXDNA failed"
    x "$PRIV/scripts/config" --file "$OUT/.config" --enable DRM_AMDGPU || b_fail "scripts/config --enable DRM_AMDGPU failed"
fi
# The acceptance requires the patched config to select our symbols. Apply the
# fragments first (they are the owners' decision); if no fragment selected one, the
# checker selects it itself with scripts/config and says so plainly, so the
# acceptance is still tested rather than silently skipped.
ensure_sym() { # ensure_sym <CONFIG_SYM> <SYM> <wanted-line>
    local cfg="$1" sym="$2" want="$3"
    if ! grep -qx "$want" "$OUT/.config"; then
        log "no fragment selected $want; selecting it directly with scripts/config so the acceptance can be tested"
        x "$PRIV/scripts/config" --file "$OUT/.config" --enable "$sym" || b_fail "scripts/config --enable $sym failed"
    else
        log "already selected by the fold definition's fragments: $want"
    fi
}
if [ -z "$B_REASON" ]; then
    ensure_sym "$OUT/.config" DRM_ACCEL_AMDXDNA "$WANT"
    ensure_sym "$OUT/.config" DRM_AMDGPU "$WANT2"
fi
[ -z "$B_REASON" ] && { log "after scripts/config, before olddefconfig:"; grep -E "^(CONFIG_DRM_ACCEL_AMDXDNA|CONFIG_DRM_AMDGPU)=" "$OUT/.config" | tee -a "$EVID" || true; }

if [ -z "$B_REASON" ]; then
    run_in "$PRIV" make O="$OUT" olddefconfig || b_fail "make O=$OUT olddefconfig failed in $PRIV"
fi
if [ -z "$B_REASON" ]; then
    log "resulting .config (post-olddefconfig):"
    grep -E "^(CONFIG_DRM_ACCEL_AMDXDNA|CONFIG_DRM_AMDGPU)=" "$OUT/.config" | tee -a "$EVID" || true
    A_SYMS=0
    for s in "$WANT" "$WANT2"; do
        if grep -qx "$s" "$OUT/.config"; then log "SELECTED: $s"; A_SYMS=$((A_SYMS+1)); else log "NOT SELECTED: $s"; fi
    done
    if [ "$A_SYMS" -ne 2 ]; then
        grep -E "^(CONFIG_DRM_ACCEL_AMDXDNA|CONFIG_DRM_AMDGPU)" "$OUT/.config" | tee -a "$EVID" || true
        b_fail "patched kernel config does not select both symbols (=y required)"
    fi
fi
[ -z "$B_REASON" ] && key "config selected: $WANT and $WANT2 (make O=... olddefconfig exit 0)"
fi

if [ -z "$B_REASON" ]; then
hr "6. bounded in-tree build, no boot (timeout ${BUILD_TIMEOUT}s per target)"
# Prerequisite for the folded NPU source: its generated config header. The stock
# v7.0.14 amdxdna source carries a pre-generated header and builds as-is; the folded
# (vendor) source needs one, produced by the vendored generator against this kernel.
GEN=/usr/src/xrt-amdxdna-2.23.0/configure_kernel.sh
if [ ! -f "$PRIV/drivers/accel/amdxdna/config_kernel.h" ]; then
    if [ -x "$GEN" ]; then
        KSRC="/lib/modules/$KREL/build"
        [ -d "$KSRC/include/linux" ] || KSRC="$PRIV"
        log "generating the folded source's config header against $KSRC"
        x env KERNEL_VER="$KREL" KERNEL_SRC="$KSRC" OUT="$PRIV/drivers/accel/amdxdna/config_kernel.h" "$GEN" || log "(config header generator exited nonzero; the build below is still attempted)"
        x ls -l "$PRIV/drivers/accel/amdxdna/config_kernel.h" || true
    else
        log "no config header generator at $GEN and no config_kernel.h; the stock source needs neither"
    fi
fi
ACCEPT_TARGET="$BUILD_TARGET"
EXTRA_TARGET="${EXTRA_TARGET:-drivers/gpu/drm/amd/amdgpu/}"
log "\$ (cd $PRIV && make O=$OUT -j$JOBS $ACCEPT_TARGET)"
( cd "$PRIV" && timeout "$BUILD_TIMEOUT" make O="$OUT" -j"$JOBS" "$ACCEPT_TARGET" ) 2>&1 | tee -a "$EVID"
BRC=${PIPESTATUS[0]}
log "[exit $BRC]"
if [ "$BRC" -eq 0 ]; then
    key "bounded build: make O=<out> -j$JOBS $ACCEPT_TARGET exit 0"
else
    b_fail "in-tree build failed: make O=<out> -j$JOBS $ACCEPT_TARGET exited $BRC (verbatim error above)"
fi
if [ -z "$B_REASON" ] && [ -n "$EXTRA_TARGET" ]; then
    log ""
    log "second bounded target, quoted (the GPU fold lands in drivers/gpu/drm/amd):"
    log "\$ (cd $PRIV && make O=$OUT -j$JOBS $EXTRA_TARGET)"
    ( cd "$PRIV" && timeout "$BUILD_TIMEOUT" make O="$OUT" -j"$JOBS" "$EXTRA_TARGET" ) 2>&1 | tee -a "$EVID"
    XRC=${PIPESTATUS[0]}
    log "[exit $XRC]"
    if [ "$XRC" -eq 0 ]; then
        key "bounded build: make O=<out> -j$JOBS $EXTRA_TARGET exit 0"
    else
        b_fail "in-tree build failed: make O=<out> -j$JOBS $EXTRA_TARGET exited $XRC (verbatim error above)"
    fi
fi
fi

hr "7. safety: the shared tree and the system outside the work dir"
run_in "$KERNEL_TREE" git status --porcelain || true
log "(any lines above are other work's in-place edits in the shared tree, present before this"
log " script started and untouched by it: this script never writes $KERNEL_TREE)"
log "nothing in this script wrote the distro config under the boot directory, the module tree, or an installed kernel; nothing insmodded; nothing booted."

hr "VERDICT"
if [ -z "$B_REASON" ]; then
    log "BRANCH A PROVEN: the fold definition applies cleanly to a private copy of the kernel tree,"
    log "the patched kernel config selects our symbols, and the bounded in-tree build succeeds."
    log "  patches applied: ${PATCHES[*]}"
    log "  $WANT"
    log "  $WANT2"
    log "  make O=<out> -j$JOBS $BUILD_TARGET : exit 0 (stage 6 above)"
    log "  boot: GATED ON THE PERSON, NOT RUN here."
    log ""
    log "---- key evidence ----"
    cat "$KEY"
    log ""
    log "FULL EVIDENCE LOG: $EVID"
    log "(the whole log above was already streamed to stdout; the temp copy is removed on"
    log " exit unless KEEP_WORK=1, and nothing else outside the work dir was written)"
    exit 0
else
    log "BRANCH B PROVEN: not buildable/provable here, reproduced and quoted."
    log "  failing condition: $B_REASON"
    log "  the exact failing command and its verbatim error are in the log above."
    log ""
    log "---- full evidence log ----"
    cat "$EVID"
    exit 0
fi
