/* SPDX-License-Identifier: MIT */
/* A small, self-contained assembler for the GFX11 subset of AMDHSA kernels
 * that amdoss emits. It encodes individual instructions and assembles a list
 * of (mnemonic, operands) into a machine-code buffer, so the driver can build
 * its own code objects without clang, ld.lld, or any other external tool. */
#ifndef AMDOSS_ASM_H
#define AMDOSS_ASM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Encode one instruction into up to two 32-bit words. Returns the number of
 * words (1 or 2), or a negative errno on an unknown mnemonic or bad operand.
 * The text is a single instruction, e.g. "v_mov_b32_e32 v1, 0". */
int amdoss_asm_encode(const char *text, uint32_t words[3]);

/* Assemble newline-separated instructions. Writes little-endian machine code
 * into out (capacity out_size) and returns the byte count, or a negative
 * errno. Labels of the form ".Lname:" and "name:" are accepted; branch
 * mnemonics take a label name, and the displacement is resolved in a second
 * pass. */
int amdoss_asm_assemble(const char *text, unsigned char *out, size_t out_size);

/* Where assembly stopped: the 1-based source line and the offending text. */
struct amdoss_asm_diag {
    unsigned line;
    char text[96];
    char message[96];   /* why the line was rejected */
};

/* Why the most recent amdoss_asm_encode call on this thread failed. */
const char *amdoss_asm_last_error(void);

/* As amdoss_asm_assemble, and on failure fills diag (when non-NULL) with the
 * line that could not be assembled. ".text" is the only directive accepted;
 * any other directive is rejected rather than ignored. */
int amdoss_asm_assemble_diag(const char *text, unsigned char *out, size_t out_size,
                             struct amdoss_asm_diag *diag);

#ifdef __cplusplus
}
#endif
#endif
