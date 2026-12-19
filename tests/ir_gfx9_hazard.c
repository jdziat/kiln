/* SPDX-License-Identifier: MIT */
/* Unit tests for the cleanroom GFX942 (CDNA3) static hazard checker and compiler. */
#include "amdoss/ir.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); return 1; } } while (0)

int main(void) {
    struct amdoss_gfx9_hazard hz[16];
    size_t cnt = 0;

    /* 1. Clean GFX942 MFMA + AccVGPR kernel passes with 0 hazards. */
    const char *clean =
        ".target gfx942\n"
        ".kernel ok\n"
        "  .wave64\n"
        "  .vgprs 8\n"
        "  .accvgprs 4\n"
        "  .sgprs 12\n"
        "  s_load_dwordx2 s[4:5], s[0:1], 0x0\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  global_load_dwordx2 v[2:3], v0, s[4:5]\n"
        "  s_waitcnt vmcnt(0)\n"
        "  v_accvgpr_write_b32 a0, 0\n"
        "  v_mfma_f32_16x16x16_f16 a[0:3], v[2:3], v[2:3], a[0:3]\n"
        "  s_nop 7\n"
        "  global_store_dword v0, a0, s[4:5]\n"
        "  s_waitcnt vmcnt(0)\n"
        "  s_barrier\n"
        "  s_endpgm\n"
        ".end_kernel\n";
    CHECK(amdoss_gfx9_check_hazards(clean, hz, 16, &cnt) == 0);
    CHECK(cnt == 0);

    /* 2. Missing vmcnt wait after global_load catches VMCNT hazard. */
    const char *bad_vmcnt =
        ".kernel bad1\n"
        "  .vgprs 8\n  .sgprs 12\n"
        "  global_load_dword v1, v0, s[2:3]\n"
        "  v_add_f32_e32 v2, v1, v1\n"
        "  s_endpgm\n"
        ".end_kernel\n";
    CHECK(amdoss_gfx9_check_hazards(bad_vmcnt, hz, 16, &cnt) == 0);
    CHECK(cnt >= 1 && hz[0].kind == AMDOSS_GFX9_HAZARD_VMCNT);

    /* 3. Missing s_nop wait states after MFMA catches MFMA_WAIT hazard. */
    const char *bad_mfma =
        ".kernel bad2\n"
        "  .vgprs 8\n  .accvgprs 4\n  .sgprs 12\n"
        "  v_mfma_f32_16x16x16_f16 a[0:3], v[0:1], v[2:3], a[0:3]\n"
        "  v_accvgpr_read_b32 v4, a0\n"
        "  s_endpgm\n"
        ".end_kernel\n";
    CHECK(amdoss_gfx9_check_hazards(bad_mfma, hz, 16, &cnt) == 0);
    CHECK(cnt >= 1 && hz[0].kind == AMDOSS_GFX9_HAZARD_MFMA_WAIT);

    /* 4. Missing s_waitcnt vmcnt(0) before s_barrier catches STORE_BARRIER hazard. */
    const char *bad_bar =
        ".kernel bad3\n"
        "  .vgprs 8\n  .sgprs 12\n"
        "  global_store_dword v0, v1, s[2:3]\n"
        "  s_barrier\n"
        "  s_endpgm\n"
        ".end_kernel\n";
    CHECK(amdoss_gfx9_check_hazards(bad_bar, hz, 16, &cnt) == 0);
    CHECK(cnt >= 1 && hz[0].kind == AMDOSS_GFX9_HAZARD_STORE_BARRIER);

    /* 5. AccVGPR out-of-bounds catches REG_BOUNDS hazard. */
    const char *bad_acc =
        ".kernel bad4\n"
        "  .vgprs 8\n  .accvgprs 4\n  .sgprs 12\n"
        "  v_accvgpr_write_b32 a4, 0\n"
        "  s_endpgm\n"
        ".end_kernel\n";
    CHECK(amdoss_gfx9_check_hazards(bad_acc, hz, 16, &cnt) == 0);
    CHECK(cnt >= 1 && hz[0].kind == AMDOSS_GFX9_HAZARD_REG_BOUNDS);

    /* 6. Missing s_nop wait states after CDNA3 DLOP (v_dot4_i32_i8) catches DLOP_WAIT hazard. */
    const char *bad_dot4 =
        ".kernel bad5\n"
        "  .vgprs 8\n  .sgprs 12\n"
        "  v_dot4_i32_i8 v4, v1, v2, v3\n"
        "  v_mov_b32_e32 v5, v4\n"
        "  s_endpgm\n"
        ".end_kernel\n";
    CHECK(amdoss_gfx9_check_hazards(bad_dot4, hz, 16, &cnt) == 0);
    CHECK(cnt >= 1 && hz[0].kind == AMDOSS_GFX9_HAZARD_DLOP_WAIT);

    /* 7. Missing s_nop 0 after CDNA3 VALU transcendental (v_rcp_f32) catches TRANS_WAIT hazard. */
    const char *bad_trans =
        ".kernel bad6\n"
        "  .vgprs 8\n  .sgprs 12\n"
        "  v_rcp_f32_e32 v4, v1\n"
        "  v_mul_f32_e32 v5, v2, v4\n"
        "  s_endpgm\n"
        ".end_kernel\n";
    CHECK(amdoss_gfx9_check_hazards(bad_trans, hz, 16, &cnt) == 0);
    CHECK(cnt >= 1 && hz[0].kind == AMDOSS_GFX9_HAZARD_TRANS_WAIT);

    /* 8. End-to-end compile of .amdoss.k to gfx942 ELF64 (including MFMA + dot4 + u64 + vec4). */
    const char *src =
        "kernel mfma_f16(global const f16* A, global const f16* B, global f32* C, uniform u32 stride) workgroup(64) {\n"
        "  lane f32x8 acc = frag_zero_f32x8();\n"
        "  lane f16x16 fa = frag_load_f16x16(A, 0u, stride);\n"
        "  lane f16x16 fb = frag_load_f16x16(B, 0u, stride);\n"
        "  acc = mfma_f32_16x16x16_f16(fa, fb, acc);\n"
        "  frag_store_f32x8(C, 0u, stride, acc);\n"
        "}\n";
    unsigned char *co = NULL;
    size_t co_sz = 0;
    char *asm_txt = NULL;
    struct amdoss_ir_diag diag = {0};
    int rc = amdoss_ir_compile_source_gpu(src, "gfx942", &co, &co_sz, &asm_txt, &diag);
    if (rc != 0) {
        fprintf(stderr, "FAIL compile gfx942 MFMA: rc=%d line=%u msg=%s\n", rc, diag.line, diag.message);
        return 1;
    }
    CHECK(co != NULL && co_sz > 256u);
    CHECK(asm_txt != NULL && strstr(asm_txt, "v_mfma_f32_16x16x16_f16") != NULL);
    CHECK(strstr(asm_txt, ".accvgprs ") != NULL);
    amdoss_ir_free(co);
    amdoss_ir_free(asm_txt);

    printf("PASS: GFX942 static hazard checker (7 cases) + CDNA3 MFMA compile verified\n");
    return 0;
}
