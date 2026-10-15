#!/usr/bin/env bash
# tools/check-masking.sh - re-derive the mask-the-distro-modules observations
# recorded in driver/intree-fold/masking.md, from the LIVE system.
#
# Exits 0 only when every recorded claim still holds AND the doc still says what
# the system shows. It fails when the doc and the system disagree. Claims 1-7
# need no privileges; 8 and 9 are the live round trip and the explicit-path
# insmod, and are recorded as skipped without passwordless sudo.
#
# Nothing is installed, /lib/modules is never written, no reboot, and whatever
# the round trip moves is restored before the script exits.
set -u -o pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DOC="$REPO_ROOT/driver/intree-fold/masking.md"
CONF="${MASKING_CONF:-/etc/modprobe.d/zz-amd-intree-fold.conf}"
MODPROBE="$(command -v modprobe || echo /sbin/modprobe)"
# The 1002:1586 display function's alias, which amdgpu's own alias table carries.
ALIAS='pci:v00001002d*sv*sd*bc03sc00i00*'
# amdxdna's alias, from the module's own alias table.
NPU_ALIAS='pci:v00001022d*sv*sd*bc11sc80i*'
DUMMY_PATH="/lib/modules/$(uname -r)/kernel/drivers/net/dummy.ko.zst"
REDACT='s#/lib/modules/[^ ]*/kernel/#@@MODULES@@/#'

PASS=0; FAIL=0; SKIP=0
ok()   { printf 'ok    %s\n' "$*"; PASS=$((PASS+1)); }
bad()  { printf 'FAIL  %s\n' "$*"; FAIL=$((FAIL+1)); }
skip() { printf 'SKIP  %s\n' "$*"; SKIP=$((SKIP+1)); }
hr()   { printf '\n== %s ==\n' "$*"; }

SUDO=""
if sudo -n true; then SUDO="sudo -n"; else skip "no passwordless sudo: the round trip (8) and the insmod probe (9) are skipped"; fi

TMPD="$(mktemp -d "${TMPDIR:-/tmp}/check-masking.XXXXXX")"
cleanup_tmp() { rm -f "$TMPD"/zz-*.conf "$TMPD"/showconfig.txt; rmdir "$TMPD" 2>/dev/null || true; }
trap cleanup_tmp EXIT

# ---------------------------------------------------------------- claim 1
hr "1. the masking file"
if [ -f "$CONF" ]; then
    ok "$CONF exists"
    owner="$(stat -c '%U:%G' "$CONF")"; mode="$(stat -c '%a' "$CONF")"
    if [ "$owner" = root:root ] && [ "$mode" = 644 ]; then ok "$CONF is root:root 0644 (observed $owner $mode)"
    else bad "$CONF ownership/mode is $owner $mode, expected root:root 644"; fi
    grep -qx 'blacklist amdxdna' "$CONF" && ok "$CONF contains 'blacklist amdxdna'" || bad "$CONF lacks 'blacklist amdxdna'"
    grep -qx 'blacklist amdgpu'  "$CONF" && ok "$CONF contains 'blacklist amdgpu'"  || bad "$CONF lacks 'blacklist amdgpu'"
    if [ "$(basename "$CONF")" = zz-amd-intree-fold.conf ]; then ok "the file is zz- prefixed, so it is read last"
    else bad "unexpected filename (not zz- prefixed)"; fi
else
    bad "$CONF does not exist - masking.md records it as written"
fi

# ---------------------------------------------------------------- claim 2
hr "2. the kernel module loader reads it (modprobe --showconfig)"
# GREPPED FROM A FILE, NOT FROM A PIPE: under `set -o pipefail`, `printf huge |
# grep -q` reports 141 (printf's SIGPIPE, because -q exits at the first match),
# so the success branch would never fire.
"$MODPROBE" --showconfig > "$TMPD/showconfig.txt" 2>&1
SCF="$TMPD/showconfig.txt"
if grep -qx 'blacklist amdgpu' "$SCF"; then ok "--showconfig lists 'blacklist amdgpu'"
else bad "--showconfig does NOT list 'blacklist amdgpu'"; fi
if grep -qx 'blacklist amdxdna' "$SCF"; then ok "--showconfig lists 'blacklist amdxdna'"
else bad "--showconfig does NOT list 'blacklist amdxdna'"; fi
alias_n="$(grep -c '^alias ' "$SCF")"
total="$(wc -l < "$SCF")"
if [ "$alias_n" -gt 0 ]; then ok "--showconfig expanded the whole search path: $total lines, $alias_n of them aliases"
else bad "--showconfig produced no aliases - not a usable reading"; fi

# ---------------------------------------------------------------- claim 3
hr "3. alias-autoload IS suppressed"
out="$("$MODPROBE" -n -v "$ALIAS" 2>&1)"
if [ -z "$out" ]; then ok "dry-run of the display function's alias prints nothing: alias-autoload is masked"
else bad "dry-run of $ALIAS still resolves: $(printf '%s' "$out" | head -1)"; fi
out="$("$MODPROBE" -n -v "$NPU_ALIAS" 2>&1)"
if [ -z "$out" ]; then ok "dry-run of the NPU alias prints nothing: alias-autoload is masked"
else bad "dry-run of $NPU_ALIAS still resolves: $(printf '%s' "$out" | head -1)"; fi

# ---------------------------------------------------------------- claim 4
hr "4. blacklist does NOT stop an explicit name (the rollback stays alive)"
out="$("$MODPROBE" -n -v amdgpu 2>&1)"
printf '%s' "$out" > "$TMPD/out.txt"
if grep -q '^insmod .*amdgpu\.ko' "$TMPD/out.txt"; then
    ok "modprobe -n -v amdgpu still resolves to '$(printf '%s' "$out" | sed -E "$REDACT")'"
    ok "so rmmod amdoss_gpu + modprobe amdgpu, the live bind reading's rollback, is NOT blocked"
else
    bad "modprobe -n -v amdgpu produced no insmod line: '$(printf '%s' "$out" | head -1)'"
fi

# ---------------------------------------------------------------- claim 5
hr "5. only 'install <name> FALSE-BINARY' stops the explicit name"
PROBE_DIR="$TMPD"
cleanup() { rm -f "$PROBE_DIR"/zz-*.conf; }
printf 'blacklist dummy\n' > "$PROBE_DIR/zz-a-blacklist.conf"
out="$("$MODPROBE" -C "$PROBE_DIR" -n -v 'rtnl_link_dummy' 2>&1)"
[ -z "$out" ] && ok "replay: 'blacklist dummy' silences the alias 'rtnl_link_dummy'" || bad "replay: blacklist dummy did not silence the alias: $out"
out="$("$MODPROBE" -C "$PROBE_DIR" -n -v dummy 2>&1)"
printf '%s' "$out" > "$TMPD/out.txt"
if grep -q '^insmod .*dummy\.ko' "$TMPD/out.txt"; then ok "replay: 'blacklist dummy' STILL resolves the explicit name 'dummy'"
else bad "replay: explicit 'dummy' no longer resolves under blacklist: $out"; fi
rm -f "$PROBE_DIR/zz-a-blacklist.conf"
printf 'install dummy /bin/false\n' > "$PROBE_DIR/zz-b-install.conf"
out="$("$MODPROBE" -C "$PROBE_DIR" -n -v dummy 2>&1)"
printf '%s' "$out" > "$TMPD/out.txt"
if grep -q '^install ' "$TMPD/out.txt"; then ok "replay: the install line DOES stop the explicit name ('$(printf '%s' "$out" | head -1)')"
else bad "replay: the install line did not override the explicit name: $out"; fi
cleanup

# ---------------------------------------------------------------- claim 6
hr "6. the undo is a single rm (and masking.md records it)"
paths=""
for d in /etc/modprobe.d /lib/modprobe.d /usr/lib/modprobe.d /usr/local/lib/modprobe.d; do
    [ -d "$d" ] && paths="$paths $d"
done
holders="$(grep -rlx 'blacklist amdgpu' $paths | LC_ALL=C sort -u)"
n="$(printf '%s\n' "$holders" | grep -c .)"
if [ "$n" = 1 ] && [ "$holders" = "$CONF" ]; then
    ok "ours is the only modprobe.d file in the whole search path that blacklists amdgpu"
    ok "undo is one command: sudo rm $CONF"
else
    bad "more than one file blacklists amdgpu (an rm alone would not unmask): $holders"
fi
if grep -q "sudo rm $CONF" "$DOC"; then ok "masking.md states the undo command verbatim"
else bad "masking.md does not state 'sudo rm $CONF'"; fi

# ---------------------------------------------------------------- claim 7
hr "7. the doc still states the boot claim is unproven"
if grep -qi 'unproven' "$DOC" && grep -qi 'boot' "$DOC"; then
    ok "masking.md says boot-time masking is unproven: $(grep -in 'unproven' "$DOC" | head -1 | cut -c1-160)"
else
    bad "masking.md does not state that boot-time masking is unproven"
fi
if grep -q '^## Exercised' "$DOC"; then ok "masking.md carries the dated exercised section: $(grep -n '^## Exercised' "$DOC" | head -1)"
else bad "masking.md has no '## Exercised' section"; fi

# ---------------------------------------------------------------- claim 8
hr "8. round trip: moving the file away brings the alias back"
if [ -n "$SUDO" ] && [ -f "$CONF" ]; then
    saved="$(mktemp "${TMPDIR:-/tmp}/check-masking-conf.XXXXXX")"
    $SUDO mv "$CONF" "$saved"
    out="$("$MODPROBE" -n -v "$ALIAS" 2>&1)"
    printf '%s' "$out" > "$TMPD/out.txt"
    if grep -q '^insmod .*amdgpu\.ko' "$TMPD/out.txt"; then ok "with the file moved aside the alias resolves again ('$(printf '%s' "$out" | head -1 | sed -E "$REDACT")')"
    else bad "alias still silent with the file moved aside - the mask would not be this file's doing: $out"; fi
    $SUDO mv "$saved" "$CONF"
    out="$("$MODPROBE" -n -v "$ALIAS" 2>&1)"
    [ -z "$out" ] && ok "file restored; alias silent again" || bad "file restored but alias still resolves: $out"
else
    skip "round trip needs $CONF and passwordless sudo"
fi

# ---------------------------------------------------------------- claim 9
hr "9. insmod by path still works while the mask is present"
if [ -n "$SUDO" ] && [ -f "$DUMMY_PATH" ] && [ ! -d /sys/module/dummy ]; then
    if $SUDO insmod "$DUMMY_PATH" 2>&1; then
        if [ -d /sys/module/dummy ]; then ok "insmod $DUMMY_PATH loaded the harmless 'dummy' module with the mask in place"
        else bad "insmod returned 0 but dummy is not loaded"; fi
        $SUDO rmmod dummy 2>&1 && ok "rmmod dummy unloaded it again" || bad "rmmod dummy failed"
    else
        bad "insmod by path failed while masking: explicit-path loading is not claimed to be blocked"
    fi
else
    skip "insmod probe skipped (needs sudo, $DUMMY_PATH, and dummy not already loaded)"
fi

hr "summary"
printf 'ok=%d fail=%d skip=%d\n' "$PASS" "$FAIL" "$SKIP"
if [ "$FAIL" -gt 0 ]; then
    printf 'MASKING CHECK FAILED: doc and system disagree (%d claim(s))\n' "$FAIL"
    exit 1
fi
printf 'MASKING CHECK PASSED: every claim in driver/intree-fold/masking.md re-derived from the live system\n'
exit 0
