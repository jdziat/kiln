/* SPDX-License-Identifier: MIT */
#ifndef AMDOSS_NPU_IRGEN_H
#define AMDOSS_NPU_IRGEN_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Lower placed AIE2P assembly-core designs to physical MLIR for the CDO
 * generator. Supports static single-consumer FIFOs, one-to-one zero-offset
 * memtile links, and FIFOs between neighbouring compute tiles, which share one
 * buffer ring through the memory interface instead of using DMA. Core regions
 * must be empty; kernels are assembled separately.
 * Runtime sequences are preserved with FIFO symbols renamed to shim allocations,
 * not compiled to instructions. Output is malloc-owned, NUL-terminated, and
 * out_size excludes the terminator. On failure outputs are NULL/zero. */
int amdoss_npu_irgen(const char *text, size_t size, char **out, size_t *out_size,
                     char *diagnostic, size_t diagnostic_size);
/* Lower the same placed design, but return AIE2P assembler .equ lines naming
 * what a hand-written core program needs: for each FIFO end on a compute tile,
 * <fifo>_buff_<n> (core-local buffer addresses), <fifo>_prod_lock and
 * <fifo>_cons_lock (core lock ids), <fifo>_depth and <fifo>_bytes. A consumer
 * acquires cons_lock and releases prod_lock; a producer does the reverse. The
 * values match the physical IR amdoss_npu_irgen() emits for the same input.
 * A FIFO between two cores appears once per end, each in that core's view. */
int amdoss_npu_irgen_symbols(const char *text, size_t size, char **out, size_t *out_size,
                             char *diagnostic, size_t diagnostic_size);
/* The same symbols for the FIFO ends on one tile, so each core program of a
 * multi-core design assembles with its own names. -ENOENT if the design does
 * not declare the tile. */
int amdoss_npu_irgen_tile_symbols(const char *text, size_t size, unsigned col, unsigned row,
                                  char **out, size_t *out_size,
                                  char *diagnostic, size_t diagnostic_size);
#ifdef __cplusplus
}
#endif
#endif
