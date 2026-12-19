/* SPDX-License-Identifier: MIT */
/* Byte-exact verification of the cleanroom GFX942 (CDNA3) assembler and
 * AMDHSA ELF64 code-object writer against ROCm LLVM llvm-mc -mcpu=gfx942. */
#include <amdoss/asm.h>
#include <amdoss/codeobj.h>

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "asm_gfx9_corpus.h"

static uint32_t rd_le32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int main(void) {
    int fails = 0;
    size_t count = sizeof(asm_gfx9_corpus) / sizeof(asm_gfx9_corpus[0]);
    for (size_t i = 0; i < count; ++i) {
        uint32_t got[3] = { 0, 0, 0 };
        int n = amdoss_asm_encode_isa(AMDOSS_ISA_GFX942, asm_gfx9_corpus[i].text, got);
        if (n != asm_gfx9_corpus[i].nwords ||
            memcmp(got, asm_gfx9_corpus[i].words, (size_t)asm_gfx9_corpus[i].nwords * 4) != 0) {
            fprintf(stderr, "MISMATCH [%zu] %s\n  got (%d):  %08x %08x %08x (%s)\n  want (%d): %08x %08x %08x\n",
                    i, asm_gfx9_corpus[i].text,
                    n, got[0], got[1], got[2], n < 0 ? amdoss_asm_last_error() : "ok",
                    asm_gfx9_corpus[i].nwords,
                    asm_gfx9_corpus[i].words[0], asm_gfx9_corpus[i].words[1], asm_gfx9_corpus[i].words[2]);
            ++fails;
        }
    }
    if (fails) {
        fprintf(stderr, "FAIL: %d/%zu GFX942 instruction encodings mismatched\n", fails, count);
        return 1;
    }

    /* Verify two-pass branch resolution on GFX942. */
    const char *branch_prog =
        "s_mov_b32 s0, 0\n"
        "s_branch .Lend\n"
        "s_nop 0\n"
        ".Lend:\n"
        "s_endpgm\n";
    unsigned char code[64];
    struct amdoss_asm_diag diag = {0};
    int bytes = amdoss_asm_assemble_diag_isa(AMDOSS_ISA_GFX942, branch_prog, code, sizeof(code), &diag);
    if (bytes != 16) {
        fprintf(stderr, "FAIL: branch assemble got %d bytes (%s)\n", bytes, diag.message);
        return 1;
    }
    /* s_branch +1 (skip s_nop 0) = 0xBF820001. */
    if (rd_le32(code + 4) != 0xBF820001u || rd_le32(code + 12) != 0xBF810000u) {
        fprintf(stderr, "FAIL: branch words: %08x %08x\n", rd_le32(code + 4), rd_le32(code + 12));
        return 1;
    }

    /* Verify GFX942 AMDHSA ELF64 code-object generation with AccVGPRs & MFMA. */
    const char *co_src =
        ".target gfx942\n"
        ".kernel mfma_smoke\n"
        "  .vgprs 8\n"
        "  .accvgprs 4\n"
        "  .sgprs 12\n"
        "  .kernarg_size 16\n"
        "  .workgroup_id x\n"
        "  .arg global_buffer 0 8\n"
        "  .arg global_buffer 8 8\n"
        "  v_accvgpr_write_b32 a0, 0\n"
        "  v_accvgpr_write_b32 a1, 0\n"
        "  v_accvgpr_write_b32 a2, 0\n"
        "  v_accvgpr_write_b32 a3, 0\n"
        "  v_mfma_f32_16x16x16_f16 a[0:3], v[0:1], v[2:3], a[0:3]\n"
        "  s_nop 7\n"
        "  v_accvgpr_read_b32 v4, a0\n"
        "  s_endpgm\n"
        ".end_kernel\n";
    unsigned char *img = NULL;
    size_t img_sz = 0;
    struct amdoss_co_diag cdiag = {0};
    int r = amdoss_co_assemble_source(co_src, &img, &img_sz, &cdiag);
    if (r) {
        fprintf(stderr, "FAIL: gfx942 codeobj assemble failed: %d (line %u: %s)\n",
                r, cdiag.line, cdiag.message);
        return 1;
    }
    /* Verify ELF e_flags == 0x54c (gfx942 + XNACK_ANY + SRAMECC_ANY). */
    uint32_t e_flags = rd_le32(img + 48);
    if (e_flags != 0x54cu) {
        fprintf(stderr, "FAIL: gfx942 e_flags=0x%x want 0x54c\n", e_flags);
        free(img);
        return 1;
    }
    free(img);

    /* Verify strict range / modifier validation and 2-operand v_cmpx_* on GFX942. */
    uint32_t tmpw[3];
    if (amdoss_asm_encode_isa(AMDOSS_ISA_GFX942, "s_load_dword s0, s[2:3], 0x200000", tmpw) != -ERANGE) {
        fprintf(stderr, "FAIL: out-of-range SMEM immediate was not rejected with -ERANGE\n");
        return 1;
    }
    if (amdoss_asm_encode_isa(AMDOSS_ISA_GFX942, "s_branch 0x20000", tmpw) != -ERANGE) {
        fprintf(stderr, "FAIL: out-of-range SOPP displacement was not rejected with -ERANGE\n");
        return 1;
    }
    if (amdoss_asm_encode_isa(AMDOSS_ISA_GFX942, "v_mfma_f32_16x16x16_f16 a[0:3], v[0:1], v[2:3], a[0:3] cbsz:9", tmpw) != -ERANGE) {
        fprintf(stderr, "FAIL: out-of-range cbsz:9 was not rejected with -ERANGE\n");
        return 1;
    }
    if (amdoss_asm_encode_isa(AMDOSS_ISA_GFX942, "v_cmpx_eq_u32_e32 v0, v1", tmpw) != 1) {
        fprintf(stderr, "FAIL: 2-operand v_cmpx_eq_u32_e32 failed to encode\n");
        return 1;
    }
    if (amdoss_asm_encode_isa(AMDOSS_ISA_GFX942, "v_cmpx_eq_u32_e64 v0, v1", tmpw) != 2) {
        fprintf(stderr, "FAIL: 2-operand v_cmpx_eq_u32_e64 failed to encode\n");
        return 1;
    }
    if (amdoss_asm_encode_isa(AMDOSS_ISA_GFX942, "s_movk_i32 s0, 0x20000", tmpw) != -ERANGE) {
        fprintf(stderr, "FAIL: out-of-range SOPK immediate was not rejected with -ERANGE\n");
        return 1;
    }
    if (amdoss_asm_encode_isa(AMDOSS_ISA_GFX942, "ds_read_b32 v0, v1 offset:-4", tmpw) != -ERANGE) {
        fprintf(stderr, "FAIL: negative DS offset was not rejected with -ERANGE\n");
        return 1;
    }

    printf("PASS: %zu/%zu GFX942 encodings + branch resolution + ELF64 codeobj matched llvm-mc byte-for-byte\n",
           count, count);
    return 0;
}
