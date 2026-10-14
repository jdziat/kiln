/* SPDX-License-Identifier: MIT */
#ifndef AMDOSS_NPU_RUNTIME_H
#define AMDOSS_NPU_RUNTIME_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Lower a single physical NPU2 runtime sequence to aiex.npu instruction IR.
 * Supports static rank-one runtime buffers and single-BD shim DMA tasks with
 * linear transfers, start/await/free, explicit BD IDs, bursts and repeats.
 * Unsupported runtime operations fail explicitly. Input need not be terminated.
 * Output is malloc-owned and NUL-terminated; size excludes the terminator.
 * Failure resets output to NULL/zero and writes a diagnostic when provided. */
int amdoss_npu_runtime(const char *text, size_t size, char **out, size_t *out_size,
                       char *diagnostic, size_t diagnostic_size);
#ifdef __cplusplus
}
#endif
#endif
