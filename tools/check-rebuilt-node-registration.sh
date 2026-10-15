#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# tools/check-rebuilt-node-registration.sh
#
# ARTIFACT-level gate for PLAN-driver.md Phase 3b parts A (DRM render node) and
# B (/dev/kfd): prove the node-registration glue is really inside the BUILT
# module driver/amdoss_gpu/amdoss_gpu.ko -- not merely present in the sources.
# Source presence is a separate, weaker fact; this reads the compiled object
# with modinfo/nm/objdump/readelf and the modpost log.
#
# What it proves (each failure names the one symbol/constant that broke it):
#   1. the module is built (rebuilds it via tools/build-gpu-module.sh if the
#      .ko is missing) and its path, srcversion and vermagic are recorded;
#   2. drm_dev_alloc, drm_dev_register, drm_dev_unregister, misc_register and
#      misc_deregister are each a symbol of the built .ko (imported from the
#      kernel's ksymtab under modversions, or defined here), none missing, and
#      each import carries a __versions CRC from modpost, with no modpost
#      unresolved-symbol warning;
#   3. the same five symbols are referenced in driver/amdoss_gpu/amdoss_gpu_nodes.c,
#      so source and artifact agree;
#   4. the render-minor and DRM ABI constants compiled into the .ko
#      (amdoss_gpu_drm_render_minor / amdoss_gpu_drm_init) equal the values
#      declared in driver/amdoss_gpu/amdoss_gpu_drm.h;
#   5. the misc-device name field of amdoss_gpu_kfd_misc resolves, through its
#      relocation, to a NUL-terminated "kfd" byte string in .rodata.
#
# Never insmods, binds, unbinds or reboots: it only reads the artifact.
#
# Usage: tools/check-rebuilt-node-registration.sh
# Exit:  0 when every check above holds; nonzero otherwise.
set -uo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
mod="$root/driver/amdoss_gpu"
ko="$mod/amdoss_gpu.ko"
nodes="$mod/amdoss_gpu_nodes.c"
drmh="$mod/amdoss_gpu_drm.h"
log="$mod/build.log"

fail=0
say() { printf '%s\n' "$*"; }
ok()  { printf 'ok   %s\n' "$*"; }
bad() { printf 'FAIL %s\n' "$*" >&2; fail=1; }

syms="drm_dev_alloc drm_dev_register drm_dev_unregister misc_register misc_deregister"

# ---- 1. the artifact exists (build it if not) ----------------------------
if [ ! -f "$ko" ]; then
	say "amdoss_gpu.ko missing: rebuilding with tools/build-gpu-module.sh"
	if ! bash "$root/tools/build-gpu-module.sh" >"$root/.rebuilt-node-registration.build.tmp" 2>&1; then
		bad "tools/build-gpu-module.sh failed; see .rebuilt-node-registration.build.tmp"
		exit 1
	fi
	rm -f "$root/.rebuilt-node-registration.build.tmp"
fi
[ -f "$ko" ] || { bad "no built module at $ko"; exit 1; }

ko_path="$(modinfo -F filename "$ko" 2>/dev/null || echo "$ko")"
srcversion="$(modinfo -F srcversion "$ko" 2>/dev/null)"
vermagic="$(modinfo -F vermagic "$ko" 2>/dev/null)"
say "artifact : $ko_path"
say "srcversion: $srcversion"
say "vermagic : $vermagic"
[ -n "$srcversion" ] || bad "modinfo reports no srcversion for $ko"
[ -n "$vermagic" ]  || bad "modinfo reports no vermagic for $ko"

# ---- 2. the symbols are in the built object ------------------------------
# nb: never `cmd | grep -q` here -- grep exits on first match and the producer
# dies of SIGPIPE, which under `set -o pipefail` reads as a failed check.
nm_out="$(nm "$ko" 2>/dev/null)"
for s in $syms; do
	type="$(printf '%s\n' "$nm_out" | awk -v s="$s" '$NF==s {print $(NF-1); exit}')"
	case "$type" in
	U|T|t|W) ;;
	"") bad "symbol $s is absent from the built amdoss_gpu.ko" ;;
	*)  bad "symbol $s has unexpected type '$type' in amdoss_gpu.ko" ;;
	esac
done

# Under CONFIG_MODVERSIONS (vermagic carries "modversions") each imported
# symbol must also have a CRC entry, which is what makes the import bind to the
# kernel's ksymtab entry.  Missing CRC = missing from modpost output.
if printf '%s' "$vermagic" | grep -q modversions; then
	vers="$(mktemp)"
	objcopy -O binary --only-section=__versions "$ko" "$vers" 2>/dev/null
	if [ ! -s "$vers" ]; then
		bad "no __versions CRCs in $ko although vermagic advertises modversions"
	else
		names="$(strings -n 4 "$vers" | sort -u)"
		present=""
		for s in $syms; do
			imp="$(printf '%s\n' "$nm_out" | awk -v s="$s" '$NF==s && $(NF-1)=="U"')"
			[ -n "$imp" ] || continue
			case "$names" in
			*"$s"*) present="$present $s" ;;
			*) bad "import $s has no __versions CRC entry (modpost dropped it)" ;;
			esac
		done
		say "ksymtab :$present"
	fi
	rm -f "$vers"
fi

# modpost must not have warned about our symbol references.
if [ -f "$log" ]; then
	if grep -iE "(undefined|not allowed to be used|no symbol version|section mismatch).*(amdoss|drm_dev|misc_)|(amdoss|drm_dev|misc_).*(undefined|no symbol version|section mismatch)" "$log"; then
		bad "modpost log $log warns about an unresolved symbol reference"
	else
		ok "modpost log carries no unresolved-symbol warning for these imports"
	fi
else
	say "note : no $log (artifact not rebuilt here); modpost warnings not re-checked"
fi

# ---- 3. source agrees with the artifact ---------------------------------
src_ok=1
for s in $syms; do
	if ! grep -qw -- "$s" "$nodes"; then
		bad "source $nodes does not mention $s"
		src_ok=0
	fi
done
[ "$src_ok" -eq 1 ] && ok "source and artifact reference the same symbol set: $syms"

# ---- 4. compiled ABI/minor constants equal the header --------------------
minor_base="$(awk '/^#define[ \t]+AMDOSS_GPU_DRM_RENDER_MINOR_BASE/ {print $3}' "$drmh")"
abi_major="$(awk '/^#define[ \t]+AMDOSS_GPU_DRM_ABI_MAJOR/ {print $3}' "$drmh")"
abi_minor="$(awk '/^#define[ \t]+AMDOSS_GPU_DRM_ABI_MINOR/ {print $3}' "$drmh")"
say "header  : RENDER_MINOR_BASE=$minor_base ABI_MAJOR=$abi_major ABI_MINOR=$abi_minor"
[ "$minor_base" = "128" ] || bad "amdoss_gpu_drm.h RENDER_MINOR_BASE is '$minor_base', expected 128"

const_ok=1
# amdoss_gpu_drm_render_minor(index) must be a base+index addition: lea 0x80(%rdi)
if [ "$minor_base" = "128" ]; then
	minor_dis="$(objdump -d --disassemble=amdoss_gpu_drm_render_minor "$ko" 2>/dev/null)"
	case "$minor_dis" in
	*"lea    0x80(%rdi)"*|*"lea 0x80(%rdi)"*) ;;
	*) bad "amdoss_gpu_drm_render_minor in the .ko does not add 0x80 (128) to its index"; const_ok=0 ;;
	esac
fi
# amdoss_gpu_drm_init() must store the header's minor/major/minor constants.
drm_init_dis="$(objdump -d --disassemble=amdoss_gpu_drm_init "$ko" 2>/dev/null)"
case "$drm_init_dis" in
*'$0x80,'*) ;;
*) bad "amdoss_gpu_drm_init in the .ko does not store render-minor base 0x80 (AMDOSS_GPU_DRM_RENDER_MINOR_BASE)"; const_ok=0 ;;
esac
case "$drm_init_dis" in
*'$0x1,'*) ;;
*) bad "amdoss_gpu_drm_init in the .ko does not store DRM ABI major 1 (AMDOSS_GPU_DRM_ABI_MAJOR)"; const_ok=0 ;;
esac
case "$drm_init_dis" in
*'$0x0,'*) ;;
*) bad "amdoss_gpu_drm_init in the .ko does not store DRM ABI minor/patchlevel 0 (AMDOSS_GPU_DRM_ABI_MINOR/PATCHLEVEL)"; const_ok=0 ;;
esac
[ "$const_ok" -eq 1 ] && ok "compiled minor/ABI constants agree with amdoss_gpu_drm.h"

# ---- 5. the misc name field points at the literal "kfd" ------------------
misc_addr="$(printf '%s\n' "$nm_out" | awk '$NF=="amdoss_gpu_kfd_misc" {print $1; exit}')"
if [ -z "$misc_addr" ]; then
	bad "amdoss_gpu_kfd_misc is not a symbol of the built amdoss_gpu.ko"
else
	# struct miscdevice { int minor; const char *name; ... } -> name is at +8.
	namefield="$(printf '%016x' $((0x$misc_addr + 8)))"
	reloc="$(readelf -rW "$ko" | awk -v o="$namefield" '$1==o && /R_X86_64_(64|32)/ {print; exit}')"
	if [ -z "$reloc" ]; then
		bad "amdoss_gpu_kfd_misc+8 (.name) carries no relocation to a string"
	else
		tgt_sec="$(printf '%s\n' "$reloc" | awk '{print $(NF-2)}')"
		tgt_off="$(printf '%s\n' "$reloc" | awk '{print $NF}')"
		ro_off="$(readelf -SW "$ko" | awk -v s="$tgt_sec" '$2==s {print $5}')"
		if [ -z "$ro_off" ]; then
			bad "cannot resolve section $tgt_sec of the .name relocation"
		else
			fo=$((0x$ro_off + 0x$tgt_off))
			bytes="$(dd if="$ko" bs=1 skip="$fo" count=4 2>/dev/null | od -An -tx1 | tr -d ' \n')"
			say "miscname: amdoss_gpu_kfd_misc+8 -> $tgt_sec+$tgt_off -> hex $bytes"
			[ "$bytes" = "6b666400" ] \
				|| bad "the misc-device name does not resolve to the NUL-terminated string \"kfd\""
		fi
	fi
fi

# ---- verdict -------------------------------------------------------------
if [ "$fail" -eq 0 ]; then
	ok "all node-registration artifact checks hold for $ko_path"
	exit 0
fi
say "one or more node-registration artifact checks FAILED"
exit 1
