/* SPDX-License-Identifier: MIT */
#ifndef AMDOSS_NPU_RUNTIME_H
#define AMDOSS_NPU_RUNTIME_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Lower a single physical NPU2 runtime sequence to aiex.npu instruction IR.
 * Supports static rank-one runtime buffers, strided shim transfers of up to
 * four dimensions, single-BD DMA tasks with start/await/free, dma_memcpy_nd and
 * dma_wait, shim writebd, and raw write32/maskwrite32/address_patch.
 * Unsupported runtime operations fail explicitly. Input need not be terminated.
 * Output is malloc-owned and NUL-terminated; size excludes the terminator.
 * Failure resets output to NULL/zero and writes a diagnostic when provided. */
int amdoss_npu_runtime(const char *text, size_t size, char **out, size_t *out_size,
                       char *diagnostic, size_t diagnostic_size);
#ifdef __cplusplus
}
#endif
#endif
