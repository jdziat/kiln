/* SPDX-License-Identifier: MIT */
/* AIE2P assembler for NPU core programs. It accepts LLVM-AIE's textual
 * syntax, one VLIW bundle per line with slot instructions separated by ';',
 * and emits the packet bytes that the AIE2P core fetches. */
#ifndef AMDOSS_NPU_ASM_H
#define AMDOSS_NPU_ASM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { AMDOSS_AIE2P_MAX_BUNDLE = 16 };

/* Encode one bundle such as "mova r1, #1; nopb; movxm p0, #0x70400".
 * Returns the bundle size in bytes (2..16) or a negative errno. On error,
 * amdoss_aie2p_last_error() describes the first rejected token. */
int amdoss_aie2p_encode(const char *bundle, uint8_t out[AMDOSS_AIE2P_MAX_BUNDLE]);

/* Assemble newline-separated bundles. "name:" defines a label at the next
 * bundle; "#name" may replace any branch or immediate operand. ".p2align N"
 * pads with NOP bundles to 2^N bytes. '//' starts a comment and other
 * directives are ignored. Returns 0 and a malloc()'d buffer, or a negative
 * errno and sets *error_line (1-based). */
int amdoss_aie2p_assemble(const char *source, uint8_t **out, size_t *out_size,
                          unsigned *error_line);

/* Wrap program-memory code in a loadable AIE2P ELF32 executable whose one
 * PT_LOAD segment starts at program address 0. The result is accepted by
 * the AIE ELF loader that bootgen and the XRT toolchain use. */
int amdoss_aie2p_write_elf(const uint8_t *code, size_t code_size,
                           uint8_t **out, size_t *out_size);

const char *amdoss_aie2p_last_error(void);

#ifdef __cplusplus
}
#endif
#endif
