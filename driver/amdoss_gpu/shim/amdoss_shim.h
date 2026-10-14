/* SPDX-License-Identifier: MIT */
/* amdoss_shim.h - the check macro the drv-gpu- userspace unit tests share.
 *
 * A test includes "amdoss_shim.h", defines int main(void), and uses
 * amdoss_check()/amdoss_summary(); the summary returns the process exit code,
 * so ctest reports failure. */
#ifndef _AMDOSS_SHIM_H
#define _AMDOSS_SHIM_H
#include <stdio.h>
#include "linux/types.h"

static int amdoss_failures;

#define amdoss_check(cond, msg) do { \
	if (cond) { printf("ok:   %s\n", (msg)); } \
	else { printf("FAIL: %s (%s:%d)\n", (msg), __FILE__, __LINE__); amdoss_failures++; } \
} while (0)

#define amdoss_summary() ( \
	printf("\n%s (%d failures)\n", amdoss_failures ? "TESTS FAILED" : "ALL TESTS PASSED", \
	       amdoss_failures), \
	amdoss_failures ? 1 : 0)
#endif
