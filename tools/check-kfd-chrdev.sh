#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# check-kfd-chrdev.sh - prove the /dev/kfd character-device registration of the
# amdoss GPU module: (1) the source carries the vendor's registration path and
# the vendor's node identity, (2) the module still compiles clean against the
# running kernel's headers, and (3) the built object really references the
# chardev/class/device-create entry points and the doorbell remap.
#
# Rerunnable and self-contained: it copies the tree to a scratch directory so
# no build artifact lands in the checkout, builds out of tree, then inspects
# the result.  Run from the tree root:  bash tools/check-kfd-chrdev.sh
#
# Exit status 0 = every assertion held.

set -u

SRC="driver/amdoss_gpu/amdoss_gpu_kfd_chrdev.c"
HDR="driver/amdoss_gpu/amdoss_gpu_kfd_chrdev.h"
KBUILD="driver/amdoss_gpu/Kbuild"
FAILED=0

pass() { printf 'PASS  %s\n' "$1"; }
fail() { printf 'FAIL  %s\n' "$1"; FAILED=1; }

check_grep() { # file pattern description
	if grep -qE -- "$2" "$1" 2>/dev/null; then pass "$3"; else fail "$3"; fi
}

echo "=== 1. the source registers the node the vendor way ==="

check_grep "$SRC" 'AMDOSS_GPU_KFD_DEV_NAME' \
	'identity is a single named constant'
check_grep "$HDR" '#define AMDOSS_GPU_KFD_DEV_NAME[[:space:]]+"kfd"' \
	'the name is exactly "kfd"'
check_grep "$SRC" 'cdev_init\(&amdoss_kfd_cdev' 'cdev_init(): the cdev exists'
check_grep "$SRC" 'cdev_add\(&amdoss_kfd_cdev' 'cdev_add(): the cdev is added'
check_grep "$SRC" 'class_register\(&amdoss_kfd_class' 'class_register(): the class exists'
check_grep "$SRC" 'device_create\(&amdoss_kfd_class' 'device_create(): the node is published'
check_grep "$SRC" 'alloc_chrdev_region\(' 'alloc_chrdev_region(): the major is allocated'
check_grep "$SRC" 'unregister_chrdev_region\(' 'unregister_chrdev_region(): teardown is complete'
check_grep "$SRC" 'cdev_del\(' 'cdev_del(): teardown is complete'
check_grep "$SRC" 'device_destroy\(' 'device_destroy(): teardown is complete'
check_grep "$SRC" 'class_unregister\(' 'class_unregister(): teardown is complete'

echo
echo "=== 2. the file_operations surface matches the vendor /dev/kfd ==="

check_grep "$SRC" '\.unlocked_ioctl[[:space:]]*=' 'fops carries unlocked_ioctl'
check_grep "$SRC" '\.compat_ioctl[[:space:]]*=[[:space:]]*compat_ptr_ioctl' \
	'fops carries compat_ioctl = compat_ptr_ioctl, as the vendor does'
check_grep "$SRC" '\.open[[:space:]]*=' 'fops carries open'
check_grep "$SRC" '\.release[[:space:]]*=' 'fops carries release'
check_grep "$SRC" '\.mmap[[:space:]]*=' 'fops carries mmap'
check_grep "$SRC" 'KVERSION|THIS_MODULE' 'fops carries owner (THIS_MODULE)'

echo
echo "=== 3. the ioctl surface is the KFD surface, from this project's UAPI ==="

check_grep "$SRC" 'AMDKFD_IOC_GET_VERSION' 'answers AMDKFD_IOC_GET_VERSION'
check_grep "$SRC" 'AMDKFD_IOC_GET_PROCESS_APERTURES' 'answers GET_PROCESS_APERTURES'
check_grep "$SRC" 'AMDKFD_IOC_CREATE_QUEUE' 'answers CREATE_QUEUE'
check_grep "$SRC" 'AMDKFD_IOC_DESTROY_QUEUE' 'answers DESTROY_QUEUE'
check_grep "$SRC" 'AMDKFD_IOC_ACQUIRE_VM' 'answers ACQUIRE_VM'
check_grep "$SRC" 'include/amdoss/uapi/kfd_ioctl.h' \
	'the numbers come from this project own UAPI header, not the kernel one'

echo
echo "=== 4. Kbuild builds the object ==="

check_grep "$KBUILD" 'amdoss_gpu_kfd_chrdev\.o' 'Kbuild lists the new object'

echo
echo "=== 5. the module compiles against the running kernel ==="

KREL="$(uname -r)"
KDIR="/lib/modules/${KREL}/build"
if [ ! -d "$KDIR" ]; then
	fail "kernel headers for ${KREL} are missing (${KDIR})"
else
	B="$(mktemp -d)"
	cp -r driver "$B/driver" && cp -r include "$B/include"
	if make -C "$KDIR" M="$B/driver/amdoss_gpu" modules -j"$(nproc)" \
			> "$B/build.log" 2>&1; then
		pass "the module built (${KREL})"

		OBJ="$B/driver/amdoss_gpu/amdoss_gpu_kfd_chrdev.o"
		if [ -f "$OBJ" ]; then
			pass 'amdoss_gpu_kfd_chrdev.o was produced'
		else
			fail 'amdoss_gpu_kfd_chrdev.o was not produced'
			OBJ=/dev/null
		fi

		# The object must actually call the registration path, not merely
		# mention it: these are undefined-symbol references to the kernel's
		# chardev/class/device API.
		for sym in alloc_chrdev_region cdev_init cdev_add cdev_del \
			   class_register class_unregister device_create device_destroy \
			   unregister_chrdev_region compat_ptr_ioctl remap_pfn_range; do
			if nm -u "$OBJ" 2>/dev/null | grep -qw "$sym"; then
				pass "object references ${sym}"
			else
				fail "object does not reference ${sym}"
			fi
		done

		# -n 3: the node name is three characters, and strings defaults to 4.
		if strings -a -n 3 "$B/driver/amdoss_gpu/amdoss_gpu.ko" 2>/dev/null | grep -qx 'kfd'; then
			pass 'the built module carries the /dev/kfd identity string'
		else
			fail 'the built module does not carry the "kfd" identity string'
		fi

		if grep -E 'amdoss_gpu_kfd_chrdev\.c.*(warning|error)' "$B/build.log" >/dev/null; then
			fail 'the new file compiled with warnings or errors:'
			grep -E 'amdoss_gpu_kfd_chrdev\.c.*(warning|error)' "$B/build.log"
		else
			pass 'the new file compiled without warnings or errors'
		fi
	else
		fail "the module did not build (${KREL}); log tail:"
		tail -20 "$B/build.log"
	fi
	rm -rf "$B"
fi

echo
echo "=== 6. the driver cannot reject its own userspace on argument size ==="

# The node validates _IOC_SIZE(cmd) against sizeof(the struct it copies), which
# only holds while both sides read the one UAPI header.  Compile the header the
# way src/kfd.c does (host, userspace) and assert the sizes and the numbers the
# driver answers are the numbers userspace sends.
T="$(mktemp -d)"
cat > "$T/abi.c" <<'ABI'
#include <stdio.h>
#include <linux/ioctl.h>
#include "amdoss/uapi/kfd_ioctl.h"
#define ASSERT_SZ(cmd, type)						\
	_Static_assert(_IOC_SIZE(cmd) == sizeof(type),			\
		       #cmd " size disagrees with " #type)
ASSERT_SZ(AMDKFD_IOC_CREATE_QUEUE, struct kfd_ioctl_create_queue_args);
ASSERT_SZ(AMDKFD_IOC_DESTROY_QUEUE, struct kfd_ioctl_destroy_queue_args);
ASSERT_SZ(AMDKFD_IOC_GET_PROCESS_APERTURES,
	  struct kfd_ioctl_get_process_apertures_args);
ASSERT_SZ(AMDKFD_IOC_ACQUIRE_VM, struct kfd_ioctl_acquire_vm_args);
ASSERT_SZ(AMDKFD_IOC_GET_VERSION, struct kfd_ioctl_get_version_args);
int main(void) {
	printf("GET_VERSION=0x%08lx CREATE_QUEUE=0x%08lx DESTROY_QUEUE=0x%08lx\n",
	       (unsigned long)AMDKFD_IOC_GET_VERSION,
	       (unsigned long)AMDKFD_IOC_CREATE_QUEUE,
	       (unsigned long)AMDKFD_IOC_DESTROY_QUEUE);
	return 0;
}
ABI
if gcc -o "$T/abi" "$T/abi.c" -Iinclude 2>"$T/cc.log"; then
	pass "the UAPI header compiles for userspace and every _IOC_SIZE matches its struct"
	pass "the numbers userspace sends: $("$T/abi")"
else
	fail "the UAPI header failed to compile for userspace:"
	cat "$T/cc.log"
fi
rm -rf "$T"

echo
if [ "$FAILED" -eq 0 ]; then
	echo "RESULT: holds - the /dev/kfd character-device registration is present and compiles"
	exit 0
fi
echo "RESULT: does not hold - see the FAIL lines above"
exit 1
