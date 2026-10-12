/* SPDX-License-Identifier: MIT */
/* Exercise the public DRM_AMDXDNA_HWCTX_ASSIGN_DBG_BUF / REMOVE_DBG_BUF
 * hardware-context config. The aie2 driver implements it by forwarding an
 * MSG_OP_CONFIG_DEBUG_BO firmware request that registers a DEVICE BO as the
 * context's coredump/log region, so this is a real driver path that the XRT
 * userspace wrapper previously did not expose.
 *
 * The test creates a context, allocates a DEVICE debug BO, attaches and
 * detaches it, and checks both ioctls report success. Firmware that predates
 * coredump support rejects the attach; that is reported as -EOPNOTSUPP and the
 * test skips rather than failing. */
#include "amdoss/npu.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
  amdoss_npu *npu = NULL;
  amdoss_npu_buffer *debug = NULL;
  uint32_t context = 0;
  int result = 1;

  int rc = amdoss_npu_open(&npu, NULL);
  if (rc == -ENODEV || rc == -ENOENT || rc == -EACCES) {
    fprintf(stderr, "SKIP: no usable AMDXDNA accelerator (%s)\n", strerror(-rc));
    return 77;
  }
  if (rc) { fprintf(stderr, "open: %s\n", strerror(-rc)); return 1; }

  rc = amdoss_npu_context_create(npu, 1, 0, &context);
  if (rc) { fprintf(stderr, "context create: %s\n", strerror(-rc)); goto out; }

  /* A debug BO must be a DEVICE BO so the kernel can translate it to a device
   * address relative to the shared heap before handing it to firmware. */
  rc = amdoss_npu_buffer_create(npu, 1u << 20, AMDOSS_NPU_BUFFER_DEVICE, &debug);
  if (rc) { fprintf(stderr, "debug buffer create: %s\n", strerror(-rc)); goto out; }

  rc = amdoss_npu_context_attach_debug_buffer(npu, context, debug);
  if (rc == -EOPNOTSUPP) {
    fprintf(stderr, "SKIP: firmware does not support the debug BO registration\n");
    result = 77;
    goto out;
  }
  if (rc) { fprintf(stderr, "attach debug buffer: %s\n", strerror(-rc)); goto out; }

  /* A BO can be assigned to one context at a time: attaching it to a second
   * context is refused with -EBUSY before any firmware request is sent. */
  uint32_t other = 0;
  rc = amdoss_npu_context_create(npu, 1, 0, &other);
  if (rc) { fprintf(stderr, "second context create: %s\n", strerror(-rc)); goto out; }
  rc = amdoss_npu_context_attach_debug_buffer(npu, other, debug);
  amdoss_npu_context_destroy(npu, other);
  if (rc != -EBUSY) {
    fprintf(stderr, "cross-context attach returned %d, expected -EBUSY\n", rc);
    goto out;
  }

  rc = amdoss_npu_context_detach_debug_buffer(npu, context, debug);
  if (rc) { fprintf(stderr, "detach debug buffer: %s\n", strerror(-rc)); goto out; }

  /* Detaching a buffer that is not attached should be refused, not silently
   * accepted: the driver returns -EINVAL from aie2_ctx_detach_debug_bo. */
  rc = amdoss_npu_context_detach_debug_buffer(npu, context, debug);
  if (rc != -EINVAL) {
    fprintf(stderr, "second detach returned %d, expected -EINVAL\n", rc);
    goto out;
  }

  printf("PASS: attached and detached a device debug buffer on NPU context %u\n",
         context);
  result = 0;

out:
  if (context)
    amdoss_npu_context_destroy(npu, context);
  amdoss_npu_buffer_destroy(debug);
  amdoss_npu_close(npu);
  return result;
}
