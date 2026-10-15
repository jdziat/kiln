/* SPDX-License-Identifier: MIT */
/* amdoss_nodes_stub.h - the recording surface of the node-registration stand-
 * ins in amdoss_nodes_stub.c.
 *
 * amdoss_gpu_nodes.c is the kernel glue that hands the DRM render node and
 * /dev/kfd to the DRM/misc layers.  Those layers are kernel-only, so the host
 * build replaces them with the stand-ins below: they record the order of the
 * calls the glue makes and can be told to fail individually, which is how
 * tests/drv-gpu-nodes.c pins the registration order and every unwind. */
#ifndef _AMDOSS_NODES_STUB_H
#define _AMDOSS_NODES_STUB_H
#include "linux/types.h"

#define AMDOSS_NODES_STUB_MAX_EVENTS 16

/* One recorded call.  @name is the kernel function the glue invoked. */
struct amdoss_nodes_event {
	const char	*name;
	void		*arg;
};

/* Forget every recorded call, count and injected failure. */
void amdoss_nodes_stub_reset(void);

/* Number of calls recorded since the last reset, and the i-th such call
 * (0 = oldest).  Returns NULL for an out-of-range index. */
int amdoss_nodes_stub_count(void);
const char *amdoss_nodes_stub_event(int i);

/* The pointer that i-th recorded call was handed (0 = oldest), so a test can
 * check that the glue registers and tears down the same objects. */
const void *amdoss_nodes_stub_event_arg(int i);

/* The exact sequence of recorded call names, space-joined, e.g.
 * "drm_dev_alloc drm_dev_register misc_register".  Static buffer. */
const char *amdoss_nodes_stub_trace(void);

/* Inject a failure: the named call records itself as usual and then returns
 * -errno instead of succeeding.  0 disables the injection. */
void amdoss_nodes_stub_fail_alloc(int errno_);
void amdoss_nodes_stub_fail_register(int errno_);
void amdoss_nodes_stub_fail_misc_register(int errno_);

/* What the last misc_register() was handed: its name and fops pointer.  NULL
 * when misc_register() has not been called since the reset. */
const char *amdoss_nodes_stub_misc_name(void);
const void *amdoss_nodes_stub_misc_fops(void);

/* Whether the device from the last drm_dev_alloc() is registered and whether
 * drm_dev_put() has taken it back. */
int amdoss_nodes_stub_dev_registered(void);
int amdoss_nodes_stub_dev_put(void);
#endif
