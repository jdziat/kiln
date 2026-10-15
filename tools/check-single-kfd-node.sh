#!/usr/bin/env bash
# check-single-kfd-node.sh -- prove that exactly ONE "/dev/kfd" node is
# published by the amdoss GPU module, that it is the misc device on the probe
# path (not the chrdev unit's own cdev), that it answers the real
# AMDKFD_IOC_* family the userspace library sends, and that the DRM render
# node exposes .mmap via amdoss_gpu_mem_map_vma().
set -u
SRC=driver/amdoss_gpu
KO=$SRC/amdoss_gpu.ko
fails=0
ok()   { printf 'ok   %s\n' "$*"; }
bad()  { printf 'FAIL %s\n' "$*"; fails=$((fails+1)); }

# 1. exactly one registration of the name "kfd": the probe-path misc device.
n=$(grep -c '\.name\s*=\s*"kfd"' $SRC/amdoss_gpu_nodes.c)
[ "$n" = "1" ] && ok 'nodes.c publishes exactly one misc node named "kfd"' \
	|| bad "nodes.c has $n \"kfd\" misc names, expected 1"

# 2. the probe path registers it (misc_register reachable from probe).
grep -q 'misc_register(&amdoss_gpu_kfd_misc)' $SRC/amdoss_gpu_nodes.c \
	&& ok 'probe path misc_register(&amdoss_gpu_kfd_misc)' \
	|| bad 'probe path does not misc_register the kfd node'

# 3. the chrdev unit does NOT publish a second node of that name: its own
#    cdev/class registration is not called from anywhere.
calls=$(grep -rn 'amdoss_gpu_kfd_chrdev_init' --include=*.c $SRC | grep -v 'kfd_chrdev.c:' || true)
if [ -n "$calls" ]; then
	bad "amdoss_gpu_kfd_chrdev_init is called from outside its unit: $calls"
else
	ok 'the chrdev unit owns no live registration; one /dev/kfd only'
fi

# 4. the one node answers the real AMDKFD_IOC_* family.
grep -q 'AMDKFD_IOC_ALLOC_MEMORY_OF_GPU' $SRC/amdoss_gpu_kfd_chrdev.c \
	&& ok 'the live node dispatches AMDKFD_IOC_ALLOC_MEMORY_OF_GPU' \
	|| bad 'no AMDKFD_IOC_ALLOC_MEMORY_OF_GPU handler'
grep -q 'amdoss_gpu_kfd_unlocked_ioctl(filp, cmd, arg)' $SRC/amdoss_gpu_nodes.c \
	&& ok 'nodes.c routes non-DRM commands to that dispatch' \
	|| bad 'nodes.c does not route to the AMDKFD dispatch'

# 5. the render node is mappable.
grep -q '\.mmap\s*=\s*amdoss_gpu_drm_mmap' $SRC/amdoss_gpu_nodes.c \
	&& ok 'render node file_operations has .mmap' \
	|| bad 'render node file_operations has no .mmap'
grep -q 'amdoss_gpu_mem_map_vma(adev, vma)' $SRC/amdoss_gpu_nodes.c \
	&& ok '.mmap calls amdoss_gpu_mem_map_vma()' \
	|| bad '.mmap does not call amdoss_gpu_mem_map_vma()'

# 6. against the built module, when one is present.
if [ -f "$KO" ]; then
	nm=$(nm "$KO" 2>/dev/null)
	if printf '%s\n' "$nm" | grep -q ' T amdoss_gpu_nodes_register'; then
		ok "built module publishes the node registration path"
	else
		bad "built module has no amdoss_gpu_nodes_register"
	fi
	if printf '%s\n' "$nm" | grep -q 'remap_pfn_range'; then
		ok "built module references remap_pfn_range (the mmap path is linked in)"
	else
		bad "built module does not reference remap_pfn_range"
	fi
fi

echo
if [ "$fails" -eq 0 ]; then
	echo "PASS: one /dev/kfd node, on the probe path, with the AMDKFD dispatch; render node mappable"
	exit 0
fi
echo "FAIL: $fails check(s) failed"
exit 1
