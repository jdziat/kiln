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

/* As amdoss_aie2p_assemble, and also return a malloc()'d map with one
 * 1-based source line per output byte (0 for alignment padding), so tools
 * can report a byte offset as the line that produced it. lines may be NULL. */
int amdoss_aie2p_assemble_lines(const char *source, uint8_t **out, size_t *out_size,
                                unsigned **lines, unsigned *error_line);

/* Wrap program-memory code in a loadable AIE2P ELF32 executable whose one
 * PT_LOAD segment starts at program address 0. The result is accepted by
 * the AIE ELF loader that bootgen and the XRT toolchain use. */
int amdoss_aie2p_write_elf(const uint8_t *code, size_t code_size,
                           uint8_t **out, size_t *out_size);

/* Decode the bundle at code[0..size) into assembler text that
 * amdoss_aie2p_encode() turns back into the same bytes (slots joined by
 * "; ", NOP slots left out where the bundle encodes the same without them).
 * Returns the bundle size in bytes or a negative errno: -EINVAL for an
 * undecodable bundle, -EOVERFLOW if text is too small, -ENODATA if size is
 * shorter than the bundle's format. */
int amdoss_aie2p_decode(const uint8_t *code, size_t size, char *text, size_t text_size);

/* Disassemble a program image into one bundle per line, each followed by
 * a comment with its address and bytes. The listing starts with
 * ".return_align 0" and assembles back to the same image; a run of bytes
 * that does not decode is refused with -EINVAL and *error_offset set.
 * Output is malloc()'d and NUL-terminated. */
int amdoss_aie2p_disassemble(const uint8_t *code, size_t size, char **out,
                             size_t *error_offset);

/* A pipeline hazard: AIE2P has no interlocks, so reading a register before
 * its writer's result lands reads the old value (RAW), and a later write
 * that lands before an earlier one is overwritten by it (WAW). */
enum { AMDOSS_AIE2P_HAZARD_RAW = 1, AMDOSS_AIE2P_HAZARD_WAW = 2 };
struct amdoss_aie2p_hazard {
    int kind;
    size_t writer, reader;  /* bundle offsets in the program */
    char reg[16];
    unsigned need;          /* cycles the reader must trail the writer */
    unsigned distance;      /* cycles it trails by on the shortest path */
};

/* Check a program image (program address 0) against LLVM-AIE's AIE2P
 * itineraries. Up to max hazards go to out; *count gets the total found.
 * Returns 0, or -EINVAL with *error_offset at a bundle it cannot decode. */
int amdoss_aie2p_check(const uint8_t *code, size_t size, struct amdoss_aie2p_hazard *out,
                       size_t max, size_t *count, size_t *error_offset);

const char *amdoss_aie2p_last_error(void);

#ifdef __cplusplus
}
#endif
#endif
