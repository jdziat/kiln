/* SPDX-License-Identifier: MIT */
/* AIE2P CDO generation from MLIR-AIE physical IR.
 *
 * The vendor flow runs aiecc | xchesscc | bootgen. This module replaces the
 * aiecc step: it parses the "input_physical_with_elfs.mlir" partition
 * description that aiecc leaves next to an app and lowers it to the two CDO
 * images the NPU firmware loads:
 *
 *   init.bin   lock/buffer initialization, every DMA buffer descriptor, the
 *              channel start queues, and the stream-switch routing tables.
 *   enable.bin the one MASK_WRITE that releases each compute core's reset.
 *
 * The emitted bytes match MLIR-AIE's AIERT backend (which drives libxaie's
 * CDO IO backend) byte for byte, so the output can be compared against
 * main_aie_cdo_init.bin / main_aie_cdo_enable.bin. Only the physical IR is
 * read; no MLIR, libxaie, bootgen or hardware is needed. */
#ifndef AMDOSS_NPU_CDO_H
#define AMDOSS_NPU_CDO_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum amdoss_npu_cdo_kind {
    AMDOSS_NPU_CDO_INIT = 0,
    AMDOSS_NPU_CDO_ENABLE = 1,
};

/* Generate one AIE2P CDO image from physical-IR text.
 *
 * kind selects the image. On success *out is overwritten with a malloc()'d
 * little-endian CDO v2 file and *out_size is its length in bytes; the caller
 * owns *out (free()). On error *out is NULL, *out_size is 0, and a negative
 * errno is returned; amdoss_npu_cdo_last_error() describes the first rejected
 * construct. */
int amdoss_npu_cdo_generate(enum amdoss_npu_cdo_kind kind, const char *mlir,
                            size_t size, void **out, size_t *out_size);

/* Describe the last parse or lowering failure on this thread. The pointer is
 * valid until the next amdoss_npu_cdo_generate() call on the same thread. */
const char *amdoss_npu_cdo_last_error(void);

#ifdef __cplusplus
}
#endif
#endif
