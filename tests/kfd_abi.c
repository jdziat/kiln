/* SPDX-License-Identifier: MIT */
/* Host-only checks of the KFD API contract. The queue and AQL packet layouts
 * are pinned by _Static_assert in src/kfd.c, so they are verified on every
 * build; this test covers argument validation, which needs no /dev/kfd. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "kiln/kfd.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

#define EXPECT(cond)                                                          \
  do {                                                                        \
    if (!(cond)) {                                                            \
      fprintf(stderr, "FAIL: %s (line %d)\n", #cond, __LINE__);               \
      return 1;                                                               \
    }                                                                         \
  } while (0)

int main(void) {
  /* Out-pointers start non-NULL so the test proves each call clears them. */
  kiln_kfd *kfd = (kiln_kfd *)&kfd;
  EXPECT(kiln_kfd_open(NULL, -1, &kfd) == -EINVAL);
  EXPECT(kfd == NULL);
  EXPECT(kiln_kfd_open(NULL, -1, NULL) == -EINVAL);

  kiln_kfd_queue *queue = (kiln_kfd_queue *)&queue;
  EXPECT(kiln_kfd_queue_create(NULL, 64, &queue) == -EINVAL);
  EXPECT(queue == NULL);

  struct kiln_kfd_dispatch dispatch = {.kernel_object = 1, .grid = {1, 1, 1}, .block = {1, 1, 1}};
  EXPECT(kiln_kfd_dispatch(NULL, &dispatch) == -EINVAL);
  EXPECT(kiln_kfd_buffer_size(NULL) == 0);
  EXPECT(kiln_kfd_buffer_map(NULL) == NULL);

  /* Default drain/dispatch timeout and KILN_WAIT_TIMEOUT_MS override bounds. */
  EXPECT(unsetenv("KILN_WAIT_TIMEOUT_MS") == 0);
  EXPECT(kiln_kfd_default_timeout_ms() == 120000u);
  EXPECT(setenv("KILN_WAIT_TIMEOUT_MS", "45000", 1) == 0);
  EXPECT(kiln_kfd_default_timeout_ms() == 45000u);
  EXPECT(setenv("KILN_WAIT_TIMEOUT_MS", "1000", 1) == 0);
  EXPECT(kiln_kfd_default_timeout_ms() == 1000u);
  EXPECT(setenv("KILN_WAIT_TIMEOUT_MS", "3600000", 1) == 0);
  EXPECT(kiln_kfd_default_timeout_ms() == 3600000u);
  EXPECT(setenv("KILN_WAIT_TIMEOUT_MS", "999", 1) == 0);
  EXPECT(kiln_kfd_default_timeout_ms() == 120000u);
  EXPECT(setenv("KILN_WAIT_TIMEOUT_MS", "3600001", 1) == 0);
  EXPECT(kiln_kfd_default_timeout_ms() == 120000u);
  EXPECT(setenv("KILN_WAIT_TIMEOUT_MS", "45000ms", 1) == 0);
  EXPECT(kiln_kfd_default_timeout_ms() == 120000u);
  EXPECT(setenv("KILN_WAIT_TIMEOUT_MS", "", 1) == 0);
  EXPECT(kiln_kfd_default_timeout_ms() == 120000u);
  EXPECT(unsetenv("KILN_WAIT_TIMEOUT_MS") == 0);

  puts("PASS: KFD API rejects invalid arguments without a device");
  return 0;
}
