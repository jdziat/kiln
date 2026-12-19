#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generate tests/asm_gfx9_corpus.h: byte-exact gfx942 verification corpus from llvm-mc."""
import os
import sys

sys.path.insert(0, os.path.dirname(__file__))
import gfx9_mc

CORPUS = [
    # SOPP & GFX9 waitcnt (including 6-bit split vmcnt!)
    "s_nop 0", "s_nop 1", "s_nop 7", "s_endpgm", "s_barrier",
    "s_branch 4", "s_cbranch_scc0 4", "s_cbranch_scc1 4",
    "s_cbranch_vccz 4", "s_cbranch_vccnz 4",
    "s_cbranch_execz 4", "s_cbranch_execnz 4",
    "s_waitcnt vmcnt(0)", "s_waitcnt lgkmcnt(0)",
    "s_waitcnt vmcnt(0) lgkmcnt(0)", "s_waitcnt vmcnt(1) lgkmcnt(2)",
    "s_waitcnt vmcnt(17) expcnt(3) lgkmcnt(5)",
    "s_waitcnt 0",
    # SOP1 / SOP2 / SOPK / SOPC & GFX9 special SGPRs
    "s_mov_b32 s0, s1", "s_mov_b32 s0, 0", "s_mov_b32 s0, -1",
    "s_mov_b32 s0, 0x12345678", "s_mov_b32 s0, m0",
    "s_mov_b32 s0, exec_lo", "s_mov_b32 s0, exec_hi",
    "s_mov_b32 s0, vcc_lo", "s_mov_b32 s0, vcc_hi",
    "s_mov_b64 s[0:1], exec", "s_mov_b64 exec, s[0:1]",
    "s_mov_b64 s[0:1], vcc", "s_mov_b64 vcc, s[0:1]",
    "s_and_saveexec_b64 s[0:1], vcc",
    "s_or_saveexec_b64 s[0:1], s[2:3]",
    "s_andn2_b64 exec, s[0:1], exec",
    "s_and_b64 s[0:1], s[2:3], exec",
    "s_or_b64 exec, exec, s[0:1]",
    "s_xor_b64 s[0:1], s[2:3], s[4:5]",
    "s_add_u32 s0, s1, s2", "s_addc_u32 s0, s1, s2",
    "s_sub_u32 s0, s1, s2", "s_subb_u32 s0, s1, s2",
    "s_add_i32 s0, s1, s2", "s_sub_i32 s0, s1, s2",
    "s_mul_i32 s0, s1, s2", "s_lshl_b32 s0, s1, 4",
    "s_lshr_b32 s0, s1, 2", "s_ashr_i32 s0, s1, 2",
    "s_and_b32 s0, s1, s2", "s_or_b32 s0, s1, s2", "s_xor_b32 s0, s1, s2",
    "s_min_i32 s0, s1, s2", "s_max_i32 s0, s1, s2",
    "s_min_u32 s0, s1, s2", "s_max_u32 s0, s1, s2",
    "s_cselect_b32 s0, s1, s2", "s_cselect_b64 s[0:1], s[2:3], s[4:5]",
    "s_addk_i32 s0, 0x1234", "s_movk_i32 s0, -1", "s_mulk_i32 s0, 0x10",
    "s_cmp_eq_i32 s0, s1", "s_cmp_lg_i32 s0, s1", "s_cmp_lt_i32 s0, s1",
    "s_cmp_le_i32 s0, s1", "s_cmp_gt_i32 s0, s1", "s_cmp_ge_i32 s0, s1",
    "s_cmp_eq_u32 s0, s1", "s_cmp_lg_u32 s0, s1", "s_cmp_lt_u32 s0, s1",
    "s_cmp_le_u32 s0, s1", "s_cmp_gt_u32 s0, s1", "s_cmp_ge_u32 s0, s1",
    "s_cmp_eq_u64 s[0:1], s[2:3]", "s_cmp_lg_u64 s[0:1], s[2:3]",
    # SMEM
    "s_load_dword s3, s[0:1], 0x18",
    "s_load_dwordx2 s[4:5], s[0:1], 0x10",
    "s_load_dwordx4 s[4:7], s[0:1], 0x0",
    "s_load_dwordx8 s[8:15], s[0:1], 0x20",
    "s_load_dwordx2 s[4:5], s[0:1], s2",
    "s_buffer_load_dword s3, s[0:3], 0x4",
    "s_buffer_load_dwordx4 s[4:7], s[0:3], 0x10",
    # VOP1 / VOP2 / VOPC
    "v_mov_b32_e32 v0, v1", "v_mov_b32_e32 v0, s1",
    "v_mov_b32_e32 v0, 0", "v_mov_b32_e32 v0, -1", "v_mov_b32_e32 v0, 0.5",
    "v_mov_b32_e32 v0, 0x3f800000", "v_mov_b32_e32 v0, 0xdeadbeef",
    "v_cvt_f32_i32_e32 v0, v1", "v_cvt_f32_u32_e32 v0, v1",
    "v_cvt_i32_f32_e32 v0, v1", "v_cvt_u32_f32_e32 v0, v1",
    "v_cvt_f16_f32_e32 v0, v1", "v_cvt_f32_f16_e32 v0, v1",
    "v_rcp_f32_e32 v0, v1", "v_rsq_f32_e32 v0, v1", "v_sqrt_f32_e32 v0, v1",
    "v_exp_f32_e32 v0, v1", "v_log_f32_e32 v0, v1",
    "v_floor_f32_e32 v0, v1", "v_ceil_f32_e32 v0, v1", "v_trunc_f32_e32 v0, v1",
    "v_not_b32_e32 v0, v1", "v_readfirstlane_b32 s0, v1",
    "v_add_f32_e32 v0, v1, v2", "v_sub_f32_e32 v0, v1, v2",
    "v_subrev_f32_e32 v0, v1, v2", "v_mul_f32_e32 v0, v1, v2",
    "v_min_f32_e32 v0, v1, v2", "v_max_f32_e32 v0, v1, v2",
    "v_fmac_f32_e32 v0, v1, v2",
    "v_add_u32_e32 v0, v1, v2", "v_sub_u32_e32 v0, v1, v2",
    "v_subrev_u32_e32 v0, v1, v2",
    "v_add_co_u32_e32 v0, vcc, v1, v2",
    "v_addc_co_u32_e32 v0, vcc, v1, v2, vcc",
    "v_and_b32_e32 v0, v1, v2", "v_or_b32_e32 v0, v1, v2", "v_xor_b32_e32 v0, v1, v2",
    "v_lshlrev_b32_e32 v0, 2, v1", "v_lshrrev_b32_e32 v0, 2, v1",
    "v_ashrrev_i32_e32 v0, 2, v1",
    "v_min_i32_e32 v0, v1, v2", "v_max_i32_e32 v0, v1, v2",
    "v_min_u32_e32 v0, v1, v2", "v_max_u32_e32 v0, v1, v2",
    "v_mul_i32_i24_e32 v0, v1, v2", "v_mul_u32_u24_e32 v0, v1, v2",
    "v_cndmask_b32_e32 v0, v1, v2, vcc",
    "v_cmp_lt_u32_e32 vcc, v0, v1", "v_cmp_ge_u32_e32 vcc, v0, v1",
    "v_cmp_eq_u32_e32 vcc, v0, v1", "v_cmp_ne_u32_e32 vcc, v0, v1",
    "v_cmp_lt_i32_e32 vcc, v0, v1", "v_cmp_gt_i32_e32 vcc, v0, v1",
    "v_cmp_lt_f32_e32 vcc, v0, v1", "v_cmp_gt_f32_e32 vcc, v0, v1",
    "v_cmpx_lt_u32_e32 vcc, v0, v1", "v_cmpx_gt_u32_e32 vcc, v0, v1",
    # VOP3 + modifiers + carry + 64-bit
    "v_fma_f32 v0, v1, v2, v3",
    "v_fma_f32 v0, -v1, |v2|, -v3",
    "v_fma_f32 v0, v1, v2, v3 clamp",
    "v_add_f32_e64 v0, -v1, |v2| clamp mul:2",
    "v_mul_f32_e64 v0, |v1|, 0.5 clamp div:2",
    "v_mul_lo_u32 v0, v1, v2", "v_mul_hi_u32 v0, v1, v2", "v_mul_hi_i32 v0, v1, v2",
    "v_add_co_u32_e64 v0, s[0:1], v1, v2",
    "v_addc_co_u32_e64 v0, s[0:1], v1, v2, s[2:3]",
    "v_sub_co_u32_e64 v0, s[0:1], v1, v2",
    "v_subb_co_u32_e64 v0, s[0:1], v1, v2, s[2:3]",
    "v_cndmask_b32_e64 v0, v1, v2, s[0:1]",
    "v_cmp_lt_u32_e64 s[0:1], v0, v1",
    "v_cmp_lt_u64_e64 s[0:1], v[0:1], v[2:3]",
    "v_cmp_eq_u64_e64 s[0:1], v[0:1], v[2:3]",
    "v_cmpx_lt_u32_e64 s[0:1], v0, v1",
    "v_lshlrev_b64 v[0:1], 2, v[0:1]",
    "v_lshrrev_b64 v[0:1], 3, v[2:3]",
    "v_mad_u64_u32 v[0:1], s[0:1], v2, v3, v[4:5]",
    "v_lshl_add_u32 v0, v1, 2, v2",
    "v_bfe_u32 v0, v1, 8, 8", "v_bfe_i32 v0, v1, 8, 8",
    "v_readlane_b32 s0, v1, 2", "v_writelane_b32 v0, s1, 2",
    # VOP3P / DOT / AccVGPR / MFMA (CDNA3!)
    "v_dot2_f32_f16 v0, v1, v2, v3",
    "v_dot2_f32_f16 v0, v1, v2, v3 neg_lo:[1,0,0] clamp",
    "v_dot4_i32_i8 v0, v1, v2, v3",
    "v_dot4_u32_u8 v0, v1, v2, v3",
    "v_pk_fma_f16 v0, v1, v2, v3 op_sel:[1,0,1] op_sel_hi:[0,1,0]",
    "v_pk_add_f16 v0, v1, v2 clamp",
    "v_accvgpr_read_b32 v0, a0",
    "v_accvgpr_read_b32 v7, a15",
    "v_accvgpr_write_b32 a0, v0",
    "v_accvgpr_write_b32 a3, 0",
    "v_accvgpr_mov_b32 a1, a2",
    "v_mfma_f32_16x16x16_f16 a[0:3], v[0:1], v[2:3], a[0:3]",
    "v_mfma_f32_16x16x16_f16 v[4:7], v[0:1], v[2:3], v[4:7]",
    "v_mfma_f32_16x16x16bf16_1k a[0:3], v[0:1], v[2:3], a[0:3]",
    "v_mfma_f32_16x16x16bf16_1k v[4:7], v[0:1], v[2:3], v[4:7]",
    "v_mfma_f32_32x32x8_f16 a[0:15], v[0:1], v[2:3], a[0:15]",
    "v_mfma_i32_16x16x32_i8 a[0:3], v[0:1], v[2:3], a[0:3]",
    "v_mfma_f32_16x16x4_f32 a[0:3], v0, v1, a[0:3]",
    # GLOBAL / SCRATCH / FLAT (including AccVGPR loads/stores!)
    "global_load_dword v0, v[2:3], off",
    "global_load_dword v0, v[2:3], off offset:16",
    "global_load_dword v0, v1, s[2:3] offset:16",
    "global_load_dword a0, v[2:3], off",
    "global_load_dwordx2 v[0:1], v[2:3], off",
    "global_load_dwordx4 v[0:3], v[2:3], off",
    "global_load_ubyte v0, v[2:3], off",
    "global_load_sbyte v0, v[2:3], off",
    "global_load_ushort v0, v[2:3], off",
    "global_load_sshort v0, v[2:3], off",
    "global_store_dword v[2:3], v0, off",
    "global_store_dword v[2:3], v0, off offset:16",
    "global_store_dword v1, v0, s[2:3] offset:8",
    "global_store_dword v[2:3], a0, off",
    "global_store_dwordx2 v[2:3], v[0:1], off",
    "global_store_dwordx4 v[2:3], v[4:7], off",
    "global_store_byte v[2:3], v0, off",
    "global_store_short v[2:3], v0, off",
    "global_atomic_add v[2:3], v0, off",
    "global_atomic_add_f32 v[2:3], v0, off",
    "scratch_load_dword v0, v1, off",
    "scratch_load_dword v0, off, s0 offset:16",
    "scratch_load_dwordx2 v[0:1], v2, off",
    "scratch_store_dword v1, v0, off",
    "scratch_store_dword off, v0, s0 offset:16",
    "flat_load_dword v0, v[2:3]",
    "flat_store_dword v[2:3], v0",
    # DS (LDS)
    "ds_read_b32 v0, v1", "ds_read_b32 v0, v1 offset:16",
    "ds_read_b64 v[0:1], v2", "ds_read_b128 v[0:3], v4",
    "ds_read_u8 v0, v1", "ds_read_u16 v0, v1",
    "ds_write_b32 v1, v0", "ds_write_b32 v1, v0 offset:16",
    "ds_write_b64 v2, v[0:1]", "ds_write_b128 v4, v[0:3]",
    "ds_write_b8 v1, v0", "ds_write_b16 v1, v0",
    "ds_bpermute_b32 v0, v1, v2",
    "ds_permute_b32 v0, v1, v2",
    "ds_add_u32 v1, v0",
    # DPP (GFX9 wave64 reduction primitives!)
    "v_mov_b32_dpp v0, v1 quad_perm:[1,0,3,2] row_mask:0xf bank_mask:0xf",
    "v_add_f32_dpp v0, v1, v2 row_shr:1 row_mask:0xf bank_mask:0xf",
    "v_add_f32_dpp v0, v1, v2 row_shr:2 row_mask:0xf bank_mask:0xf",
    "v_add_f32_dpp v0, v1, v2 row_shr:4 row_mask:0xf bank_mask:0xf",
    "v_add_f32_dpp v0, v1, v2 row_shr:8 row_mask:0xf bank_mask:0xf",
    "v_add_f32_dpp v0, v1, v2 row_bcast:15 row_mask:0xa bank_mask:0xf",
    "v_add_f32_dpp v0, v1, v2 row_bcast:31 row_mask:0xc bank_mask:0xf",
    "v_max_f32_dpp v0, v1, v2 row_bcast:15 row_mask:0xa bank_mask:0xf",
    "v_max_f32_dpp v0, v1, v2 row_bcast:31 row_mask:0xc bank_mask:0xf",
]


def main():
    encs = gfx9_mc.enc_many(CORPUS)
    print("/* SPDX-License-Identifier: MIT */")
    print("/* Generated from llvm-mc for gfx942 by tools/asm/gen_gfx9_corpus.py. */")
    print("#ifndef AMDOSS_ASM_GFX9_CORPUS_H")
    print("#define AMDOSS_ASM_GFX9_CORPUS_H")
    print("struct asm_gfx9_case { const char *text; uint32_t words[3]; int nwords; };")
    print("static const struct asm_gfx9_case asm_gfx9_corpus[] = {")
    for text, ws in zip(CORPUS, encs):
        padded = ws + [0] * (3 - len(ws))
        print('    { "%s", { 0x%08Xu, 0x%08Xu, 0x%08Xu }, %d },' % (
            text.replace('"', '\\"'), padded[0], padded[1], padded[2], len(ws)))
    print("};")
    print("#endif")


if __name__ == "__main__":
    main()
