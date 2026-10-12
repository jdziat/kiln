/* SPDX-License-Identifier: MIT */
#include "amdoss/npu.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(void)
{
  amdoss_npu *npu = NULL;
  int rc = amdoss_npu_open(&npu, NULL);
  if (rc == -ENODEV || rc == -ENOENT || rc == -EACCES) {
    fprintf(stderr, "SKIP: no usable AMDXDNA accelerator (%s)\n", strerror(-rc));
    return 77;
  }
  if (rc) { fprintf(stderr, "open: %s\n", strerror(-rc)); return 1; }
  struct amdoss_npu_info info;
  rc = amdoss_npu_info(npu, &info);
  if (rc) { fprintf(stderr, "info: %s\n", strerror(-rc)); goto fail; }
  printf("%s PCI %s: AIE %ux%u, fw %u.%u.%u\n", info.node, info.pci_slot,
         info.aie_cols, info.aie_rows, info.firmware_major, info.firmware_minor,
         info.firmware_patch);
  amdoss_npu_buffer *bo = NULL;
  /* First DEVICE allocation starts at the heap base; firmware will reject
   * a heap host address that is not aligned to its 64 MiB page size. */
  rc = amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_DEVICE, &bo);
  if (rc) { fprintf(stderr, "device buffer: %s\n", strerror(-rc)); goto fail; }
  if ((uintptr_t)amdoss_npu_buffer_map(bo) % (64u << 20)) {
    fprintf(stderr, "device heap host address is not 64 MiB aligned\n");
    goto fail;
  }
  amdoss_npu_buffer_destroy(bo);
  bo = NULL;
  rc = amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_SHMEM, &bo);
  if (rc) { fprintf(stderr, "buffer create: %s\n", strerror(-rc)); goto fail; }
  unsigned char *map = amdoss_npu_buffer_map(bo);
  if (!map) { fprintf(stderr, "buffer did not map\n"); amdoss_npu_buffer_destroy(bo); goto fail; }
  memset(map, 0xa5, 4096);
  rc = amdoss_npu_buffer_sync(bo, 0, 0, 4096);
  amdoss_npu_buffer_destroy(bo);
  if (rc) { fprintf(stderr, "buffer sync: %s\n", strerror(-rc)); goto fail; }
  rc = amdoss_npu_buffer_create(npu, 4096, AMDOSS_NPU_BUFFER_DEVICE, &bo);
  if (rc) { fprintf(stderr, "device buffer: %s\n", strerror(-rc)); goto fail; }
  memset(amdoss_npu_buffer_map(bo), 0x5a, 4096);
  amdoss_npu_buffer_destroy(bo);
  uint32_t context;
  rc = amdoss_npu_context_create(npu, 1, 0, &context);
  if (rc) { fprintf(stderr, "context create: %s\n", strerror(-rc)); goto fail; }

  /* The device starts with no contexts; creating one must make it enumerate.
   * A capacity-1 query when more than one context exists must report -ENOSPC
   * with the required count, matching the driver's buffer_size contract. */
  size_t nctx = 0;
  rc = amdoss_npu_query_contexts(npu, NULL, &nctx);
  if (rc) { fprintf(stderr, "context query (discover): %s\n", strerror(-rc)); goto fail; }
  struct amdoss_npu_hwctx one;
  size_t cap = 1;
  int rc2 = amdoss_npu_query_contexts(npu, &one, &cap);
  if (nctx > 1 && (rc2 != -ENOSPC || cap != nctx)) {
    fprintf(stderr, "context query (undersized): rc=%d cap=%zu want %zu\n", rc2, cap, nctx);
    goto fail;
  }
  struct amdoss_npu_hwctx ctxs[16];
  size_t got = nctx < 16 ? nctx : 16;
  rc = amdoss_npu_query_contexts(npu, ctxs, &got);
  if (rc) { fprintf(stderr, "context query: %s\n", strerror(-rc)); goto fail; }
  int found = 0;
  for (size_t i = 0; i < got; ++i)
    if (ctxs[i].context_id == context && ctxs[i].pid == (int64_t)getpid()) found = 1;
  if (!found) { fprintf(stderr, "created context %u not in query result\n", context); goto fail; }
  printf("context %u enumerated among %zu hw contexts\n", context, got);

  rc = amdoss_npu_context_destroy(npu, context);
  if (rc) { fprintf(stderr, "context destroy: %s\n", strerror(-rc)); goto fail; }
  amdoss_npu_close(npu);
  return 0;
fail:
  amdoss_npu_close(npu);
  return 1;
}
