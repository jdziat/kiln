/* SPDX-License-Identifier: MIT */
/* kiln_shim.h - the check macro the drv-gpu- userspace unit tests share.
 *
 * A test includes "kiln_shim.h", defines int main(void), and uses
 * kiln_check()/kiln_summary(); the summary returns the process exit code,
 * so ctest reports failure. */
#ifndef _KILN_SHIM_H
#define _KILN_SHIM_H
#include <stdio.h>
#include "linux/types.h"

static int kiln_failures;

#define kiln_check(cond, msg) do { \
	if (cond) { printf("ok:   %s\n", (msg)); } \
	else { printf("FAIL: %s (%s:%d)\n", (msg), __FILE__, __LINE__); kiln_failures++; } \
} while (0)

#define kiln_summary() ( \
	printf("\n%s (%d failures)\n", kiln_failures ? "TESTS FAILED" : "ALL TESTS PASSED", \
	       kiln_failures), \
	kiln_failures ? 1 : 0)
#endif
