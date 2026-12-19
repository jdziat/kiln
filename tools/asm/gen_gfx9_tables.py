#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generate src/asm_gfx9_tables.h from llvm-mc for gfx942."""
import os
import sys

sys.path.insert(0, os.path.dirname(__file__))
import gfx9_mc
import sweep_gfx9

# Extra hand-listed GFX942 probes to catch aliases/compare forms/MFMA forms.
EXTRA = {
    "sop1": [
        "s_mov_b32 s0, s1", "s_mov_b64 s[0:1], s[2:3]",
        "s_and_saveexec_b64 s[0:1], s[2:3]", "s_or_saveexec_b64 s[0:1], s[2:3]",
        "s_xor_saveexec_b64 s[0:1], s[2:3]", "s_andn2_saveexec_b64 s[0:1], s[2:3]",
        "s_orn2_saveexec_b64 s[0:1], s[2:3]", "s_getpc_b64 s[0:1]", "s_setpc_b64 s[0:1]",
        "s_swappc_b64 s[0:1], s[2:3]",
    ],
    "sop2": [
        "s_add_u32 s0, s1, s2", "s_sub_u32 s0, s1, s2", "s_add_i32 s0, s1, s2",
        "s_sub_i32 s0, s1, s2", "s_addc_u32 s0, s1, s2", "s_subb_u32 s0, s1, s2",
        "s_and_b32 s0, s1, s2", "s_and_b64 s[0:1], s[2:3], s[4:5]",
        "s_or_b32 s0, s1, s2", "s_or_b64 s[0:1], s[2:3], s[4:5]",
        "s_xor_b32 s0, s1, s2", "s_xor_b64 s[0:1], s[2:3], s[4:5]",
        "s_andn2_b32 s0, s1, s2", "s_andn2_b64 s[0:1], s[2:3], s[4:5]",
        "s_orn2_b32 s0, s1, s2", "s_orn2_b64 s[0:1], s[2:3], s[4:5]",
        "s_lshl_b32 s0, s1, s2", "s_lshl_b64 s[0:1], s[2:3], s4",
        "s_lshr_b32 s0, s1, s2", "s_lshr_b64 s[0:1], s[2:3], s4",
        "s_ashr_i32 s0, s1, s2", "s_ashr_i64 s[0:1], s[2:3], s4",
        "s_mul_i32 s0, s1, s2", "s_mul_hi_u32 s0, s1, s2", "s_mul_hi_i32 s0, s1, s2",
        "s_min_i32 s0, s1, s2", "s_min_u32 s0, s1, s2",
        "s_max_i32 s0, s1, s2", "s_max_u32 s0, s1, s2",
        "s_cselect_b32 s0, s1, s2", "s_cselect_b64 s[0:1], s[2:3], s[4:5]",
        "s_lshl1_add_u32 s0, s1, s2", "s_lshl2_add_u32 s0, s1, s2",
        "s_lshl3_add_u32 s0, s1, s2", "s_lshl4_add_u32 s0, s1, s2",
    ],
    "sopc": [
        "s_cmp_eq_u64 s[0:1], s[2:3]", "s_cmp_lg_u64 s[0:1], s[2:3]",
    ],
    "vop3": [
        "v_cmp_lt_u32_e64 s[0:1], v0, v1", "v_cmp_le_u32_e64 s[0:1], v0, v1",
        "v_cmp_gt_u32_e64 s[0:1], v0, v1", "v_cmp_ge_u32_e64 s[0:1], v0, v1",
        "v_cmp_eq_u32_e64 s[0:1], v0, v1", "v_cmp_ne_u32_e64 s[0:1], v0, v1",
        "v_cmp_lt_i32_e64 s[0:1], v0, v1", "v_cmp_le_i32_e64 s[0:1], v0, v1",
        "v_cmp_gt_i32_e64 s[0:1], v0, v1", "v_cmp_ge_i32_e64 s[0:1], v0, v1",
        "v_cmp_eq_i32_e64 s[0:1], v0, v1", "v_cmp_ne_i32_e64 s[0:1], v0, v1",
        "v_cmp_lt_u64_e64 s[0:1], v[0:1], v[2:3]", "v_cmp_le_u64_e64 s[0:1], v[0:1], v[2:3]",
        "v_cmp_gt_u64_e64 s[0:1], v[0:1], v[2:3]", "v_cmp_ge_u64_e64 s[0:1], v[0:1], v[2:3]",
        "v_cmp_eq_u64_e64 s[0:1], v[0:1], v[2:3]", "v_cmp_ne_u64_e64 s[0:1], v[0:1], v[2:3]",
        "v_cmp_lt_f32_e64 s[0:1], v0, v1", "v_cmp_le_f32_e64 s[0:1], v0, v1",
        "v_cmp_gt_f32_e64 s[0:1], v0, v1", "v_cmp_ge_f32_e64 s[0:1], v0, v1",
        "v_cmp_eq_f32_e64 s[0:1], v0, v1", "v_cmp_neq_f32_e64 s[0:1], v0, v1",
        "v_cmp_lg_f32_e64 s[0:1], v0, v1", "v_cmp_o_f32_e64 s[0:1], v0, v1",
        "v_cmp_u_f32_e64 s[0:1], v0, v1",
        "v_add_co_u32_e64 v0, s[0:1], v1, v2", "v_sub_co_u32_e64 v0, s[0:1], v1, v2",
        "v_subrev_co_u32_e64 v0, s[0:1], v1, v2",
        "v_addc_co_u32_e64 v0, s[0:1], v1, v2, s[2:3]",
        "v_subb_co_u32_e64 v0, s[0:1], v1, v2, s[2:3]",
        "v_subbrev_co_u32_e64 v0, s[0:1], v1, v2, s[2:3]",
        "v_add_u32_e64 v0, v1, v2", "v_sub_u32_e64 v0, v1, v2",
        "v_cndmask_b32_e64 v0, v1, v2, s[0:1]",
        "v_lshlrev_b64 v[0:1], 2, v[0:1]", "v_lshrrev_b64 v[0:1], 2, v[0:1]",
        "v_ashrrev_i64 v[0:1], 2, v[0:1]",
        "v_mad_u64_u32 v[0:1], s[0:1], v2, v3, v[4:5]",
        "v_mad_i64_i32 v[0:1], s[0:1], v2, v3, v[4:5]",
        "v_readlane_b32 s0, v1, 2", "v_writelane_b32 v0, s1, 2",
        "v_lshl_add_u32 v0, v1, 2, v2", "v_lshl_or_b32 v0, v1, 2, v2",
        "v_and_or_b32 v0, v1, v2, v3", "v_add3_u32 v0, v1, v2, v3",
        "v_fma_f32 v0, v1, v2, v3", "v_mad_f32 v0, v1, v2, v3",
        "v_mul_lo_u32 v0, v1, v2", "v_mul_hi_u32 v0, v1, v2", "v_mul_hi_i32 v0, v1, v2",
        "v_bfe_u32 v0, v1, v2, v3", "v_bfe_i32 v0, v1, v2, v3",
        "v_bfi_b32 v0, v1, v2, v3", "v_perm_b32 v0, v1, v2, v3",
        "v_med3_f32 v0, v1, v2, v3", "v_max3_f32 v0, v1, v2, v3", "v_min3_f32 v0, v1, v2, v3",
    ],
    "vop3p": [
        "v_dot2_f32_f16 v0, v1, v2, v3",
        "v_dot4_i32_i8 v0, v1, v2, v3",
        "v_dot4_u32_u8 v0, v1, v2, v3",
        "v_dot8_i32_i4 v0, v1, v2, v3",
        "v_dot8_u32_u4 v0, v1, v2, v3",
        "v_pk_fma_f16 v0, v1, v2, v3",
        "v_pk_add_f16 v0, v1, v2",
        "v_pk_mul_f16 v0, v1, v2",
        "v_accvgpr_read_b32 v0, a0",
        "v_accvgpr_write_b32 a0, v0",
        "v_mfma_f32_16x16x16_f16 a[0:3], v[0:1], v[2:3], a[0:3]",
        "v_mfma_f32_16x16x16bf16_1k a[0:3], v[0:1], v[2:3], a[0:3]",
        "v_mfma_f32_32x32x8_f16 a[0:15], v[0:1], v[2:3], a[0:15]",
        "v_mfma_f32_32x32x8bf16_1k a[0:15], v[0:1], v[2:3], a[0:15]",
        "v_mfma_i32_16x16x32_i8 a[0:3], v[0:1], v[2:3], a[0:3]",
        "v_mfma_i32_32x32x16_i8 a[0:15], v[0:1], v[2:3], a[0:15]",
        "v_mfma_f32_16x16x4_f32 a[0:3], v0, v1, a[0:3]",
        "v_mfma_f32_32x32x2_f32 a[0:15], v0, v1, a[0:15]",
        "v_mfma_f64_16x16x4_f64 a[0:7], v[0:1], v[2:3], a[0:7]",
        "v_mfma_f32_16x16x32_fp8_fp8 a[0:3], v[0:1], v[2:3], a[0:3]",
        "v_mfma_f32_16x16x32_bf8_bf8 a[0:3], v[0:1], v[2:3], a[0:3]",
    ],
}


def main():
    print("/* SPDX-License-Identifier: MIT */")
    print("/* Generated from llvm-mc for gfx942 by tools/asm/gen_gfx9_tables.py. */")
    print("#ifndef AMDOSS_ASM_GFX9_TABLES_H")
    print("#define AMDOSS_ASM_GFX9_TABLES_H")
    swept = {}
    for family, mnem, op, _text, _words in sweep_gfx9.sweep():
        if family in ("sopk", "sopp"):
            continue
        if mnem.startswith("v_cmpx_"):
            continue
        swept.setdefault(family, {})[mnem] = op

    forms = ["sop1", "sop2", "sopc", "vop1", "vop2", "vopc", "vop3", "vop3p"]
    for form in forms:
        seen = dict(swept.get(form, {}))
        extra = EXTRA.get(form, [])
        if extra:
            encoded = gfx9_mc.enc_batch(extra)
            for c, ws in encoded.items():
                mn = c.split()[0]
                if sweep_gfx9.family_of(ws[0]) != form:
                    continue
                op = sweep_gfx9.opcode(form, ws[0])
                if mn in seen and seen[mn] != op:
                    raise SystemExit("%s: opcode mismatch 0x%X vs 0x%X" % (mn, seen[mn], op))
                seen[mn] = op
        name = "gfx9_%s_defs" % form
        print("static const struct name_op %s[] = {" % name)
        for mn in sorted(seen):
            print('    { "%s", 0x%X },' % (mn, seen[mn]))
        print("};")
        print()
    print("#endif")


if __name__ == "__main__":
    main()
