#!/bin/bash
# check-probe-wires-nodes.sh -- prove, IN THE BUILT MODULE (driver/amdoss_gpu/
# amdoss_gpu.ko and not the sources), that PCI probe wires the DRM render node
# and the /dev/kfd node on bind, and that remove unwinds them again.
#
# The stops, all read out of the built .ko:
#   A. amdoss_gpu_probe's machine code sits at a known offset, and objdump -dr
#      shows a relocation/call from within that body to amdoss_gpu_drm_init
#      (corroborated independently with readelf -r).
#   B. the DRM render node is really published on bind: amdoss_gpu_probe reaches
#      drm_dev_alloc and drm_dev_register over the module's own call graph.
#   C. amdoss_gpu_remove's machine code carries a relocation/call to
#      amdoss_gpu_drm_fini.
#   D. the /dev/kfd node is really published on bind: amdoss_gpu_probe reaches
#      amdoss_gpu_kfd_init and misc_register, and the module carries the "kfd"
#      misc-device name.
#
# It rebuilds with tools/build-gpu-module.sh and never installs, loads, binds,
# or reboots anything.
#
# Exit status: 0 only while every stop above holds; nonzero otherwise, naming
# the failing stop and the missing edge.

set -u
REPO="$(cd "$(dirname "$0")/.." && pwd)"
cd "$REPO" || { echo "check-probe-wires-nodes: cannot enter $REPO"; exit 2; }

KO="driver/amdoss_gpu/amdoss_gpu.ko"
BUILD="tools/build-gpu-module.sh"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

FAIL=0
stop_ok()   { echo "check-probe-wires-nodes: STOP $1 ok: $2"; }
stop_fail() { echo "check-probe-wires-nodes: STOP $1 FAILED: $2"; FAIL=1; }

# ---------------------------------------------------------------- 0. rebuild
echo "check-probe-wires-nodes: rebuilding with $BUILD"
if ! bash "$BUILD" > "$TMP/build.log" 2>&1; then
	echo "check-probe-wires-nodes: STOP 0 FAILED: $BUILD exited nonzero"
	tail -n 20 "$TMP/build.log"
	exit 1
fi
if [ ! -s "$KO" ]; then
	echo "check-probe-wires-nodes: STOP 0 FAILED: $KO missing or empty after build"
	exit 1
fi
stop_ok 0 "$BUILD built $KO ($(stat -c %s "$KO") bytes)"

# ------------------------------------------------- 1. symbols and disassembly
if ! nm -n "$KO" > "$TMP/nm.txt" 2>/dev/null; then
	echo "check-probe-wires-nodes: STOP 0 FAILED: nm cannot read $KO"
	exit 1
fi
if ! objdump -dr "$KO" > "$TMP/dis.txt" 2>/dev/null; then
	echo "check-probe-wires-nodes: STOP 0 FAILED: objdump cannot read $KO"
	exit 1
fi
readelf -rW "$KO" > "$TMP/rel.txt" 2>/dev/null
strings -n 3 "$KO" > "$TMP/strings.txt" 2>/dev/null

addr_of() { awk -v s="$1" '$3==s {print $1; found=1} END{if(!found) exit 1}' "$TMP/nm.txt"; }
# body_of SYM: the objdump lines of one function, header first.
body_of() {
	awk -v sym="$1" '
		$0 ~ ("^[0-9a-f]+ <" sym ">:") { f=1; print; next }
		f && /^[0-9a-f]+ </ { f=0 }
		f { print }
	' "$TMP/dis.txt"
}
# has_reloc BODYFILE SYM: a relocation from inside that body to SYM.
has_reloc() { grep -qE "R_X86_64_(PLT32|PC32|32S|32)[[:space:]]+$2(-|$|\+)" "$1"; }

# call graph: caller -> relocation target, for every function in the module.
awk '
	/^[0-9a-f]+ </ {
		cur=$0; sub(/^[0-9a-f]+ </,"",cur); sub(/>:.*$/,"",cur); next
	}
	/R_X86_64_(PLT32|PC32|32S)/ {
		for (i=1;i<=NF;i++) {
			if ($i ~ /^R_X86_64_(PLT32|PC32|32S)$/) {
				t=$ (i+1)
				sub(/-0x[0-9a-f]+$/,"",t); sub(/-[0-9]+$/,"",t)
				if (cur!="" && t!="") print cur" "t
				break
			}
		}
	}
' "$TMP/dis.txt" > "$TMP/edges.txt"
if [ ! -s "$TMP/edges.txt" ]; then
	echo "check-probe-wires-nodes: STOP 0 FAILED: no relocation edges found in $KO"
	exit 1
fi

# reach ROOT: every symbol reachable from ROOT over the call graph, one per line
reach() {
	awk -v root="$1" '
		{ adj[$1]=adj[$1]" "$2 }
		END {
			r[root]=1
			for (pass=0; pass<200; pass++) {
				changed=0
				for (f in adj) {
					if (f in r) {
						n=split(adj[f], a, " ")
						for (i=1;i<=n;i++)
							if (a[i]!="" && !(a[i] in r)) { r[a[i]]=1; changed=1 }
					}
				}
				if (!changed) break
			}
			for (s in r) print s
		}' "$TMP/edges.txt"
}
# direct ROOT: the relocation targets of ROOT's own body
direct() { awk -v root="$1" '$1==root {print $2}' "$TMP/edges.txt" | sort -u; }

for s in amdoss_gpu_probe amdoss_gpu_remove amdoss_gpu_drm_init amdoss_gpu_drm_fini \
	 amdoss_gpu_kfd_init amdoss_gpu_nodes_register; do
	if ! grep -qE " [tT] $s\$" "$TMP/nm.txt"; then
		echo "check-probe-wires-nodes: STOP 0 FAILED: $KO has no symbol $s"
		exit 1
	fi
done

REACH="$(reach amdoss_gpu_probe)"
DIRECT="$(direct amdoss_gpu_probe)"
REMOVE_DIRECT="$(direct amdoss_gpu_remove)"

# ------------------------------------------------------------------ stop A
PROBE_ADDR="$(addr_of amdoss_gpu_probe)" || PROBE_ADDR=""
PROBE_HDR="$(grep -cE "^[0-9a-f]+ <amdoss_gpu_probe>:" "$TMP/dis.txt")"
body_of amdoss_gpu_probe > "$TMP/probe.body"
if [ -z "$PROBE_ADDR" ] || [ "$PROBE_HDR" != "1" ]; then
	stop_fail A "amdoss_gpu_probe is not a single disassemblable body in $KO"
elif ! has_reloc "$TMP/probe.body" amdoss_gpu_drm_init; then
	stop_fail A "missing edge amdoss_gpu_probe -> amdoss_gpu_drm_init in $KO"
elif ! grep -qE "R_X86_64_(PLT32|PC32|32S)[[:space:]]+[0-9a-f]+ amdoss_gpu_drm_init([[:space:]]|$)" "$TMP/rel.txt"; then
	stop_fail A "readelf -r does not corroborate a relocation to amdoss_gpu_drm_init"
else
	stop_ok A "probe at 0x$PROBE_ADDR calls amdoss_gpu_drm_init (objdump -dr + readelf -r agree)"
fi

# ------------------------------------------------------------------ stop B
RENDER_OK=1
for s in drm_dev_alloc drm_dev_register; do
	if ! printf '%s\n' "$REACH" | grep -qx "$s"; then
		stop_fail B "the render node is not published on bind: $s is unreachable from amdoss_gpu_probe"
		RENDER_OK=0
	fi
done
if [ "$RENDER_OK" = 1 ]; then
	stop_ok B "probe reaches drm_dev_alloc and drm_dev_register (render node published on bind)"
fi

# ------------------------------------------------------------------ stop C
body_of amdoss_gpu_remove > "$TMP/remove.body"
if ! has_reloc "$TMP/remove.body" amdoss_gpu_drm_fini; then
	stop_fail C "missing edge amdoss_gpu_remove -> amdoss_gpu_drm_fini in $KO"
elif ! printf '%s\n' "$REMOVE_DIRECT" | grep -qx amdoss_gpu_drm_fini; then
	stop_fail C "amdoss_gpu_remove has no relocation to amdoss_gpu_drm_fini"
elif ! grep -qE "R_X86_64_(PLT32|PC32|32S)[[:space:]]+[0-9a-f]+ amdoss_gpu_drm_fini([[:space:]]|$)" "$TMP/rel.txt"; then
	stop_fail C "readelf -r does not corroborate a relocation to amdoss_gpu_drm_fini"
else
	stop_ok C "amdoss_gpu_remove calls amdoss_gpu_drm_fini (objdump -dr + readelf -r agree)"
fi

# ------------------------------------------------------------------ stop D
KFD_OK=1
if ! printf '%s\n' "$DIRECT" | grep -qx amdoss_gpu_kfd_init; then
	stop_fail D "missing edge amdoss_gpu_probe -> amdoss_gpu_kfd_init in $KO"
	KFD_OK=0
fi
if ! printf '%s\n' "$REACH" | grep -qx misc_register; then
	stop_fail D "the /dev/kfd node is not published on bind: misc_register is unreachable from amdoss_gpu_probe"
	KFD_OK=0
fi
if ! grep -qx kfd "$TMP/strings.txt"; then
	stop_fail D "$KO carries no misc-device name \"kfd\""
	KFD_OK=0
fi
if [ "$KFD_OK" = 1 ]; then
	stop_ok D "probe reaches amdoss_gpu_kfd_init and misc_register; module carries the \"kfd\" node name"
fi

# ------------------------------------------------------------------ verdict
if [ "$FAIL" != 0 ]; then
	echo "check-probe-wires-nodes: FAIL -- probe does not wire the render node and /dev/kfd in $KO"
	exit 1
fi
echo "check-probe-wires-nodes: PASS -- probe wires the render node and /dev/kfd in $KO"
exit 0
