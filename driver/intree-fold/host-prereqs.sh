#!/usr/bin/env bash
# host-prereqs.sh - kernel-build host tools for the in-tree fold.
#
#   --report   list the required kernel-build host tools, FOUND <path> or MISSING;
#              always exits 0 (a missing tool is a report, not an error)
#   --install  print and then run the exact apt-get line that installs what is
#              missing (idempotent: nothing to do when all tools are present)
#
# No argument prints this usage and exits 2. This script never writes /boot or
# /lib/modules, never runs depmod/insmod/modprobe, and never boots anything.
set -euo pipefail

# Required to configure and build a kernel here. flex and bison are what
# `make olddefconfig` needs; bc, openssl and pahole are used later in the build
# (kernel arithmetic, module signing, BTF generation).
REQUIRED_TOOLS=(flex bison bc openssl pahole)
APT_PACKAGES=(flex bison)

usage() {
	sed -n '2,10p' "$0" | sed 's/^# \{0,1\}//'
	cat <<'USAGE'

usage: host-prereqs.sh --report | --install
USAGE
}

die() { local code=$1; shift; printf 'host-prereqs: %s\n' "$*" >&2; exit "$code"; }

tool_path() { command -v -- "$1" 2>/dev/null || true; }

missing_tools() {
	local t
	for t in "${REQUIRED_TOOLS[@]}"; do
		[ -n "$(tool_path "$t")" ] || printf '%s\n' "$t"
	done
}

do_report() {
	local t path missing=()
	printf 'kernel-build host tools (required: %s)\n' "${REQUIRED_TOOLS[*]}"
	for t in "${REQUIRED_TOOLS[@]}"; do
		path=$(tool_path "$t")
		if [ -n "$path" ]; then
			printf '  FOUND   %-8s %s\n' "$t" "$path"
		else
			printf '  MISSING %-8s (not on PATH)\n' "$t"
			missing+=("$t")
		fi
	done
	if [ "${#missing[@]}" -eq 0 ]; then
		printf 'all required kernel-build host tools present\n'
	else
		printf 'missing: %s\n' "${missing[*]}"
		printf 'install with: sudo apt-get install -y %s\n' "${APT_PACKAGES[*]}"
	fi
	return 0
}

do_install() {
	local missing=() t
	mapfile -t missing < <(missing_tools)
	if [ "${#missing[@]}" -eq 0 ]; then
		printf 'nothing to install: all required tools are present\n'
		return 0
	fi
	printf 'missing: %s\n' "${missing[*]}"
	printf 'the following command will be run:\n'
	printf '  sudo apt-get install -y %s\n' "${APT_PACKAGES[*]}"
	if ! command -v sudo >/dev/null 2>&1; then
		die 4 "sudo not found; run as root or install sudo"
	fi
	sudo apt-get install -y "${APT_PACKAGES[@]}"
	printf 'install finished; re-check with: host-prereqs.sh --report\n'
}

case "${1:-}" in
	--report) do_report;;
	--install) do_install;;
	--help|-h) usage; exit 0;;
	'') usage >&2; exit 2;;
	*) printf 'host-prereqs: unknown argument: %s\n' "$1" >&2; usage >&2; exit 2;;
esac
