/* SPDX-License-Identifier: MIT */
#ifndef AMDOSS_NPU_PDI_H
#define AMDOSS_NPU_PDI_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* A little-endian CDO v2 file, including its five-word header. */
struct amdoss_npu_cdo { const void *data; size_t size; };
/* Copy commands exactly. Use this when repacking a CDO that was already
 * normalized, such as the partition extracted from an existing PDI. */
#define AMDOSS_NPU_PDI_VERBATIM 1u
/* Build one unencrypted AIE image partition from CDO files in input order.
 * Each input is normalized independently (as by bootgen): short addresses
 * use WRITE/MASK_WRITE, DMA payloads are aligned within that input CDO.
 * Supports NOP, WRITE[64], MASK_WRITE[64], DMA_WRITE and DELAY. Unknown
 * commands return -ENOTSUP; malformed inputs return -EINVAL.
 * flags may be 0 or AMDOSS_NPU_PDI_VERBATIM.
 * On success caller owns *out (free()); on error outputs are NULL/zero.
 * No hardware is accessed. */
int amdoss_npu_pdi_build(const struct amdoss_npu_cdo *cdos, size_t count,
                        uint32_t id_code, uint32_t extended_id, uint32_t flags,
                        void **out, size_t *out_size);

/* Build the "elfs" CDO for AIE2P compute tiles from in-memory ELF images.
 * For each tile this disables the core, resets its four DMA channels, writes
 * PT_LOAD segments to program or data memory (via XAie's ELF-loader address
 * rules), and releases the DMA resets, matching MLIR-AIE's aie_cdo_elfs.bin.
 * Columns are absolute (0-7); rows must be compute rows (2-5). *out is
 * overwritten, never freed; on success the caller owns it (free()). */
struct amdoss_aie2p_elf { uint8_t column, row; const void *data; size_t size; };
int amdoss_aie2p_elfs_cdo(const struct amdoss_aie2p_elf *elfs, size_t count,
                         void **out, size_t *out_size);
#ifdef __cplusplus
}
#endif
#endif
