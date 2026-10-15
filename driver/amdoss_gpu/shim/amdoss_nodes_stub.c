/* SPDX-License-Identifier: MIT */
/* amdoss_nodes_stub.c - recording host stand-ins for the kernel layers that
 * amdoss_gpu_nodes.c hands the two nodes to (DRM device registration, misc
 * device registration, the DRM file_operations helpers).
 *
 * amdoss_gpu_nodes.c itself is compiled unchanged by the host logic library,
 * so these stand-ins are the only seam: they build a plain record of every call
 * the glue makes, in order, and each can be told to fail.  tests/drv-gpu-nodes.c
 * reads that record to pin the registration order and each unwind path; the
 * behaviour under test is entirely the glue's. */
#include <stdio.h>
#include "linux/types.h"
#include "linux/errno.h"
#include "linux/err.h"
#include "linux/device.h"
#include "linux/miscdevice.h"
#include "drm/drm_drv.h"
#include "drm/drm_file.h"
#include "amdoss_nodes_stub.h"

static struct amdoss_nodes_event events[AMDOSS_NODES_STUB_MAX_EVENTS];
static int nevents;
static int fail_alloc_errno;
static int fail_register_errno;
static int fail_misc_register_errno;
static int dev_put_called;

/* The one device the stand-in drm_dev_alloc() hands out, so that the glue's
 * adev->drm_dev round-trip (set on success, cleared on the misc_register
 * unwind) can be observed. */
static struct drm_device stub_dev;

static const char *stub_misc_name;
static const void *stub_misc_fops;

static void record(const char *name, void *arg)
{
	if (nevents < AMDOSS_NODES_STUB_MAX_EVENTS) {
		events[nevents].name = name;
		events[nevents].arg = arg;
	}
	nevents++;
}

void amdoss_nodes_stub_reset(void)
{
	int i;

	for (i = 0; i < nevents && i < AMDOSS_NODES_STUB_MAX_EVENTS; i++) {
		events[i].name = NULL;
		events[i].arg = NULL;
	}
	nevents = 0;
	dev_put_called = 0;
	fail_alloc_errno = 0;
	fail_register_errno = 0;
	fail_misc_register_errno = 0;
	stub_misc_name = NULL;
	stub_misc_fops = NULL;
	stub_dev.dev_private = NULL;
	stub_dev.registered = 0;
}

const void *amdoss_nodes_stub_event_arg(int i)
{
	if (i < 0 || i >= nevents || i >= AMDOSS_NODES_STUB_MAX_EVENTS)
		return NULL;
	return events[i].arg;
}

int amdoss_nodes_stub_count(void)
{
	return nevents;
}

const char *amdoss_nodes_stub_event(int i)
{
	if (i < 0 || i >= nevents || i >= AMDOSS_NODES_STUB_MAX_EVENTS)
		return NULL;
	return events[i].name;
}

const char *amdoss_nodes_stub_trace(void)
{
	static char buf[512];
	int i, n = 0;

	buf[0] = '\0';
	for (i = 0; i < nevents && i < AMDOSS_NODES_STUB_MAX_EVENTS; i++)
		n += snprintf(buf + n, sizeof(buf) - n, "%s%s",
			      i ? " " : "", events[i].name);
	return buf;
}

void amdoss_nodes_stub_fail_alloc(int errno_) { fail_alloc_errno = errno_; }
void amdoss_nodes_stub_fail_register(int errno_) { fail_register_errno = errno_; }
void amdoss_nodes_stub_fail_misc_register(int errno_) { fail_misc_register_errno = errno_; }

const char *amdoss_nodes_stub_misc_name(void) { return stub_misc_name; }
const void *amdoss_nodes_stub_misc_fops(void) { return stub_misc_fops; }
int amdoss_nodes_stub_dev_registered(void) { return stub_dev.registered; }
int amdoss_nodes_stub_dev_put(void) { return dev_put_called; }

/* ---- the kernel calls the glue makes ---- */

struct drm_device *drm_dev_alloc(const struct drm_driver *driver,
				 struct device *parent)
{
	record("drm_dev_alloc", (void *)driver);
	(void)parent;
	if (fail_alloc_errno)
		return ERR_PTR(-fail_alloc_errno);
	stub_dev.dev_private = NULL;
	stub_dev.driver_name = driver ? driver->name : NULL;
	stub_dev.registered = 0;
	return &stub_dev;
}

int drm_dev_register(struct drm_device *dev, unsigned long flags)
{
	record("drm_dev_register", dev);
	(void)flags;
	if (dev != &stub_dev)
		return -EINVAL;
	if (fail_register_errno)
		return -fail_register_errno;
	dev->registered = 1;
	return 0;
}

void drm_dev_unregister(struct drm_device *dev)
{
	record("drm_dev_unregister", dev);
	if (dev == &stub_dev)
		dev->registered = 0;
}

void drm_dev_put(struct drm_device *dev)
{
	record("drm_dev_put", dev);
	dev_put_called = 1;
	if (dev == &stub_dev)
		dev->registered = 0;
}

int misc_register(struct miscdevice *misc)
{
	record("misc_register", misc);
	if (fail_misc_register_errno)
		return -fail_misc_register_errno;
	stub_misc_name = misc->name;
	stub_misc_fops = misc->fops;
	return 0;
}

void misc_deregister(struct miscdevice *misc)
{
	record("misc_deregister", misc);
	stub_misc_name = NULL;
	stub_misc_fops = NULL;
}

/* The DRM fops helpers the two node tables name.  The node tests never open a
 * file, so these only have to exist and be harmless. */
int drm_open(struct inode *inode, struct file *filp) { (void)inode; (void)filp; return 0; }
int drm_release(struct inode *inode, struct file *filp) { (void)inode; (void)filp; return 0; }
long drm_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{ (void)filp; (void)cmd; (void)arg; return -ENOTTY; }
long drm_compat_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{ (void)filp; (void)cmd; (void)arg; return -ENOTTY; }
unsigned int drm_poll(struct file *filp, void *wait) { (void)filp; (void)wait; return 0; }
long drm_read(struct file *filp, char *buf, size_t count, loff_t *offset)
{ (void)filp; (void)buf; (void)count; (void)offset; return -ENOTTY; }
loff_t noop_llseek(struct file *filp, loff_t offset, int whence)
{ (void)filp; (void)offset; (void)whence; return 0; }
