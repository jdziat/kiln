#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Instruction forms whose opcodes populate src/asm_tables.h."""
import sys
import gfx11_mc as derive2

FORMS = {
    "sop1": [
        "s_mov_b32 s0, s1", "s_mov_b64 s[0:1], s[2:3]", "s_cmov_b32 s0, s1",
        "s_not_b32 s0, s1", "s_not_b64 s[0:1], s[2:3]", "s_wqm_b32 s0, s1",
        "s_brev_b32 s0, s1", "s_brev_b64 s[0:1], s[2:3]", "s_ctz_i32_b32 s0, s1",
        "s_clz_i32_u32 s0, s1", "s_ff1_i32_b32 s0, s1", "s_flbit_i32_b32 s0, s1",
        "s_sext_i32_i8 s0, s1", "s_sext_i32_i16 s0, s1", "s_bitset0_b32 s0, s1",
        "s_bitset1_b32 s0, s1", "s_abs_i32 s0, s1", "s_and_saveexec_b32 s0, s1",
        "s_and_saveexec_b64 s[0:1], s[2:3]", "s_or_saveexec_b32 s0, s1",
        "s_or_saveexec_b64 s[0:1], s[2:3]", "s_xor_saveexec_b32 s0, s1",
        "s_xor_saveexec_b64 s[0:1], s[2:3]", "s_and_not1_saveexec_b32 s0, s1",
        "s_and_not1_saveexec_b64 s[0:1], s[2:3]", "s_or_not1_saveexec_b32 s0, s1",
        "s_or_not1_saveexec_b64 s[0:1], s[2:3]", "s_setpc_b64 s[0:1]",
        "s_getpc_b64 s[0:1]", "s_swappc_b64 s[0:1], s[2:3]", "s_rfe_b64 s[0:1]",
    ],
    "sop2": [
        "s_add_i32 s0, s1, s2", "s_addc_u32 s0, s1, s2", "s_sub_i32 s0, s1, s2",
        "s_subb_u32 s0, s1, s2", "s_lshl_b32 s0, s1, s2", "s_lshl_b64 s[0:1], s[2:3], s4",
        "s_lshr_b32 s0, s1, s2", "s_lshr_b64 s[0:1], s[2:3], s4", "s_ashr_i32 s0, s1, s2",
        "s_ashr_i64 s[0:1], s[2:3], s4", "s_bfm_b32 s0, s1, s2", "s_and_b32 s0, s1, s2",
        "s_or_b32 s0, s1, s2", "s_xor_b32 s0, s1, s2", "s_and_not1_b32 s0, s1, s2",
        "s_or_not1_b32 s0, s1, s2", "s_nand_b32 s0, s1, s2", "s_nor_b32 s0, s1, s2",
        "s_xnor_b32 s0, s1, s2", "s_mul_i32 s0, s1, s2", "s_cselect_b32 s0, s1, s2",
        "s_min_i32 s0, s1, s2", "s_min_u32 s0, s1, s2", "s_max_i32 s0, s1, s2",
        "s_max_u32 s0, s1, s2",
        "s_add_u32 s0, s1, s2", "s_sub_u32 s0, s1, s2", "s_mul_hi_u32 s0, s1, s2",
        "s_mul_hi_i32 s0, s1, s2", "s_bfe_u32 s0, s1, s2", "s_bfe_i32 s0, s1, s2",
        "s_bfe_u64 s[0:1], s[2:3], s4", "s_bfe_i64 s[0:1], s[2:3], s4",
        "s_and_b64 s[0:1], s[2:3], s[4:5]", "s_or_b64 s[0:1], s[2:3], s[4:5]",
        "s_xor_b64 s[0:1], s[2:3], s[4:5]", "s_and_not1_b64 s[0:1], s[2:3], s[4:5]",
        "s_or_not1_b64 s[0:1], s[2:3], s[4:5]", "s_nand_b64 s[0:1], s[2:3], s[4:5]",
        "s_nor_b64 s[0:1], s[2:3], s[4:5]", "s_xnor_b64 s[0:1], s[2:3], s[4:5]",
        "s_cselect_b64 s[0:1], s[2:3], s[4:5]", "s_absdiff_i32 s0, s1, s2",
        "s_lshl1_add_u32 s0, s1, s2", "s_lshl2_add_u32 s0, s1, s2",
        "s_lshl3_add_u32 s0, s1, s2", "s_lshl4_add_u32 s0, s1, s2",
        "s_pack_ll_b32_b16 s0, s1, s2", "s_pack_lh_b32_b16 s0, s1, s2",
        "s_pack_hh_b32_b16 s0, s1, s2", "s_pack_hl_b32_b16 s0, s1, s2",
        "s_mul_u64 s[0:1], s[2:3], s[4:5]",
    ],
    "sopc": [
        "s_cmp_eq_i32 s0, s1", "s_cmp_lg_i32 s0, s1", "s_cmp_gt_i32 s0, s1",
        "s_cmp_ge_i32 s0, s1", "s_cmp_lt_i32 s0, s1", "s_cmp_le_i32 s0, s1",
        "s_cmp_eq_u32 s0, s1", "s_cmp_lg_u32 s0, s1", "s_cmp_gt_u32 s0, s1",
        "s_cmp_ge_u32 s0, s1", "s_cmp_lt_u32 s0, s1", "s_cmp_le_u32 s0, s1",
        "s_bitcmp0_b32 s0, s1", "s_bitcmp1_b32 s0, s1", "s_cmp_eq_u64 s[0:1], s[2:3]",
        "s_cmp_lg_u64 s[0:1], s[2:3]",
    ],
    "vop1": [
        "v_mov_b32_e32 v0, v1", "v_nop_e32", "v_readfirstlane_b32_e32 s0, v0",
        "v_swap_b32_e32 v0, v1", "v_cvt_f32_u32_e32 v0, v1", "v_cvt_u32_f32_e32 v0, v1",
        "v_cvt_f32_i32_e32 v0, v1", "v_cvt_i32_f32_e32 v0, v1", "v_rcp_f32_e32 v0, v1",
        "v_sqrt_f32_e32 v0, v1", "v_floor_f32_e32 v0, v1", "v_ceil_f32_e32 v0, v1",
        "v_trunc_f32_e32 v0, v1", "v_rndne_f32_e32 v0, v1", "v_fract_f32_e32 v0, v1",
        "v_exp_f32_e32 v0, v1", "v_log_f32_e32 v0, v1", "v_not_b32_e32 v0, v1",
        "v_cvt_f16_f32_e32 v0, v1", "v_cvt_f32_f16_e32 v0, v1",
        "v_cvt_pkrtz_f16_f32_e32 v0, v1, v2",
        "v_rsq_f32_e32 v0, v1", "v_sin_f32_e32 v0, v1", "v_cos_f32_e32 v0, v1",
        "v_rcp_iflag_f32_e32 v0, v1", "v_cvt_f32_ubyte0_e32 v0, v1",
        "v_cvt_f32_ubyte1_e32 v0, v1", "v_cvt_f32_ubyte2_e32 v0, v1",
        "v_cvt_f32_ubyte3_e32 v0, v1", "v_clz_i32_u32_e32 v0, v1",
        "v_ctz_i32_b32_e32 v0, v1", "v_cls_i32_e32 v0, v1", "v_bfrev_b32_e32 v0, v1",
        "v_frexp_exp_i32_f32_e32 v0, v1", "v_frexp_mant_f32_e32 v0, v1",
        "v_cvt_f16_u16_e32 v0, v1", "v_cvt_f16_i16_e32 v0, v1",
        "v_cvt_u16_f16_e32 v0, v1", "v_cvt_i16_f16_e32 v0, v1",
        "v_rcp_f16_e32 v0, v1", "v_sqrt_f16_e32 v0, v1", "v_rsq_f16_e32 v0, v1",
        "v_exp_f16_e32 v0, v1", "v_log_f16_e32 v0, v1", "v_sin_f16_e32 v0, v1",
        "v_cos_f16_e32 v0, v1", "v_floor_f16_e32 v0, v1", "v_ceil_f16_e32 v0, v1",
        "v_trunc_f16_e32 v0, v1", "v_rndne_f16_e32 v0, v1", "v_fract_f16_e32 v0, v1",
        "v_cvt_floor_i32_f32_e32 v0, v1", "v_cvt_off_f32_i4_e32 v0, v1",
        "v_movrels_b32_e32 v0, v1", "v_pipeflush", "v_mov_b32_e32 v0, v1",
    ],
    "vop2": [
        "v_add_f32_e32 v0, v1, v2", "v_sub_f32_e32 v0, v1, v2", "v_mul_f32_e32 v0, v1, v2",
        "v_min_f32_e32 v0, v1, v2", "v_max_f32_e32 v0, v1, v2", "v_add_f16_e32 v0, v1, v2",
        "v_mul_f16_e32 v0, v1, v2", "v_add_nc_u32_e32 v0, v1, v2", "v_sub_nc_u32_e32 v0, v1, v2",
        "v_subrev_nc_u32_e32 v0, v1, v2", "v_and_b32_e32 v0, v1, v2", "v_or_b32_e32 v0, v1, v2",
        "v_xor_b32_e32 v0, v1, v2", "v_lshlrev_b32_e32 v0, v1, v2", "v_lshrrev_b32_e32 v0, v1, v2",
        "v_ashrrev_i32_e32 v0, v1, v2", "v_min_i32_e32 v0, v1, v2", "v_min_u32_e32 v0, v1, v2",
        "v_max_i32_e32 v0, v1, v2", "v_max_u32_e32 v0, v1, v2", "v_mul_u32_u24_e32 v0, v1, v2",
        "v_mul_i32_i24_e32 v0, v1, v2", "v_mul_hi_u32_u24_e32 v0, v1, v2",
        "v_cndmask_b32_e32 v0, v1, v2, vcc_lo",
        "v_add_co_ci_u32_e32 v0, vcc_lo, v1, v2, vcc_lo",
        "v_sub_co_ci_u32_e32 v0, vcc_lo, v1, v2, vcc_lo",
        "v_subrev_co_ci_u32_e32 v0, vcc_lo, v1, v2, vcc_lo",
        "v_fmac_f32_e32 v0, v1, v2",
        "v_fmamk_f32 v0, v1, 0x40000000, v2", "v_fmaak_f32 v0, v1, v2, 0x40000000",
        "v_ldexp_f32_e32 v0, v1, v2", "v_xnor_b32_e32 v0, v1, v2",
        "v_mul_hi_i32_i24_e32 v0, v1, v2", "v_dot2acc_f32_f16_e32 v0, v1, v2",
        "v_sub_f16_e32 v0, v1, v2", "v_subrev_f16_e32 v0, v1, v2",
        "v_max_f16_e32 v0, v1, v2", "v_min_f16_e32 v0, v1, v2",
        "v_fmac_f16_e32 v0, v1, v2", "v_mul_f16_e32 v0, v1, v2",
        "v_subrev_f32_e32 v0, v1, v2", "v_lshlrev_b16_e32 v0, v1, v2",
        "v_lshrrev_b16_e32 v0, v1, v2", "v_ashrrev_i16_e32 v0, v1, v2",
        "v_add_nc_u16_e32 v0, v1, v2", "v_sub_nc_u16_e32 v0, v1, v2",
        "v_mul_lo_u16_e32 v0, v1, v2", "v_max_u16_e32 v0, v1, v2",
        "v_min_u16_e32 v0, v1, v2", "v_max_i16_e32 v0, v1, v2",
        "v_min_i16_e32 v0, v1, v2",
    ],
    "vopc": [
        "v_cmp_gt_i32_e32 vcc_lo, v0, v1", "v_cmp_gt_u32_e32 vcc_lo, v0, v1",
        "v_cmp_lt_i32_e32 vcc_lo, v0, v1", "v_cmp_lt_u32_e32 vcc_lo, v0, v1",
        "v_cmp_eq_i32_e32 vcc_lo, v0, v1", "v_cmp_eq_u32_e32 vcc_lo, v0, v1",
        "v_cmp_ne_i32_e32 vcc_lo, v0, v1", "v_cmp_ne_u32_e32 vcc_lo, v0, v1",
        "v_cmp_ge_i32_e32 vcc_lo, v0, v1", "v_cmp_ge_u32_e32 vcc_lo, v0, v1",
        "v_cmp_le_i32_e32 vcc_lo, v0, v1", "v_cmp_le_u32_e32 vcc_lo, v0, v1",
        "v_cmpx_gt_i32_e32 vcc_lo, v0, v1", "v_cmpx_gt_u32_e32 vcc_lo, v0, v1",
        "v_cmpx_lt_i32_e32 vcc_lo, v0, v1", "v_cmpx_lt_u32_e32 vcc_lo, v0, v1",
        "v_cmpx_eq_i32_e32 vcc_lo, v0, v1", "v_cmpx_eq_u32_e32 vcc_lo, v0, v1",
        "v_cmpx_ne_i32_e32 vcc_lo, v0, v1", "v_cmpx_ne_u32_e32 vcc_lo, v0, v1",
        "v_cmpx_ge_i32_e32 vcc_lo, v0, v1", "v_cmpx_ge_u32_e32 vcc_lo, v0, v1",
        "v_cmpx_le_i32_e32 vcc_lo, v0, v1", "v_cmpx_le_u32_e32 vcc_lo, v0, v1",
        "v_cmp_gt_f32_e32 vcc_lo, v0, v1", "v_cmp_lt_f32_e32 vcc_lo, v0, v1",
        "v_cmp_eq_f32_e32 vcc_lo, v0, v1", "v_cmp_ge_f32_e32 vcc_lo, v0, v1",
        "v_cmp_le_f32_e32 vcc_lo, v0, v1", "v_cmp_ne_f32_e32 vcc_lo, v0, v1",
        "v_cmp_class_f32_e32 vcc_lo, v0, v1", "v_cmp_u_f32_e32 vcc_lo, v0, v1",
        "v_cmp_o_f32_e32 vcc_lo, v0, v1", "v_cmp_nlt_f32_e32 vcc_lo, v0, v1",
        "v_cmp_ngt_f32_e32 vcc_lo, v0, v1", "v_cmp_nge_f32_e32 vcc_lo, v0, v1",
        "v_cmp_nle_f32_e32 vcc_lo, v0, v1", "v_cmp_neq_f32_e32 vcc_lo, v0, v1",
        "v_cmp_lg_f32_e32 vcc_lo, v0, v1",
        "v_cmp_gt_f16_e32 vcc_lo, v0, v1", "v_cmp_lt_f16_e32 vcc_lo, v0, v1",
        "v_cmp_eq_f16_e32 vcc_lo, v0, v1", "v_cmp_ge_f16_e32 vcc_lo, v0, v1",
        "v_cmp_le_f16_e32 vcc_lo, v0, v1", "v_cmp_neq_f16_e32 vcc_lo, v0, v1",
        "v_cmp_gt_i16_e32 vcc_lo, v0, v1", "v_cmp_gt_u16_e32 vcc_lo, v0, v1",
        "v_cmp_lt_i16_e32 vcc_lo, v0, v1", "v_cmp_lt_u16_e32 vcc_lo, v0, v1",
        "v_cmp_eq_u16_e32 vcc_lo, v0, v1", "v_cmp_ne_u16_e32 vcc_lo, v0, v1",
        "v_cmpx_gt_f32_e32 vcc_lo, v0, v1", "v_cmpx_lt_f32_e32 vcc_lo, v0, v1",
        "v_cmpx_eq_f32_e32 vcc_lo, v0, v1", "v_cmpx_ge_f32_e32 vcc_lo, v0, v1",
        "v_cmpx_le_f32_e32 vcc_lo, v0, v1", "v_cmpx_ne_f32_e32 vcc_lo, v0, v1",
    ],
    "vop3": [
        "v_mov_b32_e64 v0, v1", "v_cndmask_b32_e64 v0, v1, v2, s0",
        "v_and_b32_e64 v0, v1, v2", "v_or_b32_e64 v0, v1, v2", "v_xor_b32_e64 v0, v1, v2",
        "v_add_nc_u32_e64 v0, v1, v2", "v_sub_nc_u32_e64 v0, v1, v2",
        "v_lshlrev_b32_e64 v0, v1, v2", "v_lshrrev_b32_e64 v0, v1, v2",
        "v_ashrrev_i32_e64 v0, v1, v2", "v_lshlrev_b64 v[0:1], v1, v[2:3]",
        "v_lshrrev_b64 v[0:1], v1, v[2:3]", "v_ashrrev_i64 v[0:1], v1, v[2:3]",
        "v_add_co_u32 v0, vcc_lo, v1, v2", "v_add_co_ci_u32_e64 v0, vcc_lo, v1, v2, vcc_lo",
        "v_sub_co_u32 v0, vcc_lo, v1, v2", "v_sub_co_ci_u32_e64 v0, vcc_lo, v1, v2, vcc_lo",
        "v_lshl_add_u32 v0, v1, v2, v3", "v_mad_u64_u32 v[0:1], s0, v1, v2, v[3:4]",
        "v_readlane_b32 s0, v0, 1", "v_writelane_b32 v0, s0, 1", "v_perm_b32 v0, v1, v2, v3",
        "v_mad_i32_i24 v0, v1, v2, v3", "v_mad_u32_u24 v0, v1, v2, v3", "v_bfe_i32 v0, v1, 2, 4",
        "v_bfe_u32 v0, v1, 2, 4", "v_bfi_b32 v0, v1, v2, v3", "v_add_f32_e64 v0, v1, v2",
        "v_mul_f32_e64 v0, v1, v2", "v_sub_f32_e64 v0, v1, v2", "v_fma_f32 v0, v1, v2, v3",
        "v_add3_u32 v0, v1, v2, v3",
        "v_cmp_gt_i32_e64 vcc_lo, v0, v1", "v_cmp_gt_u32_e64 vcc_lo, v0, v1",
        "v_cmp_lt_i32_e64 vcc_lo, v0, v1", "v_cmp_lt_u32_e64 vcc_lo, v0, v1",
        "v_cmp_eq_u32_e64 vcc_lo, v0, v1", "v_cmp_ne_u32_e64 vcc_lo, v0, v1",
        "v_cmp_ge_u32_e64 vcc_lo, v0, v1", "v_cmp_le_u32_e64 vcc_lo, v0, v1",
        "v_cmpx_gt_i32_e64 vcc_lo, v0, v1", "v_cmpx_gt_u32_e64 vcc_lo, v0, v1",
        "v_cmpx_lt_i32_e64 vcc_lo, v0, v1", "v_cmpx_lt_u32_e64 vcc_lo, v0, v1",
        "v_cmpx_eq_u32_e64 vcc_lo, v0, v1", "v_cmpx_ne_u32_e64 vcc_lo, v0, v1",
        "v_cmpx_ge_u32_e64 vcc_lo, v0, v1", "v_cmpx_le_u32_e64 vcc_lo, v0, v1",
        "v_cmp_gt_f32_e64 vcc_lo, v0, v1", "v_cmp_lt_f32_e64 vcc_lo, v0, v1",
        "v_cmp_eq_f32_e64 vcc_lo, v0, v1", "v_cmp_ge_f32_e64 vcc_lo, v0, v1",
        "v_cmp_le_f32_e64 vcc_lo, v0, v1",
        "v_mul_lo_u32 v0, v1, v2", "v_mul_hi_u32 v0, v1, v2", "v_mul_hi_i32 v0, v1, v2",
        "v_alignbit_b32 v0, v1, v2, 4", "v_alignbyte_b32 v0, v1, v2, 4",
        "v_lshl_or_b32 v0, v1, 2, v2", "v_and_or_b32 v0, v1, v2, v3",
        "v_or3_b32 v0, v1, v2, v3", "v_add_lshl_u32 v0, v1, v2, 2",
        "v_xad_u32 v0, v1, v2, v3", "v_lshl_add_u64 v[0:1], v[2:3], 2, v[4:5]",
        "v_max3_f32 v0, v1, v2, v3", "v_min3_f32 v0, v1, v2, v3", "v_med3_f32 v0, v1, v2, v3",
        "v_max3_i32 v0, v1, v2, v3", "v_min3_i32 v0, v1, v2, v3", "v_med3_i32 v0, v1, v2, v3",
        "v_max3_u32 v0, v1, v2, v3", "v_min3_u32 v0, v1, v2, v3", "v_med3_u32 v0, v1, v2, v3",
        "v_sad_u8 v0, v1, v2, v3", "v_sad_u32 v0, v1, v2, v3", "v_cvt_pk_u8_f32 v0, v1, 0, v2",
        "v_cndmask_b16 v0, v1, v2, vcc_lo", "v_pack_b32_f16 v0, v1, v2",
        "v_mbcnt_lo_u32_b32 v0, v1, v2", "v_mbcnt_hi_u32_b32 v0, v1, v2",
        "v_ldexp_f32 v0, v1, v2", "v_fma_f16 v0, v1, v2, v3", "v_mad_u16 v0, v1, v2, v3",
        "v_cmp_class_f32_e64 s0, v1, v2", "v_cmp_u_f32_e64 s0, v1, v2",
        "v_cmp_o_f32_e64 s0, v1, v2", "v_cmp_neq_f32_e64 s0, v1, v2",
        "v_cmp_nlt_f32_e64 s0, v1, v2", "v_cmp_ngt_f32_e64 s0, v1, v2",
        "v_cmp_lg_f32_e64 s0, v1, v2",
        "v_cmp_gt_i64_e64 s0, v[0:1], v[2:3]", "v_cmp_gt_u64_e64 s0, v[0:1], v[2:3]",
        "v_cmp_lt_u64_e64 s0, v[0:1], v[2:3]", "v_cmp_eq_u64_e64 s0, v[0:1], v[2:3]",
        "v_cvt_f32_f16_e64 v0, v1", "v_cvt_f16_f32_e64 v0, v1",
        "v_exp_f32_e64 v0, v1", "v_log_f32_e64 v0, v1", "v_rcp_f32_e64 v0, v1",
        "v_rsq_f32_e64 v0, v1", "v_sqrt_f32_e64 v0, v1", "v_sin_f32_e64 v0, v1",
        "v_cos_f32_e64 v0, v1", "v_floor_f32_e64 v0, v1", "v_ceil_f32_e64 v0, v1",
        "v_trunc_f32_e64 v0, v1", "v_rndne_f32_e64 v0, v1", "v_fract_f32_e64 v0, v1",
        "v_cvt_f32_u32_e64 v0, v1", "v_cvt_f32_i32_e64 v0, v1",
        "v_cvt_u32_f32_e64 v0, v1", "v_cvt_i32_f32_e64 v0, v1",
        "v_max_f32_e64 v0, v1, v2", "v_min_f32_e64 v0, v1, v2",
        "v_lshlrev_b16_e64 v0, v1, v2", "v_lshrrev_b16_e64 v0, v1, v2",
        "v_add_f16_e64 v0, v1, v2", "v_mul_f16_e64 v0, v1, v2",
        "v_permlane16_b32 v0, v1, s0, s1",
        "v_dot2_f16_f16 v0, v1, v2, v3", "v_dot2_bf16_bf16 v0, v1, v2, v3",
    ],
    "vop3p": [
        "v_pk_mad_i16 v0, v1, v2, v3", "v_pk_mul_lo_u16 v0, v1, v2",
        "v_pk_add_i16 v0, v1, v2", "v_pk_sub_i16 v0, v1, v2",
        "v_pk_lshlrev_b16 v0, v1, v2", "v_pk_lshrrev_b16 v0, v1, v2",
        "v_pk_ashrrev_i16 v0, v1, v2", "v_pk_max_i16 v0, v1, v2", "v_pk_min_i16 v0, v1, v2",
        "v_pk_mad_u16 v0, v1, v2, v3", "v_pk_add_u16 v0, v1, v2", "v_pk_sub_u16 v0, v1, v2",
        "v_pk_max_u16 v0, v1, v2", "v_pk_min_u16 v0, v1, v2",
        "v_pk_fma_f16 v0, v1, v2, v3", "v_pk_add_f16 v0, v1, v2", "v_pk_mul_f16 v0, v1, v2",
        "v_pk_min_f16 v0, v1, v2", "v_pk_max_f16 v0, v1, v2",
        "v_dot2_f32_f16 v0, v1, v2, v3", "v_dot2_f32_bf16 v0, v1, v2, v3",
        "v_dot4_i32_iu8 v0, v1, v2, v3", "v_dot4_u32_u8 v0, v1, v2, v3",
        "v_dot8_i32_iu4 v0, v1, v2, v3", "v_dot8_u32_u4 v0, v1, v2, v3",
        "v_wmma_f32_16x16x16_f16 v[0:7], v[8:15], v[16:23], v[0:7]",
        "v_wmma_f32_16x16x16_bf16 v[0:7], v[8:15], v[16:23], v[0:7]",
        "v_wmma_f16_16x16x16_f16 v[0:7], v[8:15], v[16:23], v[0:7]",
        "v_wmma_bf16_16x16x16_bf16 v[0:7], v[8:15], v[16:23], v[0:7]",
        "v_wmma_i32_16x16x16_iu8 v[0:7], v[8:11], v[16:19], v[0:7]",
        "v_wmma_i32_16x16x16_iu4 v[0:7], v[8:9], v[16:17], v[0:7]",
    ],
}

def opof(form, w):
    if form == "sop1": return (w >> 8) & 0xFF
    if form == "sop2": return (w >> 23) & 0x7F
    if form == "sopc": return (w >> 16) & 0x7F
    if form == "vop1": return (w >> 9) & 0xFF
    if form == "vop2": return (w >> 25) & 0x7F
    if form == "vopc": return (w >> 16) & 0xFF   # full 8-bit compare op
    if form == "vop3": return (w >> 16) & 0x3FF
    if form == "vop3p": return (w >> 16) & 0x7F
    raise ValueError(form)

def main():
    for form, cases in FORMS.items():
        seen = {}
        for c in cases:
            mn = c.split()[0]
            try:
                w = derive2.enc(c)[0]
            except Exception as e:
                sys.stderr.write("skip %s\n" % c)
                continue
            op = opof(form, w)
            if mn in seen and seen[mn] != op:
                raise SystemExit("%s: cases disagree on the opcode (0x%X vs 0x%X)"
                                 % (mn, seen[mn], op))
            seen[mn] = op
        print("/* %s */" % form)
        for mn in sorted(seen):
            print('    { "%s", 0x%X },' % (mn, seen[mn]))
        print()

if __name__ == "__main__":
    main()
