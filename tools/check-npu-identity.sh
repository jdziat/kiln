#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
#
# check-npu-identity.sh - prove the built amdoss module carries our identity,
# can be loaded alongside the stock amdxdna driver, and leaves the machine as
# it found it.
#
# Steps (each prints PASS or FAIL; the script exits non-zero if any fails):
#   1. modinfo of the built .ko reports version amdoss-0.1 and our description
#      (not the stock "amdxdna driver").
#   2. the built .ko basename is amdoss.ko and its module name is amdoss.
#   3. insmod by explicit path succeeds.
#   4. immediately after insmod the identity file is readable and matches our
#      name, version and srcversion (the srcversion cross-check).
#   5. rmmod succeeds and afterwards the identity path is gone.
#   6. lspci -k still shows 1022:17f0 driven by the stock amdxdna, unchanged.
#   7. the dmesg output added by our window contains no WARNING, BUG, Oops,
#      panic or call trace.
#
# Never unbinds, rebinds, rmmods or touches the live NPU or the GPU, and never
# writes /lib/modules or any DKMS file. An EXIT trap restores state on failure.
#
# Usage: tools/check-npu-identity.sh [path/to/amdoss.ko]
set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

KO="${1:-${REPO_ROOT}/build/amdoss.ko}"

NPU_PCI="0000:c6:00.1"
ID_FILE="/sys/kernel/debug/amdoss/identity"
SYSFS_ID_FILE="/sys/module/amdoss/identity"
SRCVERSION_FILE="/sys/module/amdoss/srcversion"

SUDO=""
if [ "$(id -u)" -ne 0 ]; then
	SUDO="sudo"
fi

LOADED_BY_US=0
PASS=0
FAIL=0

ok()  { printf 'PASS: %s\n' "$1"; PASS=$((PASS+1)); }
bad() { printf 'FAIL: %s\n' "$1"; FAIL=$((FAIL+1)); }

restore() {
	if [ "${LOADED_BY_US}" -eq 1 ]; then
		echo "--- restoring: unloading amdoss"
		${SUDO} rmmod amdoss || true
	fi
}
trap restore EXIT

echo "=== check-npu-identity: ko=${KO} ==="

if [ ! -f "${KO}" ]; then
	echo "FAIL: built module not found at ${KO}" >&2
	exit 1
fi

BASE_LSPCI="$(${SUDO} lspci -k -s "${NPU_PCI}")"
BASE_STOCK_SRCVERSION="$(cat /sys/module/amdxdna/srcversion 2>/dev/null || echo none)"

BASE_DMESG_TS="$(dmesg | tail -1 | sed -n 's/^\[[[:space:]]*\([0-9.]*\)\].*/\1/p')"
[ -z "${BASE_DMESG_TS}" ] && BASE_DMESG_TS=0

KO_VERSION="$(modinfo -F version "${KO}")"
KO_DESC="$(modinfo -F description "${KO}")"
KO_NAME="$(modinfo -F name "${KO}")"

if [ "${KO_VERSION}" = "amdoss-0.1" ]; then
	ok "1a modinfo version is amdoss-0.1"
else
	bad "1a modinfo version is '${KO_VERSION}', expected amdoss-0.1"
fi
if [ -n "${KO_DESC}" ] && [ "${KO_DESC}" != "amdxdna driver" ]; then
	ok "1b modinfo description is ours ('${KO_DESC}')"
else
	bad "1b modinfo description is not ours ('${KO_DESC}')"
fi

if [ "$(basename "${KO}")" = "amdoss.ko" ]; then
	ok "2a basename is amdoss.ko"
else
	bad "2a basename is $(basename "${KO}"), expected amdoss.ko"
fi
if [ "${KO_NAME}" = "amdoss" ] && [ "${KO_NAME}" != "amdxdna" ]; then
	ok "2b module name is amdoss, distinct from amdxdna"
else
	bad "2b module name is '${KO_NAME}', expected amdoss"
fi

if [ -e "/sys/module/amdoss" ]; then
	bad "3 pre-existing amdoss module present; refusing to interfere"
	echo "=== exit: ${PASS} PASS, ${FAIL} FAIL ==="
	exit 1
fi
if INSMOD_ERR="$(${SUDO} insmod "${KO}" 2>&1)"; then
	LOADED_BY_US=1
	ok "3 insmod by explicit path succeeded"
else
	bad "3 insmod failed: ${INSMOD_ERR}"
	echo "=== exit: ${PASS} PASS, ${FAIL} FAIL ==="
	exit 1
fi

IDENT=""
if [ -r "${ID_FILE}" ]; then
	IDENT="$(${SUDO} cat "${ID_FILE}")"
	ok "4a ${ID_FILE} exists and is readable"
else
	bad "4a ${ID_FILE} missing or not readable"
fi

LIVE_SRCVERSION="$(cat "${SRCVERSION_FILE}" 2>/dev/null || echo none)"

if [ -n "${IDENT}" ] && echo "${IDENT}" | grep -q 'amdoss'; then
	ok "4b identity reports name amdoss"
else
	bad "4b identity does not report name amdoss"
fi
if echo "${IDENT}" | grep -q 'amdoss-0.1'; then
	ok "4c identity reports version amdoss-0.1"
else
	bad "4c identity does not report version amdoss-0.1"
fi
if [ "${LIVE_SRCVERSION}" != "none" ] && echo "${IDENT}" | grep -q "${LIVE_SRCVERSION}"; then
	ok "4d identity srcversion matches /sys/module/amdoss/srcversion (${LIVE_SRCVERSION})"
else
	bad "4d identity srcversion does not match ${LIVE_SRCVERSION}"
fi
[ -r "${SYSFS_ID_FILE}" ] && echo "INFO: ${SYSFS_ID_FILE} readable"

if RMMOD_ERR="$(${SUDO} rmmod amdoss 2>&1)"; then
	LOADED_BY_US=0
	ok "5a rmmod amdoss succeeded"
else
	bad "5a rmmod failed: ${RMMOD_ERR}"
fi
if [ ! -e "${ID_FILE}" ] && [ ! -e "/sys/module/amdoss" ]; then
	ok "5b identity path and module are gone after rmmod"
else
	bad "5b identity path or module still present after rmmod"
fi

NOW_LSPCI="$(${SUDO} lspci -k -s "${NPU_PCI}")"
NOW_STOCK_SRCVERSION="$(cat /sys/module/amdxdna/srcversion 2>/dev/null || echo none)"
if echo "${NOW_LSPCI}" | grep -q 'Kernel driver in use: amdxdna'; then
	ok "6a ${NPU_PCI} (1022:17f0) is still driven by the stock amdxdna"
else
	bad "6a ${NPU_PCI} is no longer driven by amdxdna"
fi
if [ "${NOW_STOCK_SRCVERSION}" = "${BASE_STOCK_SRCVERSION}" ] && \
   [ "${NOW_STOCK_SRCVERSION}" != "none" ]; then
	ok "6b stock amdxdna srcversion unchanged (${NOW_STOCK_SRCVERSION})"
else
	bad "6b stock amdxdna srcversion changed: ${BASE_STOCK_SRCVERSION} -> ${NOW_STOCK_SRCVERSION}"
fi

WINDOW="$(dmesg | awk -v t="${BASE_DMESG_TS}" '
	{ if (match($0, /^\[[[:space:]]*[0-9.]+/)) {
		s = substr($0, RSTART+1, RLENGTH-1); gsub(/[^0-9.]/, "", s);
		if (s + 0 > t + 0) print } }')"
if echo "${WINDOW}" | grep -Eq 'WARNING|BUG:|Oops|panic|Call Trace'; then
	bad "7 dmesg window contains a warning/oops/call trace:"
	echo "${WINDOW}" | grep -En 'WARNING|BUG:|Oops|panic|Call Trace' | sed 's/^/    /'
else
	ok "7 dmesg window is clean (no WARNING/BUG/Oops/panic/Call Trace)"
fi

echo "=== exit: ${PASS} PASS, ${FAIL} FAIL ==="
[ "${FAIL}" -eq 0 ]
