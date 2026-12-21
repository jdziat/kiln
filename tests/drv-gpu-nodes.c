/* SPDX-License-Identifier: MIT */
/* tests/drv-gpu-nodes.c - the node-registration glue of kiln_gpu_nodes.c.
 *
 * kiln_gpu_nodes_register()/kiln_gpu_nodes_unregister() hand the DRM
 * render node and /dev/kfd to the DRM and misc layers.  That is the one part
 * of the module that must not be wrong: a half-registered pair leaves a device
 * node behind that the library will open.  The test drives the glue through
 * the recording stand-ins of shim/kiln_nodes_stub.c - kiln_gpu_nodes.c
 * itself is compiled unchanged into the host logic library - and pins the
 * order of every call and each unwind path.  No hardware is touched.
 *
 * The five behaviours are the register order, and the failure of each of
 * drm_dev_alloc, drm_dev_register and misc_register, plus the teardown order. */
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#include "kiln_shim.h"
#include "kiln_gpu.h"
#include "kiln_nodes_stub.h"

#include <linux/errno.h>

/* Index of the i-th recorded call named @name, or -1. */
static int call_index(const char *name)
{
	int i, n = kiln_nodes_stub_count();

	for (i = 0; i < n; i++)
		if (strcmp(kiln_nodes_stub_event(i), name) == 0)
			return i;
	return -1;
}

static int trace_is(const char *expected)
{
	return strcmp(kiln_nodes_stub_trace(), expected) == 0;
}

static void setup(struct kiln_gpu_device *adev, struct pci_dev *pdev)
{
	memset(adev, 0, sizeof(*adev));
	memset(pdev, 0, sizeof(*pdev));
	pdev->dev.name = "0000:03:00.0";
	adev->pdev = pdev;
}

int main(void)
{
	struct kiln_gpu_device adev;
	struct pci_dev pdev;
	int ret, a, b;

	/* (1) register(): drm_dev_alloc then drm_dev_register then
	 * misc_register, in that order, and 0 on success. */
	kiln_nodes_stub_reset();
	setup(&adev, &pdev);
	ret = kiln_gpu_nodes_register(&adev);
	kiln_check(ret == 0, "nodes_register: returns 0 on success");
	kiln_check(trace_is("drm_dev_alloc drm_dev_register misc_register"),
		     "nodes_register: drm_dev_alloc -> drm_dev_register -> misc_register, in order");
	kiln_check(kiln_nodes_stub_count() == 3,
		     "nodes_register: exactly three layer calls on success");
	kiln_check(adev.drm_dev != NULL,
		     "nodes_register: adev->drm_dev holds the registered device");
	kiln_check(kiln_nodes_stub_dev_registered(),
		     "nodes_register: the DRM device is left registered");
	kiln_check(kiln_nodes_stub_misc_name() != NULL &&
		     strcmp(kiln_nodes_stub_misc_name(), "kfd") == 0,
		     "nodes_register: misc_register is handed the /dev/kfd node");

	/* (1b) NULL device is refused before any layer call. */
	kiln_nodes_stub_reset();
	adev.drm_dev = NULL;
	ret = kiln_gpu_nodes_register(NULL);
	kiln_check(ret == -EINVAL, "nodes_register: refuses a NULL device with -EINVAL");
	kiln_check(kiln_nodes_stub_count() == 0,
		     "nodes_register: a NULL device reaches no layer call");

	/* (2) drm_dev_alloc fails: stop there and return the error, with
	 * neither drm_dev_register nor misc_register called. */
	kiln_nodes_stub_reset();
	setup(&adev, &pdev);
	kiln_nodes_stub_fail_alloc(ENOMEM);
	ret = kiln_gpu_nodes_register(&adev);
	kiln_check(ret == -ENOMEM,
		     "nodes_register: drm_dev_alloc failure returns its error (-ENOMEM)");
	kiln_check(strcmp(kiln_nodes_stub_trace(), "drm_dev_alloc") == 0,
		     "nodes_register: drm_dev_alloc failure calls nothing else");
	kiln_check(call_index("drm_dev_register") < 0,
		     "nodes_register: drm_dev_alloc failure skips drm_dev_register");
	kiln_check(call_index("misc_register") < 0,
		     "nodes_register: drm_dev_alloc failure skips misc_register");
	kiln_check(adev.drm_dev == NULL,
		     "nodes_register: drm_dev_alloc failure leaves adev->drm_dev NULL");

	/* (3) drm_dev_register fails: drm_dev_put undoes the allocation and
	 * misc_register is never reached. */
	kiln_nodes_stub_reset();
	setup(&adev, &pdev);
	kiln_nodes_stub_fail_register(EIO);
	ret = kiln_gpu_nodes_register(&adev);
	kiln_check(ret == -EIO,
		     "nodes_register: drm_dev_register failure returns its error (-EIO)");
	kiln_check(trace_is("drm_dev_alloc drm_dev_register drm_dev_put"),
		     "nodes_register: drm_dev_register failure calls drm_dev_put");
	a = call_index("drm_dev_put");
	kiln_check(a >= 0 && call_index("misc_register") < 0,
		     "nodes_register: drm_dev_register failure skips misc_register");
	kiln_check(!kiln_nodes_stub_dev_registered(),
		     "nodes_register: drm_dev_register failure leaves no live device");

	/* (4) misc_register fails: drm_dev_unregister then drm_dev_put. */
	kiln_nodes_stub_reset();
	setup(&adev, &pdev);
	kiln_nodes_stub_fail_misc_register(EBUSY);
	ret = kiln_gpu_nodes_register(&adev);
	kiln_check(ret == -EBUSY,
		     "nodes_register: misc_register failure returns its error (-EBUSY)");
	kiln_check(trace_is("drm_dev_alloc drm_dev_register misc_register "
			      "drm_dev_unregister drm_dev_put"),
		     "nodes_register: misc_register failure calls drm_dev_unregister then drm_dev_put");
	a = call_index("drm_dev_unregister");
	b = call_index("drm_dev_put");
	kiln_check(a >= 0 && b > a,
		     "nodes_register: misc_register failure order is drm_dev_unregister then drm_dev_put");
	kiln_check(adev.drm_dev == NULL,
		     "nodes_register: misc_register failure clears adev->drm_dev");
	kiln_check(kiln_nodes_stub_misc_name() == NULL,
		     "nodes_register: misc_register failure registers no misc node");

	/* (5) unregister(): misc_deregister then drm_dev_unregister. */
	kiln_nodes_stub_reset();
	setup(&adev, &pdev);
	ret = kiln_gpu_nodes_register(&adev);
	if (ret != 0)
		kiln_check(0, "nodes_unregister: register() must succeed to set up teardown");
	kiln_gpu_nodes_unregister(&adev);
	a = call_index("misc_deregister");
	b = call_index("drm_dev_unregister");
	kiln_check(a >= 0 && b > a,
		     "nodes_unregister: misc_deregister runs before drm_dev_unregister");
	kiln_check(call_index("drm_dev_put") > b,
		     "nodes_unregister: drm_dev_put follows drm_dev_unregister");
	kiln_check(adev.drm_dev == NULL,
		     "nodes_unregister: clears adev->drm_dev");
	kiln_check(!kiln_nodes_stub_dev_registered(),
		     "nodes_unregister: no live DRM device is left");

	/* (5b) A NULL device is a no-op, not a crash. */
	kiln_nodes_stub_reset();
	kiln_gpu_nodes_unregister(NULL);
	kiln_check(kiln_nodes_stub_count() == 0,
		     "nodes_unregister: a NULL device reaches no layer call");

	return kiln_summary();
}
