/* SPDX-License-Identifier: MIT */
#ifndef AMDOSS_NPU_IRGEN_H
#define AMDOSS_NPU_IRGEN_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Lower placed AIE2P assembly-core designs to physical MLIR for the CDO
 * generator. Supports static single-consumer FIFOs and one-to-one, zero-offset
 * memtile links. Core regions must be empty; kernels are assembled separately.
 * Runtime sequences are preserved with FIFO symbols renamed to shim allocations,
 * not compiled to instructions. Output is malloc-owned, NUL-terminated, and
 * out_size excludes the terminator. On failure outputs are NULL/zero. */
int amdoss_npu_irgen(const char *text, size_t size, char **out, size_t *out_size,
                     char *diagnostic, size_t diagnostic_size);
#ifdef __cplusplus
}
#endif
#endif
