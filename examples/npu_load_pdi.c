/* SPDX-License-Identifier: MIT */
#include "amdoss/npu.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Load a compatible, one-column PDI without executing a command stream. */
int main(int argc, char **argv)
{
  if (argc != 2) {
    fprintf(stderr, "usage: %s ONE_COLUMN_PDI\n", argv[0]);
    return 2;
  }
  FILE *file = fopen(argv[1], "rb");
  if (!file) { perror(argv[1]); return 1; }
  long size;
  if (fseek(file, 0, SEEK_END) || (size = ftell(file)) <= 0 ||
      size > (16L << 20) || fseek(file, 0, SEEK_SET)) {
    fprintf(stderr, "PDI must be a nonempty file no larger than 16 MiB\n");
    fclose(file);
    return 1;
  }
  amdoss_npu *npu = NULL;
  amdoss_npu_buffer *pdi = NULL;
  uint32_t context = 0;
  int rc = amdoss_npu_open(&npu, NULL);
  if (rc) goto done;
  rc = amdoss_npu_buffer_create(npu, (size_t)size, AMDOSS_NPU_BUFFER_DEVICE, &pdi);
  if (rc) goto done;
  if (fread(amdoss_npu_buffer_map(pdi), 1, (size_t)size, file) != (size_t)size) {
    rc = -EIO;
    goto done;
  }
  rc = amdoss_npu_context_create(npu, 1, 0, &context);
  if (rc) goto done;
  struct amdoss_npu_cu cu = {.pdi = pdi, .function = 0};
  rc = amdoss_npu_context_configure(npu, context, &cu, 1);
  if (!rc) printf("Configured one CU from %ld-byte PDI\n", size);
done:
  fclose(file);
  if (context) {
    int destroy_rc = amdoss_npu_context_destroy(npu, context);
    if (!rc) rc = destroy_rc;
  }
  /* close also releases BOs, preserving their lifetime through teardown */
  amdoss_npu_close(npu);
  if (rc) fprintf(stderr, "PDI load: %s (%d)\n", strerror(-rc), rc);
  return rc ? 1 : 0;
}
