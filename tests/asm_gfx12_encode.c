/* SPDX-License-Identifier: MIT */
/* Byte-exact verification of the cleanroom GFX12 (RDNA4, gfx1200 / gfx1201)
 * assembler and AMDHSA ELF64 code-object writer against ROCm LLVM llvm-mc -mcpu=gfx1201. */
#include <kiln/asm.h>
#include <kiln/codeobj.h>

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "asm_gfx12_corpus.h"

static uint32_t rd_le32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int main(void) {
    int fails = 0;
    size_t count = sizeof(asm_gfx12_corpus) / sizeof(asm_gfx12_corpus[0]);
    for (size_t i = 0; i < count; ++i) {
        uint32_t got[3] = { 0, 0, 0 };
        int n = kiln_asm_encode_isa(KILN_ISA_GFX12, asm_gfx12_corpus[i].text, got);
        if (n != asm_gfx12_corpus[i].nwords ||
            memcmp(got, asm_gfx12_corpus[i].words, (size_t)asm_gfx12_corpus[i].nwords * 4) != 0) {
            fprintf(stderr,
                    "MISMATCH [%zu] %s\n  got (%d):  %08x %08x %08x (%s)\n  want (%d): %08x %08x %08x\n",
                    i, asm_gfx12_corpus[i].text,
                    n, got[0], got[1], got[2], n < 0 ? kiln_asm_last_error() : "ok",
                    asm_gfx12_corpus[i].nwords,
                    asm_gfx12_corpus[i].words[0], asm_gfx12_corpus[i].words[1],
                    asm_gfx12_corpus[i].words[2]);
            ++fails;
        }
    }
    if (fails) {
        fprintf(stderr, "FAIL: %d/%zu GFX12 instruction encodings mismatched\n", fails, count);
        return 1;
    }

    /* Verify two-pass branch resolution across 96-bit VGLOBAL instructions on GFX12. */
    const char *branch_prog =
        "s_mov_b32 s0, 0\n"
        "s_branch .Lend\n"
        "global_load_b32 v0, v[2:3], off\n"
        ".Lend:\n"
        "s_endpgm\n";
    unsigned char code[64];
    struct kiln_asm_diag diag = {0};
    int bytes = kiln_asm_assemble_diag_isa(KILN_ISA_GFX12, branch_prog, code, sizeof(code), &diag);
    /* s_mov_b32 (4) + s_branch (4) + global_load_b32 (12) + s_endpgm (4) = 24 bytes. */
    if (bytes != 24) {
        fprintf(stderr, "FAIL: branch assemble got %d bytes (%s)\n", bytes, diag.message);
        return 1;
    }
    /* s_branch +3 (skip 3-dword global_load_b32) = 0xBFA00003; s_endpgm = 0xBFB00000. */
    if (rd_le32(code + 4) != 0xBFA00003u || rd_le32(code + 20) != 0xBFB00000u) {
        fprintf(stderr, "FAIL: branch words: %08x %08x\n", rd_le32(code + 4), rd_le32(code + 20));
        return 1;
    }

    /* Verify GFX1200 and GFX1201 AMDHSA ELF64 code-object generation and descriptors. */
    const char *targets[2] = { "gfx1200", "gfx1201" };
    const uint32_t expected_mach[2] = { 0x48u, 0x4eu };
    for (int ti = 0; ti < 2; ++ti) {
        char co_src[1024];
        snprintf(co_src, sizeof(co_src),
                 ".target %s\n"
                 ".kernel wmma_smoke\n"
                 "  .vgprs 16\n"
                 "  .sgprs 16\n"
                 "  .kernarg_size 16\n"
                 "  .workgroup_id x\n"
                 "  .arg global_buffer 0 8\n"
                 "  .arg global_buffer 8 8\n"
                 "  s_load_b128 s[4:7], s[0:1], 0x0\n"
                 "  s_wait_kmcnt 0\n"
                 "  v_wmma_f32_16x16x16_f16 v[0:7], v[8:11], v[12:15], v[0:7]\n"
                 "  s_barrier_signal -1\n"
                 "  s_barrier_wait -1\n"
                 "  s_endpgm\n"
                 ".end_kernel\n",
                 targets[ti]);
        unsigned char *img = NULL;
        size_t img_sz = 0;
        struct kiln_co_diag cdiag = {0};
        int r = kiln_co_assemble_source(co_src, &img, &img_sz, &cdiag);
        if (r) {
            fprintf(stderr, "FAIL: %s codeobj assemble failed: %d (line %u: %s)\n",
                    targets[ti], r, cdiag.line, cdiag.message);
            return 1;
        }
        uint32_t e_flags = rd_le32(img + 48);
        if (e_flags != expected_mach[ti]) {
            fprintf(stderr, "FAIL: %s e_flags=0x%x want 0x%x\n", targets[ti], e_flags, expected_mach[ti]);
            free(img);
            return 1;
        }
        free(img);
    }

    /* Verify strict error rejection on bad operands/modifiers. */
    uint32_t tmpw[3];
    if (kiln_asm_encode_isa(KILN_ISA_GFX12, "global_atomic_add_u32 v4, v[8:9], v12, off", tmpw) >= 0) {
        fprintf(stderr, "FAIL: returning atomic without TH_ATOMIC_RETURN should fail\n");
        return 1;
    }
    if (kiln_asm_encode_isa(KILN_ISA_GFX12, "global_atomic_add_u32 v[8:9], v12, off th:TH_ATOMIC_RETURN", tmpw) >= 0) {
        fprintf(stderr, "FAIL: non-returning atomic with TH_ATOMIC_RETURN should fail\n");
        return 1;
    }
    if (kiln_asm_encode_isa(KILN_ISA_GFX12, "s_mov_b32 s106, 0", tmpw) >= 0) {
        fprintf(stderr, "FAIL: s106 should be rejected on GFX12\n");
        return 1;
    }
    if (kiln_asm_encode_isa(KILN_ISA_GFX12, "v_mov_b32_e32 v0, v3.h", tmpw) >= 0) {
        fprintf(stderr, "FAIL: unsupported true16 half-register suffix should be rejected\n");
        return 1;
    }
    if (kiln_asm_encode_isa(KILN_ISA_GFX12, "s_mov_b32 s0, 0x1FFFFFFFF", tmpw) >= 0) {
        fprintf(stderr, "FAIL: >32-bit literal should be rejected\n");
        return 1;
    }
    if (kiln_asm_encode_isa(KILN_ISA_GFX12, "v_lshlrev_b32_e64 v0, v1, v2 clamp", tmpw) >= 0) {
        fprintf(stderr, "FAIL: illegal VOP3 clamp modifier should be rejected\n");
        return 1;
    }
    if (kiln_asm_encode_isa(KILN_ISA_GFX12, "s_wait_loadcnt 100", tmpw) >= 0) {
        fprintf(stderr, "FAIL: out-of-range s_wait_loadcnt should be rejected\n");
        return 1;
    }
    if (kiln_asm_encode_isa(KILN_ISA_GFX12, "s_wait_kmcnt 32", tmpw) >= 0) {
        fprintf(stderr, "FAIL: out-of-range s_wait_kmcnt should be rejected\n");
        return 1;
    }

    printf("PASS: %zu/%zu GFX1201 encodings match llvm-mc byte-for-byte + branch + codeobj OK\n",
           count, count);
    return 0;
}
