/* SPDX-License-Identifier: MIT */
/* Offline tests for the standalone GFX11 static hazard checker. */
#include "amdoss/ir.h"

#include <stdio.h>
#include <string.h>

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL (%s:%d): %s\n", __FILE__, __LINE__, (msg)); \
        return 1; \
    } \
} while (0)

static int expect_hazard(const char *asm_src, enum amdoss_gfx11_hazard_kind kind, const char *label) {
    struct amdoss_gfx11_hazard hz[8];
    size_t count = 0u;
    int rc = amdoss_gfx11_check_hazards(asm_src, hz, 8u, &count);
    CHECK(rc == 0, label);
    CHECK(count > 0u, label);
    int found = 0;
    for (size_t i = 0; i < count && i < 8u; ++i) {
        if (hz[i].kind == kind) found = 1;
    }
    CHECK(found, label);
    return 0;
}

int main(void) {
    /* 1. Missing vmcnt wait after global_load */
    const char *h_vmcnt =
        ".target gfx1151\n"
        ".kernel k\n"
        ".vgprs 8\n.sgprs 8\n.body\n"
        "  global_load_b32 v2, v[0:1], off\n"
        "  v_add_f32_e32 v3, v2, v2\n"
        "  s_endpgm\n";
    if (expect_hazard(h_vmcnt, AMDOSS_GFX11_HAZARD_VMCNT, "detect vmcnt hazard")) return 1;

    /* 2. Missing lgkmcnt wait after s_load / ds_load */
    const char *h_lgkm =
        ".target gfx1151\n"
        ".kernel k\n"
        ".vgprs 8\n.sgprs 8\n.body\n"
        "  s_load_b64 s[2:3], s[0:1], 0\n"
        "  s_add_u32 s4, s2, 1\n"
        "  s_endpgm\n";
    if (expect_hazard(h_lgkm, AMDOSS_GFX11_HAZARD_LGKMCNT, "detect lgkmcnt hazard")) return 1;

    /* 3. Missing vscnt wait before s_barrier after global_store */
    const char *h_vscnt =
        ".target gfx1151\n"
        ".kernel k\n"
        ".vgprs 8\n.sgprs 8\n.body\n"
        "  global_store_b32 v[0:1], v2, off\n"
        "  s_barrier\n"
        "  s_endpgm\n";
    if (expect_hazard(h_vscnt, AMDOSS_GFX11_HAZARD_VSCNT, "detect vscnt before barrier")) return 1;

    /* 4. Missing depctr_va_sdst after VALU writing SGPR (v_cmp) */
    const char *h_depctr =
        ".target gfx1151\n"
        ".kernel k\n"
        ".vgprs 8\n.sgprs 8\n.body\n"
        "  v_cmp_lt_u32_e64 s4, v0, v1\n"
        "  s_and_saveexec_b32 s5, s4\n"
        "  s_endpgm\n";
    if (expect_hazard(h_depctr, AMDOSS_GFX11_HAZARD_DEPCTR, "detect depctr_va_sdst hazard")) return 1;

    /* 5. Forbidden WMMA operand overlap (vdst overlaps src0) */
    const char *h_wmma =
        ".target gfx1151\n"
        ".kernel k\n"
        ".vgprs 32\n.sgprs 8\n.body\n"
        "  v_wmma_f32_16x16x16_f16 v[0:7], v[4:11], v[16:23], v[0:7]\n"
        "  s_endpgm\n";
    if (expect_hazard(h_wmma, AMDOSS_GFX11_HAZARD_WMMA_OVERLAP, "detect WMMA overlap")) return 1;

    /* 6. VGPR exceeds declared .vgprs count */
    const char *h_reg =
        ".target gfx1151\n"
        ".kernel k\n"
        ".vgprs 4\n.sgprs 8\n.body\n"
        "  v_mov_b32_e32 v7, 0\n"
        "  s_endpgm\n";
    if (expect_hazard(h_reg, AMDOSS_GFX11_HAZARD_REG_BOUNDS, "detect VGPR bounds")) return 1;

    /* 7. Clean kernel with valid vdst==src2 WMMA, vmcnt, lgkmcnt, vscnt, depctr */
    const char *clean =
        ".target gfx1151\n"
        ".kernel k\n"
        ".vgprs 32\n.sgprs 16\n.body\n"
        "  s_load_b64 s[2:3], s[0:1], 0\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_add_u32 s4, s2, 1\n"
        "  global_load_b32 v2, v[0:1], off\n"
        "  s_waitcnt vmcnt(0)\n"
        "  v_add_f32_e32 v3, v2, v2\n"
        "  v_cmp_lt_u32_e64 s6, v0, v1\n"
        "  s_waitcnt_depctr depctr_va_sdst(0)\n"
        "  s_and_saveexec_b32 s7, s6\n"
        "  v_wmma_f32_16x16x16_f16 v[0:7], v[8:15], v[16:23], v[0:7]\n"
        "  global_store_b32 v[0:1], v3, off\n"
        "  s_waitcnt_vscnt null, 0\n"
        "  s_barrier\n"
        "  s_endpgm\n";
    struct amdoss_gfx11_hazard hz[8];
    size_t count = 99u;
    int rc = amdoss_gfx11_check_hazards(clean, hz, 8u, &count);
    CHECK(rc == 0 && count == 0u, "clean kernel must report 0 hazards");

    /* 8. FIFO vmcnt(1): oldest of 2 loads is safe after vmcnt(1), newer load still hazards */
    const char *fifo_ok =
        ".target gfx1151\n"
        ".kernel k\n"
        ".vgprs 16\n.sgprs 8\n.body\n"
        "  global_load_b128 v[4:7], v[0:1], off\n"
        "  global_load_b128 v[8:11], v[0:1], off\n"
        "  s_waitcnt vmcnt(1)\n"
        "  v_dot4_i32_iu8 v12, v4, v5, v6 neg_lo:[1,1,0]\n"
        "  s_waitcnt vmcnt(0)\n"
        "  v_add_nc_u32_e32 v13, v8, v12\n"
        "  s_endpgm\n";
    count = 99u;
    rc = amdoss_gfx11_check_hazards(fifo_ok, hz, 8u, &count);
    CHECK(rc == 0 && count == 0u, "FIFO vmcnt(1) + neg_lo:[1,1,0] must report 0 hazards");

    const char *fifo_bad =
        ".target gfx1151\n"
        ".kernel k\n"
        ".vgprs 16\n.sgprs 8\n.body\n"
        "  global_load_b128 v[4:7], v[0:1], off\n"
        "  global_load_b128 v[8:11], v[0:1], off\n"
        "  s_waitcnt vmcnt(1)\n"
        "  v_add_nc_u32_e32 v13, v8, v4\n"
        "  s_endpgm\n";
    if (expect_hazard(fifo_bad, AMDOSS_GFX11_HAZARD_VMCNT, "FIFO vmcnt(1) must still catch unread newer v8"))
        return 1;

    /* 9. 2-destination carry op (v_add_co_u32 + v_add_co_ci_u32_e64): clean VALU->VALU, catches SALU depctr */
    const char *carry_ok =
        ".target gfx1151\n"
        ".kernel k\n"
        ".vgprs 16\n.sgprs 8\n.body\n"
        "  v_add_co_u32 v2, s4, v0, v1\n"
        "  v_add_co_ci_u32_e64 v3, s4, v5, v6, s4\n"
        "  s_endpgm\n";
    count = 99u;
    rc = amdoss_gfx11_check_hazards(carry_ok, hz, 8u, &count);
    CHECK(rc == 0 && count == 0u, "v_add_co_u32 -> v_add_co_ci_u32_e64 carry must report 0 hazards");

    const char *carry_dep_bad =
        ".target gfx1151\n"
        ".kernel k\n"
        ".vgprs 16\n.sgprs 8\n.body\n"
        "  v_add_co_u32 v2, s4, v0, v1\n"
        "  s_add_u32 s5, s4, 1\n"
        "  s_endpgm\n";
    if (expect_hazard(carry_dep_bad, AMDOSS_GFX11_HAZARD_DEPCTR, "v_add_co_u32 carry read by SALU must catch depctr"))
        return 1;

    /* 10. Hazard on newer load must not mask independent hazard on older load */
    const char *two_haz =
        ".target gfx1151\n"
        ".kernel k\n"
        ".vgprs 16\n.sgprs 8\n.body\n"
        "  global_load_b32 v2, v[0:1], off\n"
        "  global_load_b32 v3, v[0:1], off\n"
        "  v_add_nc_u32_e32 v4, v3, v3\n"
        "  v_add_nc_u32_e32 v5, v2, v4\n"
        "  s_endpgm\n";
    count = 0u;
    rc = amdoss_gfx11_check_hazards(two_haz, hz, 8u, &count);
    CHECK(rc == 0 && count == 2u, "newer VMEM hazard must not mask older load hazard");

    /* 11. Exceeding 64 outstanding VMEM loads without s_waitcnt must report VMCNT hazard */
    char overflow_asm[4096];
    size_t off = (size_t)snprintf(overflow_asm, sizeof(overflow_asm),
                                  ".target gfx1151\n.kernel k\n.vgprs 128\n.sgprs 8\n.body\n");
    for (unsigned i = 0; i < 65u; ++i) {
        off += (size_t)snprintf(overflow_asm + off, sizeof(overflow_asm) - off,
                                "  global_load_b32 v%u, v[0:1], off\n", i + 2u);
    }
    snprintf(overflow_asm + off, sizeof(overflow_asm) - off, "  s_endpgm\n");
    if (expect_hazard(overflow_asm, AMDOSS_GFX11_HAZARD_VMCNT,
                      "65 outstanding VMEM loads must report VMCNT FIFO overflow"))
        return 1;

    /* 12. WAW write to VGPR with pending VMEM or LDS load must report hazard */
    const char *waw_vmem =
        ".target gfx1151\n"
        ".kernel k\n"
        ".vgprs 8\n.sgprs 8\n.body\n"
        "  global_load_b32 v2, v[0:1], off\n"
        "  v_mov_b32_e32 v2, 0\n"
        "  s_endpgm\n";
    if (expect_hazard(waw_vmem, AMDOSS_GFX11_HAZARD_VMCNT, "WAW write to pending VMEM load must catch VMCNT"))
        return 1;

    const char *waw_lds =
        ".target gfx1151\n"
        ".kernel k\n"
        ".vgprs 8\n.sgprs 8\n.body\n"
        "  ds_load_b32 v2, v0\n"
        "  v_mov_b32_e32 v2, 0\n"
        "  s_endpgm\n";
    if (expect_hazard(waw_lds, AMDOSS_GFX11_HAZARD_LGKMCNT, "WAW write to pending LDS load must catch LGKMCNT"))
        return 1;

    /* 13. RAW hazard followed by WAW hazard on the same VGPR must report BOTH hazards */
    const char *raw_then_waw =
        ".target gfx1151\n"
        ".kernel k\n"
        ".vgprs 8\n.sgprs 8\n.body\n"
        "  global_load_b32 v2, v[0:1], off\n"
        "  v_add_nc_u32_e32 v3, v2, v2\n"
        "  v_mov_b32_e32 v2, 0\n"
        "  s_endpgm\n";
    count = 0u;
    rc = amdoss_gfx11_check_hazards(raw_then_waw, hz, 8u, &count);
    CHECK(rc == 0 && count == 2u, "RAW hazard must not suppress subsequent WAW hazard on same VGPR");

    printf("ir-gfx11-hazard: all 16 cases passed\n");
    return 0;
}
