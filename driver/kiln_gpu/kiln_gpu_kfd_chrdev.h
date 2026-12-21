/* SPDX-License-Identifier: MIT */
/*
 * kiln_gpu_kfd_chrdev.h - the /dev/kfd character-device registration of the
 * kiln GPU module.
 *
 * This is the kernel-only half of the KFD side: kiln_gpu_kfd.c owns the
 * hardware-independent queue/scratch logic, and this file owns the node
 * itself - its char-device identity, its file_operations, and the
 * cdev_add plus class/device_create path that lands it at /dev/kfd.
 *
 * The registration is one per module, not one per PCI function, which is what
 * the vendor stack does too: amdkfd calls kfd_chardev_init() once from
 * kfd_module_init() (kfd_module.c), never from a device probe.  So the node
 * exists as soon as the module is loaded, before and independently of whether
 * the GPU function has been claimed; a request that needs the card resolves it
 * late and answers -ENODEV until the function is bound.
 *
 * Only the kernel build sees this: Kbuild defines KILN_GPU_KERNEL_BUILD and
 * lists kiln_gpu_kfd_chrdev.o; CMakeLists.txt's host shim library
 * (kiln_gpu_logic) does not.
 */
#ifndef _KILN_GPU_KFD_CHRDEV_H
#define _KILN_GPU_KFD_CHRDEV_H

struct kiln_gpu_device;

/*
 * The node name.  Recovered from the vendor /dev/kfd: amdkfd's kfd_chardev.c
 * declares `static const char kfd_dev_name[] = "kfd";` and uses that one
 * string for the chrdev name, the class name and the device name.
 */
#define KILN_GPU_KFD_DEV_NAME		"kfd"

#ifdef KILN_GPU_KERNEL_BUILD

/* Register the node with the /dev/kfd identity.  Called once from
 * kiln_gpu_init(), before the PCI driver is registered. */
/* The AMDKFD_IOC_* dispatch; the probe-path misc /dev/kfd in
 * kiln_gpu_nodes.c installs this as its fops. */
extern const struct file_operations kiln_gpu_kfd_chrdev_fops;

/* The dispatch and client lifecycle the misc /dev/kfd in kiln_gpu_nodes.c
 * installs, so the one live node answers the real AMDKFD_IOC_* family. */
struct file;
struct vm_area_struct;
long kiln_gpu_kfd_unlocked_ioctl(struct file *file, unsigned int cmd,
				   unsigned long arg);
int kiln_gpu_kfd_open(struct inode *inode, struct file *file);
int kiln_gpu_kfd_release(struct inode *inode, struct file *file);
int kiln_gpu_kfd_mmap(struct file *file, struct vm_area_struct *vma);

int kiln_gpu_kfd_chrdev_init(void);

/* Tear the node down and forget the bound device.  Called once from
 * kiln_gpu_exit(). */
void kiln_gpu_kfd_chrdev_exit(void);

/* Publish/withdraw the device requests are answered against.  Called from the
 * PCI probe and remove paths; the node itself stays registered either way. */
void kiln_gpu_kfd_chrdev_bind(struct kiln_gpu_device *adev);
void kiln_gpu_kfd_chrdev_unbind(struct kiln_gpu_device *adev);

/* The device a request is answered against, or NULL when unbound. */
struct kiln_gpu_device *kiln_gpu_kfd_chrdev_adev(void);

/* Registration state, for the module's own reporting and tests. */
int kiln_gpu_kfd_chrdev_registered(void);
unsigned int kiln_gpu_kfd_chrdev_major(void);

#endif /* KILN_GPU_KERNEL_BUILD */

#endif /* _KILN_GPU_KFD_CHRDEV_H */
