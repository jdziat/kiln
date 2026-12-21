#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generate src/asm_gfx12_tables.h from llvm-mc for gfx1201."""
import os
import sys

sys.path.insert(0, os.path.dirname(__file__))
import gfx12_mc
import sweep_gfx12

# Aliases and extra forms accepted by llvm-mc -mcpu=gfx1201 (including
# GFX11-compatible aliases so shared kernels and tests work seamlessly).
EXTRA = {
    "sop1": [
        "s_ff1_i32_b32 s0, s1", "s_ff1_i32_b64 s0, s[2:3]",
        "s_flbit_i32_b32 s0, s1", "s_flbit_i32_b64 s0, s[2:3]",
        "s_andn2_saveexec_b32 s0, s1", "s_andn2_saveexec_b64 s[0:1], s[2:3]",
        "s_orn2_saveexec_b32 s0, s1", "s_orn2_saveexec_b64 s[0:1], s[2:3]",
        "s_barrier_signal -1", "s_barrier_signal_isfirst -1",
        "s_getpc_b64 s[0:1]", "s_setpc_b64 s[0:1]", "s_swappc_b64 s[0:1], s[2:3]",
    ],
    "sop2": [
        "s_add_u32 s0, s1, s2", "s_sub_u32 s0, s1, s2",
        "s_add_i32 s0, s1, s2", "s_sub_i32 s0, s1, s2",
        "s_addc_u32 s0, s1, s2", "s_subb_u32 s0, s1, s2",
        "s_add_co_u32 s0, s1, s2", "s_sub_co_u32 s0, s1, s2",
        "s_add_co_i32 s0, s1, s2", "s_sub_co_i32 s0, s1, s2",
        "s_add_co_ci_u32 s0, s1, s2", "s_sub_co_ci_u32 s0, s1, s2",
        "s_andn2_b32 s0, s1, s2", "s_andn2_b64 s[0:1], s[2:3], s[4:5]",
        "s_orn2_b32 s0, s1, s2", "s_orn2_b64 s[0:1], s[2:3], s[4:5]",
        "s_and_not1_b32 s0, s1, s2", "s_and_not1_b64 s[0:1], s[2:3], s[4:5]",
        "s_or_not1_b32 s0, s1, s2", "s_or_not1_b64 s[0:1], s[2:3], s[4:5]",
    ],
    "vop1": [
        "v_nop",
        "v_ff1_i32_b32_e32 v0, v1",
    ],
    "vop2": [
        "v_fmaak_f32 v0, v1, v2, 0x3f800000",
        "v_fmamk_f32 v0, v1, 0x40000000, v2",
        "v_fmaak_f16 v0, v1, v2, 0x3c00",
        "v_fmamk_f16 v0, v1, 0x4000, v2",
        "v_max_f32_e32 v0, v1, v2", "v_min_f32_e32 v0, v1, v2",
        "v_max_num_f32_e32 v0, v1, v2", "v_min_num_f32_e32 v0, v1, v2",
        "v_cvt_pkrtz_f16_f32_e32 v0, v1, v2",
        "v_cvt_pk_rtz_f16_f32_e32 v0, v1, v2",
        "v_add_co_ci_u32_e32 v0, vcc_lo, v1, v2, vcc_lo",
        "v_sub_co_ci_u32_e32 v0, vcc_lo, v1, v2, vcc_lo",
        "v_subrev_co_ci_u32_e32 v0, vcc_lo, v1, v2, vcc_lo",
        "v_cndmask_b32_e32 v0, v1, v2, vcc_lo",
    ],
    "vop3": [
        "v_max_f32_e64 v0, v1, v2", "v_min_f32_e64 v0, v1, v2",
        "v_max_num_f32_e64 v0, v1, v2", "v_min_num_f32_e64 v0, v1, v2",
        "v_cvt_pkrtz_f16_f32_e64 v0, v1, v2",
        "v_cvt_pk_rtz_f16_f32_e64 v0, v1, v2",
        "v_add_co_u32 v0, s0, v1, v2", "v_sub_co_u32 v0, s0, v1, v2",
        "v_subrev_co_u32 v0, s0, v1, v2",
        "v_add_co_ci_u32_e64 v0, s0, v1, v2, s1",
        "v_sub_co_ci_u32_e64 v0, s0, v1, v2, s1",
        "v_subrev_co_ci_u32_e64 v0, s0, v1, v2, s1",
        "v_cndmask_b32_e64 v0, v1, v2, s0",
        "v_lshlrev_b64_e64 v[0:1], 2, v[2:3]",
        "v_lshrrev_b64_e64 v[0:1], 2, v[2:3]",
        "v_ashrrev_i64_e64 v[0:1], 2, v[2:3]",
        "v_readlane_b32 s0, v1, 2", "v_writelane_b32 v0, s1, 2",
        "v_permlane16_b32 v0, v1, s0, s1", "v_permlanex16_b32 v0, v1, s0, s1",
        "v_mad_u64_u32 v[0:1], s0, v2, v3, v[4:5]",
        "v_mad_i64_i32 v[0:1], s0, v2, v3, v[4:5]",
    ],
    "vop3p": [
        "v_dot2_f32_f16 v0, v1, v2, v3",
        "v_dot2_f32_bf16 v0, v1, v2, v3",
        "v_dot4_i32_iu8 v0, v1, v2, v3",
        "v_dot4_u32_u8 v0, v1, v2, v3",
        "v_wmma_f32_16x16x16_f16 v[0:7], v[8:11], v[12:15], v[0:7]",
        "v_wmma_f32_16x16x16_bf16 v[0:7], v[8:11], v[12:15], v[0:7]",
        "v_wmma_f16_16x16x16_f16 v[0:3], v[8:11], v[12:15], v[0:3]",
        "v_wmma_bf16_16x16x16_bf16 v[0:3], v[8:11], v[12:15], v[0:3]",
        "v_wmma_i32_16x16x16_iu8 v[0:7], v[8:9], v[10:11], v[0:7]",
        "v_wmma_i32_16x16x16_iu4 v[0:7], v8, v9, v[0:7]",
        "v_wmma_f32_16x16x16_fp8_fp8 v[0:7], v[8:9], v[10:11], v[0:7]",
        "v_wmma_f32_16x16x16_fp8_bf8 v[0:7], v[8:9], v[10:11], v[0:7]",
        "v_wmma_f32_16x16x16_bf8_fp8 v[0:7], v[8:9], v[10:11], v[0:7]",
        "v_wmma_f32_16x16x16_bf8_bf8 v[0:7], v[8:9], v[10:11], v[0:7]",
        "v_wmma_i32_16x16x32_iu4 v[0:7], v[8:9], v[10:11], v[0:7]",
    ],
}


def main():
    print("/* SPDX-License-Identifier: MIT */")
    print("/* Generated from llvm-mc for gfx1201 by tools/asm/gen_gfx12_tables.py. */")
    print("#ifndef KILN_ASM_GFX12_TABLES_H")
    print("#define KILN_ASM_GFX12_TABLES_H")
    swept = {}
    for family, mnem, op, _text, _words in sweep_gfx12.sweep():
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
            encoded = gfx12_mc.enc_batch(extra)
            for c, ws in encoded.items():
                mn = c.split()[0]
                if sweep_gfx12.family_of(ws[0]) != form:
                    continue
                op = sweep_gfx12.opcode(form, ws[0])
                if mn in seen and seen[mn] != op:
                    raise SystemExit("%s: opcode mismatch 0x%X vs 0x%X" % (mn, seen[mn], op))
                seen[mn] = op
        name = "gfx12_%s_defs" % form
        print("static const struct name_op %s[] = {" % name)
        for mn in sorted(seen):
            print('    { "%s", 0x%X },' % (mn, seen[mn]))
        print("};")
        print()
    print("#endif")


if __name__ == "__main__":
    main()
