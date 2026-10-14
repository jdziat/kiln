#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
#
# build-npu-module.sh - build the renamed NPU module (amdoss) out-of-tree
# against the running kernel's headers.
#
# The module source lives at driver/amdxdna (our buildable, renamed copy of
# the vendored source of record in driver/vendor/amdxdna). Because the module
# Kbuild resolves its include roots relative to $(src) as
#   -I$(src)/../../include/uapi   and   -I$(src)/../../include
# the build has to happen in a tree whose driver/amdxdna sits beside an
# include/ directory. We create exactly that as a disposable tree under
# .build/amdoss-module, populated with links so no source is ever retyped.
#
# Nothing is written under /lib/modules and no external module framework is
# used: the only make invocation is against the headers of the running kernel.
#
# Usage:
#   tools/build-npu-module.sh            # build
#   tools/build-npu-module.sh --clean    # remove only the disposable tree
#
set -euo pipefail

# ---- Paths -------------------------------------------------------------

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

KERNEL_VER="${KERNEL_VER:-$(uname -r)}"
# The kernel build path: headers of the running kernel.
KERNEL_BUILD="${KERNEL_BUILD:-/lib/modules/${KERNEL_VER}/build}"

MODULE_SRC="${REPO_ROOT}/driver/amdxdna"
MODULE_INCLUDE="${REPO_ROOT}/driver/include"
VENDOR_CONFIGURE="${REPO_ROOT}/driver/vendor/configure_kernel.sh"

BUILD_ROOT="${REPO_ROOT}/.build"
BUILD_TREE="${BUILD_ROOT}/amdoss-module"
BUILD_MODDIR="${BUILD_TREE}/driver/amdxdna"
BUILD_INCLUDE="${BUILD_TREE}/include"
KO_OUT_DIR="${REPO_ROOT}/build"
KO_OUT="${KO_OUT_DIR}/amdoss.ko"

# Version string handed to the source on the command line; it never edits a
# source file to set the module version.
MODULE_VER="amdoss-0.1"

# ---- Clean mode --------------------------------------------------------

if [ "${1:-}" = "--clean" ] || [ "${1:-}" = "clean" ]; then
	echo ">>> removing disposable build dir: ${BUILD_TREE}"
	rm -rf "${BUILD_TREE}"
	echo ">>> clean done (only the disposable build dir was removed; source untouched)"
	exit 0
fi

# ---- Sanity checks -----------------------------------------------------

if [ ! -d "${KERNEL_BUILD}/include/linux" ]; then
	echo "ERROR: kernel build tree not found at ${KERNEL_BUILD}" >&2
	echo "       Looked for ${KERNEL_BUILD}/include/linux." >&2
	echo "       Install the headers for ${KERNEL_VER} or set KERNEL_BUILD." >&2
	exit 1
fi

if [ ! -d "${MODULE_SRC}" ]; then
	echo "ERROR: module source not found at ${MODULE_SRC}" >&2
	echo "       driver/amdxdna is the buildable renamed module; it must exist" >&2
	echo "       beside driver/include for the Kbuild include paths to resolve." >&2
	exit 1
fi

if [ ! -d "${MODULE_INCLUDE}" ]; then
	echo "ERROR: module include root not found at ${MODULE_INCLUDE}" >&2
	exit 1
fi

if [ ! -x "${VENDOR_CONFIGURE}" ] && [ ! -f "${VENDOR_CONFIGURE}" ]; then
	echo "ERROR: ${VENDOR_CONFIGURE} not found (needed to generate config_kernel.h)" >&2
	exit 1
fi

# ---- 1. Disposable build tree (links, never retyped source) -----------

echo ">>> creating disposable build tree: ${BUILD_TREE}"
rm -rf "${BUILD_TREE}"
mkdir -p "${BUILD_TREE}/driver"
# driver/amdxdna as a symlink farm of the real module source.
cp -rs "${MODULE_SRC}" "${BUILD_MODDIR}"
# include/ points at the real module include root, so $(src)/../../include
# and $(src)/../../include/uapi resolve out of tree.
ln -s "${MODULE_INCLUDE}" "${BUILD_INCLUDE}"

# ---- 2. config_kernel.h via the vendored configure script -------------

echo ">>> generating config_kernel.h with the vendored configure_kernel.sh"
KERNEL_VER="${KERNEL_VER}" KERNEL_SRC="${KERNEL_BUILD}" \
	OUT="${BUILD_MODDIR}/config_kernel.h" \
	bash "${VENDOR_CONFIGURE}"
if [ ! -s "${BUILD_MODDIR}/config_kernel.h" ]; then
	echo "ERROR: config_kernel.h was not generated at ${BUILD_MODDIR}/config_kernel.h" >&2
	exit 1
fi

# ---- 3. Build against the running kernel headers ----------------------

echo ">>> building in ${BUILD_MODDIR} against ${KERNEL_BUILD}"
# MODULE_VER_STR is set from the command line; the source is never edited.
MODULE_CFLAGS="-DAMDXDNA_DEVEL -DMODULE_VER_STR='\"${MODULE_VER}\"'"
make -C "${KERNEL_BUILD}" M="${BUILD_MODDIR}" \
	OFT_CONFIG_AMDXDNA_PCI=y OFT_CONFIG_AMDXDNA_OF=n \
	CFLAGS_MODULE="${MODULE_CFLAGS}" \
	modules

# ---- 4. Collect the built .ko and report it ---------------------------

BUILT_KO=""
for cand in "${BUILD_MODDIR}/amdoss.ko" "${BUILD_MODDIR}"/*.ko; do
	if [ -f "${cand}" ]; then
		BUILT_KO="${cand}"
		break
	fi
done
if [ -z "${BUILT_KO}" ]; then
	echo "ERROR: no .ko produced under ${BUILD_MODDIR}" >&2
	exit 1
fi

mkdir -p "${KO_OUT_DIR}"
cp -f "${BUILT_KO}" "${KO_OUT}"
# Also keep a copy inside the disposable build tree.
mkdir -p "${BUILD_TREE}/build"
cp -f "${BUILT_KO}" "${BUILD_TREE}/build/amdoss.ko"

echo ">>> built module: ${BUILT_KO}"
echo ">>> installed to: ${KO_OUT}"
echo ">>> modinfo version: $(modinfo -F version "${KO_OUT}")"
echo ">>> modinfo name:    $(modinfo -F name "${KO_OUT}")"
