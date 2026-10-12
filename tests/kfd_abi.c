/* SPDX-License-Identifier: MIT */
/* Host-only checks of the KFD API contract. The queue and AQL packet layouts
 * are pinned by _Static_assert in src/kfd.c, so they are verified on every
 * build; this test covers argument validation, which needs no /dev/kfd. */
#include "amdoss/kfd.h"

#include <errno.h>
#include <stdio.h>

#define EXPECT(cond)                                                          \
  do {                                                                        \
    if (!(cond)) {                                                            \
      fprintf(stderr, "FAIL: %s (line %d)\n", #cond, __LINE__);               \
      return 1;                                                               \
    }                                                                         \
  } while (0)

int main(void) {
  /* Out-pointers start non-NULL so the test proves each call clears them. */
  amdoss_kfd *kfd = (amdoss_kfd *)&kfd;
  EXPECT(amdoss_kfd_open(NULL, -1, &kfd) == -EINVAL);
  EXPECT(kfd == NULL);
  EXPECT(amdoss_kfd_open(NULL, -1, NULL) == -EINVAL);

  amdoss_kfd_queue *queue = (amdoss_kfd_queue *)&queue;
  EXPECT(amdoss_kfd_queue_create(NULL, 64, &queue) == -EINVAL);
  EXPECT(queue == NULL);

  struct amdoss_kfd_dispatch dispatch = {.kernel_object = 1, .grid = {1, 1, 1}, .block = {1, 1, 1}};
  EXPECT(amdoss_kfd_dispatch(NULL, &dispatch) == -EINVAL);
  EXPECT(amdoss_kfd_buffer_size(NULL) == 0);
  EXPECT(amdoss_kfd_buffer_map(NULL) == NULL);

  puts("PASS: KFD API rejects invalid arguments without a device");
  return 0;
}
