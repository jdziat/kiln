/* SPDX-License-Identifier: MIT */
/* A small, self-contained assembler for the GFX11 subset of AMDHSA kernels
 * that kiln emits. It encodes individual instructions and assembles a list
 * of (mnemonic, operands) into a machine-code buffer, so the driver can build
 * its own code objects without clang, ld.lld, or any other external tool. */
#ifndef KILN_ASM_H
#define KILN_ASM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Target ISA for the cleanroom AMDGCN assembler. */
enum kiln_isa {
    KILN_ISA_GFX11 = 0,   /* RDNA3 / RDNA3.5 (gfx1100..gfx1153) */
    KILN_ISA_GFX942 = 1,  /* CDNA3 (MI300X / MI325X gfx942, and CDNA2/3 GFX9) */
    KILN_ISA_GFX12 = 2    /* RDNA4 (RX 9070 / AI PRO R9700, gfx1200/gfx1201) */
};

/* Encode one instruction into up to three 32-bit words (GFX11 default).
 * Returns the number of words (1, 2 or 3), or a negative errno. */
int kiln_asm_encode(const char *text, uint32_t words[3]);
/* Encode one instruction for an explicit AMDGCN ISA. */
int kiln_asm_encode_isa(enum kiln_isa isa, const char *text, uint32_t words[3]);

/* Assemble newline-separated instructions (GFX11 default). */
int kiln_asm_assemble(const char *text, unsigned char *out, size_t out_size);
int kiln_asm_assemble_isa(enum kiln_isa isa, const char *text,
                            unsigned char *out, size_t out_size);

/* Where assembly stopped: the 1-based source line and the offending text. */
struct kiln_asm_diag {
    unsigned line;
    char text[96];
    char message[96];   /* why the line was rejected */
};

/* Why the most recent kiln_asm_encode call on this thread failed. */
const char *kiln_asm_last_error(void);

/* As kiln_asm_assemble, and on failure fills diag (when non-NULL) with the
 * line that could not be assembled. ".text" is the only directive accepted;
 * any other directive is rejected rather than ignored. */
int kiln_asm_assemble_diag(const char *text, unsigned char *out, size_t out_size,
                             struct kiln_asm_diag *diag);
int kiln_asm_assemble_diag_isa(enum kiln_isa isa, const char *text,
                                 unsigned char *out, size_t out_size,
                                 struct kiln_asm_diag *diag);

#ifdef __cplusplus
}
#endif
#endif
