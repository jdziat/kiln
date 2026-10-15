#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# check-kfd-ioctls.sh - the AMDKFD_IOC_* command surface of amdoss_gpu_kfd.c.
#
# amdoss_gpu_kfd.c decodes the AMDKFD_IOC_* commands the validation suite drives
# with their numbers repeated from the project's UAPI
# (include/amdoss/uapi/kfd_ioctl.h), because Kbuild does not put that header on
# the module include path.  This script joins the three sides and fails if they
# disagree:
#
#   (1) every command src/kfd.c drives has an entry in the driver's number
#       table, so a command cannot be half-added;
#   (2) every table entry's number is the UAPI header's own _IOC nr for that
#       command;
#   (3) every table entry has a case in the dispatch switch;
#   (4) it prints the UAPI commands the suite does NOT drive, so a decoded but
#       unexercised command is visible rather than silently assumed.
#
# Exits 0 only when all 8 suite-driven commands are handled.
set -u

root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root" || exit 1

kfd_c="$root/driver/amdoss_gpu/amdoss_gpu_kfd.c"
uapi_h="$root/include/amdoss/uapi/kfd_ioctl.h"
suite_c="$root/src/kfd.c"

for f in "$kfd_c" "$uapi_h" "$suite_c"; do
	if [ ! -f "$f" ]; then
		echo "FAIL: missing $f"
		exit 1
	fi
done

out="$(awk -v suite="$suite_c" -v kfd="$kfd_c" -v uapi="$uapi_h" '
function norm(s) { gsub(/^0x/, "", s); gsub(/u$/, "", s); gsub(/^0+/, "", s); return tolower(s) }

# ---- the commands the validation suite drives ----
FILENAME == suite {
	while (match($0, /AMDKFD_IOC_[A-Z_]+/)) {
		driven[substr($0, RSTART, RLENGTH)] = 1
		$0 = substr($0, RSTART + RLENGTH)
	}
	next
}

# ---- the driver: its number table and its dispatch cases ----
FILENAME == kfd {
	if ($0 ~ /amdoss_gpu_kfd_ioctl_table\[/ && $0 ~ /=/) intable = 1
	if (intable && $0 ~ /\{ *0x[0-9a-fA-F]+u, *"AMDKFD_IOC_[A-Z_]+"/) {
		match($0, /0x[0-9a-fA-F]+u/);        num = substr($0, RSTART, RLENGTH)
		match($0, /"AMDKFD_IOC_[A-Z_]+"/);   name = substr($0, RSTART + 1, RLENGTH - 2)
		table[name] = num
		torder[++ntable] = name
	}
	if (intable && $0 ~ /^};/) intable = 0

	if ($0 ~ /case AMDOSS_KFD_IOC_[A-Z_]+:/) {
		match($0, /AMDOSS_KFD_IOC_[A-Z_]+/)
		cases[substr($0, RSTART + 15, RLENGTH - 15)] = 1
	}
	next
}

# ---- the UAPI header: each AMDKFD_IOC_* macro and its _IOC nr ----
FILENAME == uapi {
	if ($0 ~ /^#define AMDKFD_IOC_[A-Z_]+[ \t]/) { pending = $2; next }
	if (pending != "" && $0 ~ /AMDKFD_IO[WR]*\(0x[0-9a-fA-F]+,/) {
		match($0, /0x[0-9a-fA-F]+/)
		uapi_nr[pending] = substr($0, RSTART, RLENGTH)
		uapi_order[++nuapi] = pending
		pending = ""
	}
	next
}

END {
	nd = 0
	for (c in driven) nd++

	printf "kfd ioctl surface\n"
	printf "  suite-driven commands: %d\n", nd
	printf "  driver table entries:  %d\n", ntable

	# (1) 8/8: every suite-driven command is in the table.
	missing = 0
	for (c in driven)
		if (!(c in table)) {
			printf "FAIL: %s is driven by the suite but is not in the driver table\n", c
			missing++
			bad = 1
		}
	handled = nd - missing
	printf "  handled:               %d/%d\n", handled, nd
	if (handled == nd)
		printf "  %d/%d suite-driven commands handled\n", handled, nd

	# (2) each table number is the UAPI _IOC nr for that command.
	checked = 0
	for (i = 1; i <= ntable; i++) {
		n = torder[i]
		if (!(n in uapi_nr)) {
			printf "FAIL: table entry %s is not an AMDKFD_IOC_* in the UAPI header\n", n
			bad = 1
			continue
		}
		if (norm(table[n]) != norm(uapi_nr[n])) {
			printf "FAIL: %s table number %s != UAPI %s\n", n, table[n], uapi_nr[n]
			bad = 1
		}
		checked++
	}
	printf "  numbers pinned:        %d/%d\n", checked, ntable

	# (3) every table entry has a dispatch case.
	for (i = 1; i <= ntable; i++) {
		n = torder[i]
		sub(/^AMDKFD_IOC_/, "", n)
		if (!(n in cases)) {
			printf "FAIL: AMDKFD_IOC_%s is in the driver table with no dispatch case\n", n
			bad = 1
		}
	}

	# (4) the UAPI commands the suite does not drive.
	nu = 0
	for (i = 1; i <= nuapi; i++) {
		n = uapi_order[i]
		if (!(n in driven)) { undriven[n] = 1; nu++ }
	}
	printf "  UAPI commands the suite does not drive: %d\n", nu
	for (i = 1; i <= nuapi; i++) {
		n = uapi_order[i]
		if (n in undriven) printf "    %s\n", n
	}

	if (bad || nd != 8) {
		printf "kfd ioctls: FAIL\n"
		exit 1
	}
	printf "kfd ioctls: 8/8 handled, PASS\n"
	exit 0
}
' "$suite_c" "$kfd_c" "$uapi_h" )"
rc=$?
printf '%s\n' "$out"
exit $rc
