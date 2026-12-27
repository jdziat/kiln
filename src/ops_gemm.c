/* SPDX-License-Identifier: MIT */
/* libkiln_ops Module 1: Dense BF16, Dense FP8, 2:4 Sparse FP8 (SMFMAC),
 * GPU 2:4 Pruner, Zero-CPU-Sync MoE Planner, and Grouped MoE + Fused LoRA. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "ops_internal.h"

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Helper: emit epilogue (bias + SiLU / ReLU^2) on VGPR v_val -------- */
/* Uses v_t0, v_t1 as scratch. s_epi: 0=none, 1=bias, 2=silu, 3=relu2. */
static void emit_scalar_epilogue(struct ops_sb *s, int v_val, int s_epi,
                                 int v_t0, int v_t1, const char *lbl_pfx) {
    ops_sb_add(s,
        "  s_cmp_eq_u32 s%d, 2\n"
        "  s_cbranch_scc0 .L%s_chk_relu2\n"
        "  ; SiLU(x) = x / (1 + exp2(-x * log2(e)))\n"
        "  v_mov_b32_e32 v%d, 0xbfb8aa3b\n"
        "  v_mul_f32_e32 v%d, v%d, v%d\n"
        "  v_exp_f32_e32 v%d, v%d\n"
        "  s_nop 0\n"
        "  v_add_f32_e32 v%d, 1.0, v%d\n"
        "  v_rcp_f32_e32 v%d, v%d\n"
        "  s_nop 0\n"
        "  v_mul_f32_e32 v%d, v%d, v%d\n"
        "  s_branch .L%s_epi_done\n"
        ".L%s_chk_relu2:\n"
        "  s_cmp_eq_u32 s%d, 3\n"
        "  s_cbranch_scc0 .L%s_epi_done\n"
        "  ; ReLU^2(x) = max(x, 0)^2\n"
        "  v_max_f32_e32 v%d, 0, v%d\n"
        "  v_mul_f32_e32 v%d, v%d, v%d\n"
        ".L%s_epi_done:\n",
        s_epi, lbl_pfx,
        v_t0, v_t1, v_val, v_t0, v_t1, v_t1,
        v_t1, v_t1, v_t1, v_t1, v_val, v_val, v_t1, lbl_pfx,
        lbl_pfx, s_epi, lbl_pfx,
        v_val, v_val, v_val, v_val, v_val,
        lbl_pfx);
}

/* Emit exact software decode of 8-bit FP8 E4M3FNUZ in low byte of v_in -> F32 in v_out.
 * Uses v_t0..v_t3 as scratch. */
static void emit_decode_fp8_e4m3fnuz(struct ops_sb *s, int v_in, int v_out,
                                     int v_t0, int v_t1, int v_t2, int v_t3) {
    /* sign = (x & 0x80) << 24; exp = (x >> 3) & 15; man = x & 7.
     * If exp == 0: val = (float)man * 2^-10 (0x3a800000 = 2^-10);
     * Else: bits = ((exp + 119) << 23) | (man << 20);
     * Apply sign bit (except x == 0 -> +0.0). */
    ops_sb_add(s,
        "  v_and_b32_e32 v%d, 0x7f, v%d\n"
        "  v_lshrrev_b32_e32 v%d, 3, v%d\n"      /* t0 = exp */
        "  v_and_b32_e32 v%d, 7, v%d\n"          /* t1 = man */
        "  ; normal path -> t2\n"
        "  v_add_u32_e32 v%d, 119, v%d\n"
        "  v_lshlrev_b32_e32 v%d, 23, v%d\n"
        "  v_lshlrev_b32_e32 v%d, 20, v%d\n"
        "  v_or_b32_e32 v%d, v%d, v%d\n"
        "  ; subnormal path -> t3 = (float)man * 2^-10\n"
        "  v_cvt_f32_u32_e32 v%d, v%d\n"
        "  v_mul_f32_e32 v%d, 0x3a800000, v%d\n"
        "  ; select based on exp == 0\n"
        "  v_cmp_eq_u32_e32 vcc, 0, v%d\n"
        "  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n"
        "  ; apply sign if (x & 0x7f) != 0\n"
        "  v_and_b32_e32 v%d, 0x80, v%d\n"
        "  v_lshlrev_b32_e32 v%d, 24, v%d\n"
        "  v_or_b32_e32 v%d, v%d, v%d\n"
        "  v_cmp_ne_u32_e32 vcc, 0, v%d\n"
        "  v_cndmask_b32_e32 v%d, 0, v%d, vcc\n",
        v_out, v_in,
        v_t0, v_out,
        v_t1, v_out,
        v_t2, v_t0, v_t2, v_t2, v_t3, v_t1, v_t2, v_t2, v_t3,
        v_t3, v_t1, v_t3, v_t3,
        v_t0, v_t2, v_t2, v_t3,
        v_t0, v_in, v_t0, v_t0, v_t2, v_t2, v_t0,
        v_out, v_out, v_t2);
}

/* ---- 1. General BF16 GEMM (arbitrary M, N, K, trans_a/b, alpha/beta, epilogue) ---- */
struct ka_gemm_bf16 {
    uint64_t a_va;
    uint64_t b_va;
    uint64_t c_va;
    uint64_t bias_va;
    uint32_t m, n, k;
    uint32_t flags; /* bit0: trans_a, bit1: trans_b, bit2: out_bf16, bits[5:4]: epilogue, bit6: has_bias */
    float alpha;
    float beta;
    uint32_t pad[2];
};

static char *gen_gemm_bf16_gen(void) {
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_gemm_bf16_gen\n"
        "  .wave64\n  .workgroup_id x y\n"
        "  .vgprs 32\n  .sgprs 40\n  .kernarg_size 64\n  .max_workgroup_size 256\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* A=s[4:5], B=s[6:7] */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* C=s[8:9], bias=s[10:11] */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* M=s12, N=s13, K=s14, flags=s15 */
        "  s_load_dwordx2 s[16:17], s[0:1], 0x30\n" /* alpha=s16, beta=s17 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; 16x16 output tile per WG (tid = local_r*16 + local_c)\n"
        "  v_lshrrev_b32_e32 v1, 4, v0\n"
        "  v_and_b32_e32 v2, 15, v0\n"
        "  s_lshl_b32 s18, s3, 4\n" /* row0 = wgid_y * 16 */
        "  s_lshl_b32 s19, s2, 4\n" /* col0 = wgid_x * 16 */
        "  v_add_u32_e32 v1, s18, v1\n" /* row */
        "  v_add_u32_e32 v2, s19, v2\n" /* col */
        "  v_cmp_gt_u32_e32 vcc, s12, v1\n"
        "  s_and_saveexec_b64 s[20:21], vcc\n"
        "  v_cmp_gt_u32_e32 vcc, s13, v2\n"
        "  s_and_b64 exec, exec, vcc\n"
        "  s_cbranch_execz .Ldone\n"
        "  ; Strides for A (trans_a = flags&1) and B (trans_b = (flags>>1)&1)\n"
        "  ; A_idx(row, kk) = trans_a ? (kk*M + row) : (row*K + kk)\n"
        "  ; B_idx(kk, col) = trans_b ? (col*K + kk) : (kk*N + col)\n"
        "  s_and_b32 s22, s15, 1\n"
        "  s_lshr_b32 s23, s15, 1\n  s_and_b32 s23, s23, 1\n"
        "  ; Compute A base offset v3 (elem) & k-stride s24 (bytes)\n"
        "  s_cmp_eq_u32 s22, 0\n  s_cbranch_scc0 .La_trans\n"
        "  v_mov_b32_e32 v10, s14\n  v_mul_lo_u32 v3, v1, v10\n  s_mov_b32 s24, 2\n  s_branch .La_ok\n"
        ".La_trans:\n"
        "  v_mov_b32_e32 v3, v1\n  s_lshl_b32 s24, s12, 1\n"
        ".La_ok:\n"
        "  v_lshlrev_b32_e32 v3, 1, v3\n"
        "  ; Compute B base offset v4 (elem) & k-stride s25 (bytes)\n"
        "  s_cmp_eq_u32 s23, 0\n  s_cbranch_scc0 .Lb_trans\n"
        "  v_mov_b32_e32 v4, v2\n  s_lshl_b32 s25, s13, 1\n  s_branch .Lb_ok\n"
        ".Lb_trans:\n"
        "  v_mov_b32_e32 v10, s14\n  v_mul_lo_u32 v4, v2, v10\n  s_mov_b32 s25, 2\n"
        ".Lb_ok:\n"
        "  v_lshlrev_b32_e32 v4, 1, v4\n"
        "  v_mov_b32_e32 v5, 0\n" /* acc = 0.0f */
        "  s_mov_b32 s26, 0\n"
        ".Lkloop:\n"
        "  s_cmp_lt_u32 s26, s14\n  s_cbranch_scc0 .Lkdone\n"
        "  global_load_ushort v6, v3, s[4:5]\n"
        "  global_load_ushort v7, v4, s[6:7]\n"
        "  s_waitcnt vmcnt(0)\n"
        "  v_lshlrev_b32_e32 v6, 16, v6\n"
        "  v_lshlrev_b32_e32 v7, 16, v7\n"
        "  v_fma_f32 v5, v6, v7, v5\n"
        "  v_add_u32_e32 v3, s24, v3\n"
        "  v_add_u32_e32 v4, s25, v4\n"
        "  s_add_u32 s26, s26, 1\n"
        "  s_branch .Lkloop\n"
        ".Lkdone:\n"
        "  v_mul_f32_e32 v5, s16, v5\n"
        "  ; Optional bias (flags & 64)\n"
        "  s_and_b32 s27, s15, 64\n  s_cmp_eq_u32 s27, 0\n  s_cbranch_scc1 .Lno_bias\n"
        "  v_lshlrev_b32_e32 v8, 2, v2\n"
        "  global_load_dword v9, v8, s[10:11]\n  s_waitcnt vmcnt(0)\n"
        "  v_add_f32_e32 v5, v5, v9\n"
        ".Lno_bias:\n"
        "  ; Optional beta * C_old (when beta != 0)\n"
        "  s_cmp_eq_u32 s17, 0\n  s_cbranch_scc1 .Lno_beta\n"
        "  v_mov_b32_e32 v10, s13\n  v_mul_lo_u32 v11, v1, v10\n  v_add_u32_e32 v11, v11, v2\n"
        "  s_and_b32 s28, s15, 4\n  s_cmp_eq_u32 s28, 0\n  s_cbranch_scc0 .Lbeta_bf16\n"
        "  v_lshlrev_b32_e32 v12, 2, v11\n"
        "  global_load_dword v13, v12, s[8:9]\n  s_waitcnt vmcnt(0)\n  s_branch .Lbeta_add\n"
        ".Lbeta_bf16:\n"
        "  v_lshlrev_b32_e32 v12, 1, v11\n"
        "  global_load_ushort v13, v12, s[8:9]\n  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v13, 16, v13\n"
        ".Lbeta_add:\n"
        "  v_mul_f32_e32 v13, s17, v13\n  v_add_f32_e32 v5, v5, v13\n"
        ".Lno_beta:\n"
        "  s_lshr_b32 s29, s15, 4\n  s_and_b32 s29, s29, 3\n");
    emit_scalar_epilogue(&s, 5, 29, 14, 15, "gbf16");
    ops_sb_add(&s,
        "  v_mov_b32_e32 v10, s13\n  v_mul_lo_u32 v11, v1, v10\n  v_add_u32_e32 v11, v11, v2\n"
        "  s_and_b32 s28, s15, 4\n  s_cmp_eq_u32 s28, 0\n  s_cbranch_scc0 .Lstore_bf16\n"
        "  v_lshlrev_b32_e32 v12, 2, v11\n"
        "  global_store_dword v12, v5, s[8:9]\n  s_branch .Lwait_end\n"
        ".Lstore_bf16:\n"
        "  v_lshrrev_b32_e32 v14, 16, v5\n  v_and_b32_e32 v14, 1, v14\n"
        "  v_add_u32_e32 v14, 0x7fff, v14\n  v_add_u32_e32 v5, v5, v14\n"
        "  v_lshrrev_b32_e32 v5, 16, v5\n"
        "  v_lshlrev_b32_e32 v12, 1, v11\n"
        "  global_store_short v12, v5, s[8:9]\n"
        ".Lwait_end:\n  s_waitcnt vmcnt(0)\n"
        ".Ldone:\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 2. High-speed CDNA3 MFMA BF16 GEMM (64x64x16 tile, 4 waves, NT) --- */
static char *gen_gemm_bf16_mfma(void) {
    /* 4 waves (256 threads): 2x2 wave grid, each wave computes 32x32 via 2x2 of
     * v_mfma_f32_16x16x16bf16_1k. Supports all 4 layouts (NT Fwd, NN dX, TN dW, TT)
     * by transposing into LDS A[64,16] + B[64,16] on the fly! */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_gemm_bf16_mfma\n"
        "  .wave64\n  .workgroup_id x y\n"
        "  .vgprs 48\n  .accvgprs 16\n  .sgprs 44\n  .lds 4096\n"
        "  .kernarg_size 64\n  .max_workgroup_size 256\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n"
        "  s_load_dwordx2 s[16:17], s[0:1], 0x30\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshl_b32 s18, s3, 6\n  s_lshl_b32 s19, s2, 6\n"
        "  s_lshl_b32 s20, s14, 1\n"
        "  s_and_b32 s30, s15, 1\n"
        "  s_lshr_b32 s31, s15, 1\n  s_and_b32 s31, s31, 1\n"
        "  v_lshrrev_b32_e32 v1, 2, v0\n"
        "  v_and_b32_e32 v2, 3, v0\n  v_lshlrev_b32_e32 v2, 3, v2\n"
        "  v_lshlrev_b32_e32 v4, 5, v1\n  v_add_u32_e32 v4, v4, v2\n"
        "  v_lshrrev_b32_e32 v32, 4, v0\n"
        "  v_and_b32_e32 v33, 15, v0\n  v_lshlrev_b32_e32 v33, 2, v33\n"
        "  v_lshlrev_b32_e32 v34, 1, v33\n"
        "  v_lshlrev_b32_e32 v35, 5, v33\n  v_lshlrev_b32_e32 v36, 1, v32\n"
        "  v_add_u32_e32 v35, v35, v36\n"
        "  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc0 .La_tr\n"
        "  s_mul_i32 s22, s18, s20\n  s_mul_hi_u32 s23, s18, s20\n"
        "  s_add_u32 s4, s4, s22\n    s_addc_u32 s5, s5, s23\n"
        "  v_mov_b32_e32 v3, s20\n  v_mul_lo_u32 v3, v1, v3\n  v_add_u32_e32 v3, v3, v2\n"
        "  s_mov_b32 s32, 32\n  s_branch .La_done\n"
        ".La_tr:\n"
        "  s_lshl_b32 s22, s18, 1\n  s_add_u32 s4, s4, s22\n  s_addc_u32 s5, s5, 0\n"
        "  s_lshl_b32 s22, s12, 1\n"
        "  v_mov_b32_e32 v3, s22\n  v_mul_lo_u32 v3, v32, v3\n  v_add_u32_e32 v3, v3, v34\n"
        "  s_lshl_b32 s32, s12, 5\n"
        ".La_done:\n"
        "  s_cmp_eq_u32 s31, 0\n  s_cbranch_scc1 .Lb_nn\n"
        "  s_mul_i32 s22, s19, s20\n  s_mul_hi_u32 s23, s19, s20\n"
        "  s_add_u32 s6, s6, s22\n    s_addc_u32 s7, s7, s23\n"
        "  v_mov_b32_e32 v37, s20\n  v_mul_lo_u32 v37, v1, v37\n  v_add_u32_e32 v37, v37, v2\n"
        "  s_mov_b32 s33, 32\n  s_branch .Lb_done\n"
        ".Lb_nn:\n"
        "  s_lshl_b32 s22, s19, 1\n  s_add_u32 s6, s6, s22\n  s_addc_u32 s7, s7, 0\n"
        "  s_lshl_b32 s22, s13, 1\n"
        "  v_mov_b32_e32 v37, s22\n  v_mul_lo_u32 v37, v32, v37\n  v_add_u32_e32 v37, v37, v34\n"
        "  s_lshl_b32 s33, s13, 5\n"
        ".Lb_done:\n"
        "  v_and_b32_e32 v5, 15, v0\n"
        "  v_and_b32_e32 v6, 63, v0\n  v_lshrrev_b32_e32 v6, 4, v6\n  v_lshlrev_b32_e32 v6, 3, v6\n"
        "  v_lshlrev_b32_e32 v5, 5, v5\n  v_add_u32_e32 v5, v5, v6\n"
        "  v_lshrrev_b32_e32 v7, 7, v0\n  v_lshlrev_b32_e32 v7, 10, v7\n"
        "  v_add_u32_e32 v8, v5, v7\n"
        "  v_lshrrev_b32_e32 v7, 6, v0\n  v_and_b32_e32 v7, 1, v7\n  v_lshlrev_b32_e32 v7, 10, v7\n"
        "  v_add_u32_e32 v9, v5, v7\n  v_add_u32_e32 v9, 2048, v9\n");
    for (int a = 0; a < 16; ++a) ops_sb_add(&s, "  v_accvgpr_write_b32 a%d, 0\n", a);
    ops_sb_add(&s,
        "  s_lshr_b32 s24, s14, 4\n"
        ".Lkloop:\n"
        "  s_cmp_eq_u32 s24, 0\n  s_cbranch_scc1 .Lkdone\n"
        "  global_load_dwordx2 v[10:11], v3, s[4:5]\n"
        "  global_load_dwordx2 v[12:13], v37, s[6:7]\n"
        "  s_add_u32 s4, s4, s32\n  s_addc_u32 s5, s5, 0\n"
        "  s_add_u32 s6, s6, s33\n  s_addc_u32 s7, s7, 0\n"
        "  s_waitcnt vmcnt(0)\n"
        "  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc0 .Lwa_tr\n"
        "  ds_write_b64 v4, v[10:11] offset:0\n  s_branch .Lwa_dn\n"
        ".Lwa_tr:\n"
        "  v_lshrrev_b32_e32 v38, 16, v10\n  v_lshrrev_b32_e32 v39, 16, v11\n"
        "  ds_write_b16 v35, v10 offset:0\n   ds_write_b16 v35, v38 offset:32\n"
        "  ds_write_b16 v35, v11 offset:64\n  ds_write_b16 v35, v39 offset:96\n"
        ".Lwa_dn:\n"
        "  s_cmp_eq_u32 s31, 0\n  s_cbranch_scc1 .Lwb_tr\n"
        "  ds_write_b64 v4, v[12:13] offset:2048\n  s_branch .Lwb_dn\n"
        ".Lwb_tr:\n"
        "  v_lshrrev_b32_e32 v38, 16, v12\n  v_lshrrev_b32_e32 v39, 16, v13\n"
        "  ds_write_b16 v35, v12 offset:2048\n  ds_write_b16 v35, v38 offset:2080\n"
        "  ds_write_b16 v35, v13 offset:2112\n  ds_write_b16 v35, v39 offset:2144\n"
        ".Lwb_dn:\n"
        "  s_waitcnt lgkmcnt(0)\n  s_barrier\n"
        "  ds_read_b64 v[14:15], v8 offset:0\n"
        "  ds_read_b64 v[16:17], v8 offset:512\n"
        "  ds_read_b64 v[18:19], v9 offset:0\n"
        "  ds_read_b64 v[20:21], v9 offset:512\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  v_mfma_f32_16x16x16bf16_1k a[0:3],   v[18:19], v[14:15], a[0:3]\n"
        "  v_mfma_f32_16x16x16bf16_1k a[4:7],   v[20:21], v[14:15], a[4:7]\n"
        "  v_mfma_f32_16x16x16bf16_1k a[8:11],  v[18:19], v[16:17], a[8:11]\n"
        "  v_mfma_f32_16x16x16bf16_1k a[12:15], v[20:21], v[16:17], a[12:15]\n"
        "  s_barrier\n"
        "  s_sub_u32 s24, s24, 1\n"
        "  s_branch .Lkloop\n"
        ".Lkdone:\n"
        "  s_nop 7\n"
        "  ; Epilogue: lane16 = col_in_16? Wait: with src0=B(N), src1=A(M):\n"
        "  ; lane%16 = row_in_16 (M), (lane/16)*4 + i = col_in_16 (N)!\n"
        "  v_lshrrev_b32_e32 v1, 7, v0\n  v_lshlrev_b32_e32 v1, 5, v1\n"
        "  v_and_b32_e32 v2, 15, v0\n  v_add_u32_e32 v1, v1, v2\n"
        "  v_add_u32_e32 v1, s18, v1\n" /* base global row */
        "  v_lshrrev_b32_e32 v2, 6, v0\n  v_and_b32_e32 v2, 1, v2\n  v_lshlrev_b32_e32 v2, 5, v2\n"
        "  v_and_b32_e32 v3, 63, v0\n  v_lshrrev_b32_e32 v3, 4, v3\n  v_lshlrev_b32_e32 v3, 2, v3\n"
        "  v_add_u32_e32 v2, v2, v3\n  v_add_u32_e32 v2, s19, v2\n" /* base global col */
        "  s_lshr_b32 s29, s15, 4\n  s_and_b32 s29, s29, 3\n");
    for (int mi = 0; mi < 2; ++mi) {
        for (int ni = 0; ni < 2; ++ni) {
            int acc = (mi * 2 + ni) * 4;
            ops_sb_add(&s,
                "  v_add_u32_e32 v22, %d, v1\n"
                "  v_add_u32_e32 v23, %d, v2\n"
                "  v_mov_b32_e32 v24, s13\n  v_mul_lo_u32 v24, v22, v24\n"
                "  v_add_u32_e32 v24, v24, v23\n",
                mi * 16, ni * 16);
            for (int e = 0; e < 4; ++e) {
                char lbl[32];
                snprintf(lbl, sizeof(lbl), "mf%d_%d_%d", mi, ni, e);
                ops_sb_add(&s,
                    "  v_accvgpr_read_b32 v26, a%d\n"
                    "  v_mul_f32_e32 v26, s16, v26\n"
                    "  s_and_b32 s27, s15, 64\n  s_cmp_eq_u32 s27, 0\n  s_cbranch_scc1 .L%s_nb\n"
                    "  v_add_u32_e32 v27, %d, v23\n  v_lshlrev_b32_e32 v27, 2, v27\n"
                    "  global_load_dword v28, v27, s[10:11]\n  s_waitcnt vmcnt(0)\n"
                    "  v_add_f32_e32 v26, v26, v28\n"
                    ".L%s_nb:\n"
                    "  s_cmp_eq_u32 s17, 0\n  s_cbranch_scc1 .L%s_nbt\n"
                    "  v_add_u32_e32 v27, %d, v24\n"
                    "  s_and_b32 s28, s15, 4\n  s_cmp_eq_u32 s28, 0\n  s_cbranch_scc0 .L%s_bt16\n"
                    "  v_lshlrev_b32_e32 v27, 2, v27\n"
                    "  global_load_dword v28, v27, s[8:9]\n  s_waitcnt vmcnt(0)\n  s_branch .L%s_bta\n"
                    ".L%s_bt16:\n"
                    "  v_lshlrev_b32_e32 v27, 1, v27\n"
                    "  global_load_ushort v28, v27, s[8:9]\n  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v28, 16, v28\n"
                    ".L%s_bta:\n"
                    "  v_mul_f32_e32 v28, s17, v28\n  v_add_f32_e32 v26, v26, v28\n"
                    ".L%s_nbt:\n",
                    acc + e, lbl, e, lbl, lbl, e, lbl, lbl, lbl, lbl, lbl);
                emit_scalar_epilogue(&s, 26, 29, 29, 30, lbl);
                ops_sb_add(&s,
                    "  v_add_u32_e32 v27, %d, v24\n"
                    "  s_and_b32 s28, s15, 4\n  s_cmp_eq_u32 s28, 0\n  s_cbranch_scc0 .L%s_s16\n"
                    "  v_lshlrev_b32_e32 v27, 2, v27\n"
                    "  global_store_dword v27, v26, s[8:9]\n  s_branch .L%s_se\n"
                    ".L%s_s16:\n"
                    "  v_lshrrev_b32_e32 v29, 16, v26\n  v_and_b32_e32 v29, 1, v29\n"
                    "  v_add_u32_e32 v29, 0x7fff, v29\n  v_add_u32_e32 v26, v26, v29\n"
                    "  v_lshrrev_b32_e32 v26, 16, v26\n"
                    "  v_lshlrev_b32_e32 v27, 1, v27\n"
                    "  global_store_short v27, v26, s[8:9]\n"
                    ".L%s_se:\n",
                    e, lbl, lbl, lbl, lbl);
            }
        }
    }
    ops_sb_add(&s, "  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 3. General FP8 E4M3FNUZ GEMM (arbitrary M, N, K) ------------------ */
struct ka_gemm_fp8 {
    uint64_t a_va;
    uint64_t b_va;
    uint64_t c_va;
    uint64_t bias_va;
    uint32_t m, n, k;
    float scale_ab;
    uint32_t flags; /* bit2: out_bf16, bits[5:4]: epilogue, bit6: has_bias */
    uint32_t pad[3];
};

static char *gen_gemm_fp8_gen(void) {
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_gemm_fp8_gen\n"
        "  .wave64\n  .workgroup_id x y\n"
        "  .vgprs 32\n  .sgprs 36\n  .kernarg_size 64\n  .max_workgroup_size 256\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* M, N, K, scale_ab */
        "  s_load_dword s16, s[0:1], 0x30\n"        /* flags */
        "  s_waitcnt lgkmcnt(0)\n"
        "  v_lshrrev_b32_e32 v1, 4, v0\n  v_and_b32_e32 v2, 15, v0\n"
        "  s_lshl_b32 s18, s3, 4\n  s_lshl_b32 s19, s2, 4\n"
        "  v_add_u32_e32 v1, s18, v1\n  v_add_u32_e32 v2, s19, v2\n"
        "  v_cmp_gt_u32_e32 vcc, s12, v1\n  s_and_saveexec_b64 s[20:21], vcc\n"
        "  v_cmp_gt_u32_e32 vcc, s13, v2\n  s_and_b64 exec, exec, vcc\n"
        "  s_cbranch_execz .Ldone\n"
        "  v_mov_b32_e32 v10, s14\n"
        "  v_mul_lo_u32 v3, v1, v10\n" /* A row off */
        "  v_mul_lo_u32 v4, v2, v10\n" /* B row off */
        "  v_mov_b32_e32 v5, 0\n  s_mov_b32 s22, 0\n"
        ".Lkloop:\n"
        "  s_cmp_lt_u32 s22, s14\n  s_cbranch_scc0 .Lkdone\n"
        "  global_load_ubyte v6, v3, s[4:5]\n"
        "  global_load_ubyte v7, v4, s[6:7]\n"
        "  s_waitcnt vmcnt(0)\n");
    emit_decode_fp8_e4m3fnuz(&s, 6, 8, 12, 13, 14, 15);
    emit_decode_fp8_e4m3fnuz(&s, 7, 9, 12, 13, 14, 15);
    ops_sb_add(&s,
        "  v_fma_f32 v5, v8, v9, v5\n"
        "  v_add_u32_e32 v3, 1, v3\n  v_add_u32_e32 v4, 1, v4\n"
        "  s_add_u32 s22, s22, 1\n  s_branch .Lkloop\n"
        ".Lkdone:\n"
        "  v_mul_f32_e32 v5, s15, v5\n"
        "  s_and_b32 s23, s16, 64\n  s_cmp_eq_u32 s23, 0\n  s_cbranch_scc1 .Lnb\n"
        "  v_lshlrev_b32_e32 v8, 2, v2\n  global_load_dword v9, v8, s[10:11]\n  s_waitcnt vmcnt(0)\n"
        "  v_add_f32_e32 v5, v5, v9\n"
        ".Lnb:\n  s_lshr_b32 s24, s16, 4\n  s_and_b32 s24, s24, 3\n");
    emit_scalar_epilogue(&s, 5, 24, 14, 15, "gfp8");
    ops_sb_add(&s,
        "  v_mov_b32_e32 v10, s13\n  v_mul_lo_u32 v11, v1, v10\n  v_add_u32_e32 v11, v11, v2\n"
        "  s_and_b32 s25, s16, 4\n  s_cmp_eq_u32 s25, 0\n  s_cbranch_scc0 .Ls16\n"
        "  v_lshlrev_b32_e32 v12, 2, v11\n  global_store_dword v12, v5, s[8:9]\n  s_branch .Lwe\n"
        ".Ls16:\n"
        "  v_lshrrev_b32_e32 v14, 16, v5\n  v_and_b32_e32 v14, 1, v14\n"
        "  v_add_u32_e32 v14, 0x7fff, v14\n  v_add_u32_e32 v5, v5, v14\n"
        "  v_lshrrev_b32_e32 v5, 16, v5\n"
        "  v_lshlrev_b32_e32 v12, 1, v11\n  global_store_short v12, v5, s[8:9]\n"
        ".Lwe:\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 4. High-speed 8-wave 256x256x128 Dense FP8 MFMA (1,445 TF/s) ------ */
static void emit_epilogue_fp8_fast(struct ops_sb *s, int fused_bias_silu, int out_f32, int scale_sgpr) {
    ops_sb_add(s, "  s_nop 7\n");
    ops_sb_add(s,
        "  v_lshrrev_b32_e32 v8, 6, v0\n"
        "  v_lshrrev_b32_e32 v9, 1, v8\n  v_lshlrev_b32_e32 v9, 6, v9\n"
        "  v_and_b32_e32 v10, 15, v0\n  v_add_u32_e32 v9, v9, v10\n"
        "  v_mov_b32_e32 v11, s21\n  v_mul_lo_u32 v10, v9, v11\n"
        "  v_and_b32_e32 v8, 1, v8\n  v_lshlrev_b32_e32 v8, 7, v8\n"
        "  v_and_b32_e32 v12, 63, v0\n  v_lshrrev_b32_e32 v12, 4, v12\n  v_lshlrev_b32_e32 v12, 2, v12\n"
        "  v_add_u32_e32 v8, v8, v12\n  v_lshlrev_b32_e32 v12, %d, v8\n"
        "  v_add_u32_e32 v10, v10, v12\n"
        "  v_lshlrev_b32_e32 v13, 2, v8\n"
        "  s_lshl_b32 s27, s21, 4\n"
        "  v_mov_b32_e32 v30, 0x00007fff\n  v_mov_b32_e32 v31, 0xbfb8aa3b\n",
        out_f32 ? 2 : 1);
    if (fused_bias_silu) {
        for (int ni = 0; ni < 8; ++ni)
            ops_sb_add(s, "  global_load_dwordx4 v[%d:%d], v13, s[10:11] offset:%d\n",
                       40 + ni * 4, 43 + ni * 4, ni * 64);
        ops_sb_add(s, "  s_waitcnt vmcnt(0)\n");
    }
    for (int mi = 0; mi < 4; ++mi) {
        if (mi > 0) ops_sb_add(s, "  v_add_u32_e32 v10, s27, v10\n");
        for (int ni = 0; ni < 8; ++ni) {
            int acc = (mi * 8 + ni) * 4;
            ops_sb_add(s,
                "  v_accvgpr_read_b32 v14, a%d\n  v_accvgpr_read_b32 v15, a%d\n"
                "  v_accvgpr_read_b32 v16, a%d\n  v_accvgpr_read_b32 v17, a%d\n"
                "  v_mul_f32_e32 v14, s%d, v14\n  v_mul_f32_e32 v15, s%d, v15\n"
                "  v_mul_f32_e32 v16, s%d, v16\n  v_mul_f32_e32 v17, s%d, v17\n",
                acc, acc + 1, acc + 2, acc + 3,
                scale_sgpr, scale_sgpr, scale_sgpr, scale_sgpr);
            if (fused_bias_silu) {
                int b = 40 + ni * 4;
                ops_sb_add(s,
                    "  v_add_f32_e32 v14, v14, v%d\n  v_add_f32_e32 v15, v15, v%d\n"
                    "  v_add_f32_e32 v16, v16, v%d\n  v_add_f32_e32 v17, v17, v%d\n"
                    "  v_mul_f32_e32 v20, v14, v31\n  v_mul_f32_e32 v21, v15, v31\n"
                    "  v_mul_f32_e32 v22, v16, v31\n  v_mul_f32_e32 v23, v17, v31\n"
                    "  v_exp_f32_e32 v20, v20\n  v_exp_f32_e32 v21, v21\n"
                    "  v_exp_f32_e32 v22, v22\n  v_exp_f32_e32 v23, v23\n  s_nop 0\n"
                    "  v_add_f32_e32 v20, 1.0, v20\n  v_add_f32_e32 v21, 1.0, v21\n"
                    "  v_add_f32_e32 v22, 1.0, v22\n  v_add_f32_e32 v23, 1.0, v23\n"
                    "  v_rcp_f32_e32 v20, v20\n  v_rcp_f32_e32 v21, v21\n"
                    "  v_rcp_f32_e32 v22, v22\n  v_rcp_f32_e32 v23, v23\n  s_nop 0\n"
                    "  v_mul_f32_e32 v14, v14, v20\n  v_mul_f32_e32 v15, v15, v21\n"
                    "  v_mul_f32_e32 v16, v16, v22\n  v_mul_f32_e32 v17, v17, v23\n",
                    b, b + 1, b + 2, b + 3);
            }
            if (out_f32) {
                ops_sb_add(s,
                    "  global_store_dwordx4 v10, v[14:17], s[8:9] offset:%d nt\n",
                    ni * 64);
            } else {
                ops_sb_add(s,
                    "  v_add_u32_e32 v14, v30, v14\n  v_add_u32_e32 v15, v30, v15\n"
                    "  v_add_u32_e32 v16, v30, v16\n  v_add_u32_e32 v17, v30, v17\n"
                    "  v_lshrrev_b32_e32 v14, 16, v14\n  v_and_b32_e32 v15, 0xffff0000, v15\n"
                    "  v_or_b32_e32 v18, v14, v15\n"
                    "  v_lshrrev_b32_e32 v16, 16, v16\n  v_and_b32_e32 v17, 0xffff0000, v17\n"
                    "  v_or_b32_e32 v19, v16, v17\n"
                    "  global_store_dwordx2 v10, v[18:19], s[8:9] offset:%d nt\n",
                    ni * 32);
            }
        }
    }
    ops_sb_add(s, "  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
}

static char *gen_gemm_fp8_fast(int fused_bias_silu, int out_f32) {
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel %s\n"
        "  .wave64\n  .workgroup_id x y\n"
        "  .vgprs 112\n  .accvgprs 128\n  .sgprs 48\n  .lds 65536\n"
        "  .kernarg_size 64\n  .max_workgroup_size 512\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshl_b32 s18, s3, 8\n"
        "  s_lshl_b32 s19, s2, 8\n"
        "  s_mov_b32 s20, s14\n  s_lshl_b32 s21, s13, %d\n"
        "  s_mul_i32 s22, s18, s20\n  s_mul_hi_u32 s23, s18, s20\n"
        "  s_add_u32 s4, s4, s22\n  s_addc_u32 s5, s5, s23\n"
        "  s_mul_i32 s22, s19, s20\n  s_mul_hi_u32 s23, s19, s20\n"
        "  s_add_u32 s6, s6, s22\n  s_addc_u32 s7, s7, s23\n"
        "  s_mul_i32 s22, s18, s21\n  s_mul_hi_u32 s23, s18, s21\n"
        "  s_lshl_b32 s24, s19, %d\n"
        "  s_add_u32 s22, s22, s24\n  s_addc_u32 s23, s23, 0\n"
        "  s_add_u32 s8, s8, s22\n  s_addc_u32 s9, s9, s23\n"
        "  s_lshl_b32 s24, s19, 2\n"
        "  s_add_u32 s10, s10, s24\n  s_addc_u32 s11, s11, 0\n"
        "  v_lshrrev_b32_e32 v96, 3, v0\n  v_and_b32_e32 v97, 7, v0\n"
        "  v_mov_b32_e32 v98, s20\n  v_mul_lo_u32 v1, v96, v98\n"
        "  v_lshlrev_b32_e32 v99, 4, v97\n  v_add_u32_e32 v1, v1, v99\n"
        "  s_lshl_b32 s25, s20, 6\n"
        "  v_add_u32_e32 v2, s25, v1\n  v_add_u32_e32 v3, s25, v2\n  v_add_u32_e32 v4, s25, v3\n"
        "  v_and_b32_e32 v98, 7, v96\n  v_xor_b32_e32 v98, v97, v98\n"
        "  v_lshlrev_b32_e32 v98, 4, v98\n  v_lshlrev_b32_e32 v5, 7, v96\n"
        "  v_add_u32_e32 v5, v5, v98\n"
        "  v_and_b32_e32 v96, 15, v0\n"
        "  v_and_b32_e32 v97, 63, v0\n  v_lshrrev_b32_e32 v97, 4, v97\n"
        "  v_lshrrev_b32_e32 v98, 1, v97\n"
        "  v_and_b32_e32 v99, 1, v97\n  v_lshlrev_b32_e32 v99, 3, v99\n"
        "  v_and_b32_e32 v100, 7, v96\n  v_lshlrev_b32_e32 v101, 7, v96\n"
        "  v_add_u32_e32 v101, v101, v99\n"
        "  v_lshrrev_b32_e32 v102, 6, v0\n"
        "  v_and_b32_e32 v103, 1, v102\n  v_lshlrev_b32_e32 v103, 14, v103\n"
        "  v_add_u32_e32 v103, 0x8000, v103\n"
        "  v_lshrrev_b32_e32 v102, 1, v102\n  v_lshlrev_b32_e32 v102, 13, v102\n",
        out_f32 ? "ops_gemm_fp8_fast_f32"
                : (fused_bias_silu ? "ops_gemm_fp8_fast_bs" : "ops_gemm_fp8_fast"),
        out_f32 ? 2 : 1, out_f32 ? 2 : 1);
    for (int ks = 0; ks < 4; ++ks) {
        ops_sb_add(&s,
            "  v_or_b32_e32 v104, %d, v98\n  v_xor_b32_e32 v104, v104, v100\n"
            "  v_lshlrev_b32_e32 v104, 4, v104\n  v_add_u32_e32 v104, v101, v104\n"
            "  v_add_u32_e32 v%d, v104, v102\n  v_add_u32_e32 v%d, v104, v103\n",
            ks * 2, 8 + ks, 12 + ks);
    }
    for (int a = 0; a < 128; ++a) ops_sb_add(&s, "  v_accvgpr_write_b32 a%d, 0\n", a);
    for (int t = 0; t < 4; ++t)
        ops_sb_add(&s, "  global_load_dwordx4 v[%d:%d], v%d, s[4:5]\n", 64 + t * 4, 67 + t * 4, 1 + t);
    for (int t = 0; t < 4; ++t)
        ops_sb_add(&s, "  global_load_dwordx4 v[%d:%d], v%d, s[6:7]\n", 80 + t * 4, 83 + t * 4, 1 + t);
    ops_sb_add(&s,
        "  s_add_u32 s4, s4, 128\n  s_addc_u32 s5, s5, 0\n"
        "  s_add_u32 s6, s6, 128\n  s_addc_u32 s7, s7, 0\n"
        "  s_lshr_b32 s26, s14, 7\n  s_sub_u32 s26, s26, 1\n"
        "  s_waitcnt vmcnt(0)\n");
    for (int t = 0; t < 4; ++t)
        ops_sb_add(&s, "  ds_write_b128 v5, v[%d:%d] offset:%d\n", 64 + t * 4, 67 + t * 4, t * 8192);
    for (int t = 0; t < 4; ++t)
        ops_sb_add(&s, "  ds_write_b128 v5, v[%d:%d] offset:%d\n", 80 + t * 4, 83 + t * 4, 32768 + t * 8192);
    ops_sb_add(&s,
        "  s_waitcnt lgkmcnt(0)\n  s_barrier\n"
        "  s_cmp_eq_u32 s26, 0\n  s_cbranch_scc1 .Lepilogue\n.Lloop:\n");
    for (int phase = 0; phase < 2; ++phase) {
        if (phase == 1) ops_sb_add(&s, ".Lepilogue:\n");
        for (int mi = 0; mi < 4; ++mi)
            ops_sb_add(&s, "  ds_read_b64 v[%d:%d], v8 offset:%d\n", 16 + mi * 2, 17 + mi * 2, mi * 2048);
        for (int ni = 0; ni < 8; ++ni)
            ops_sb_add(&s, "  ds_read_b64 v[%d:%d], v12 offset:%d\n", 24 + ni * 2, 25 + ni * 2, ni * 2048);
        ops_sb_add(&s, "  s_waitcnt lgkmcnt(0)\n  s_setprio 1\n");
        for (int ks = 0; ks < 4; ++ks) {
            int cur_a = (ks & 1) ? 40 : 16, cur_b = cur_a + 8;
            int nxt_a = (ks & 1) ? 16 : 40, nxt_b = nxt_a + 8;
            int ds_idx = 0, gl_idx = 0;
            for (int mi = 0; mi < 4; ++mi) {
                for (int ni = 0; ni < 8; ++ni) {
                    int step = mi * 8 + ni, acc = step * 4;
                    ops_sb_add(&s, "  v_mfma_f32_16x16x32_fp8_fp8 a[%d:%d], v[%d:%d], v[%d:%d], a[%d:%d]\n",
                               acc, acc + 3, cur_b + ni * 2, cur_b + ni * 2 + 1,
                               cur_a + mi * 2, cur_a + mi * 2 + 1, acc, acc + 3);
                    if (ks < 3 && (step % 2 == 0) && ds_idx < 12) {
                        if (ds_idx < 4)
                            ops_sb_add(&s, "  ds_read_b64 v[%d:%d], v%d offset:%d\n",
                                       nxt_a + ds_idx * 2, nxt_a + ds_idx * 2 + 1, 8 + ks + 1, ds_idx * 2048);
                        else
                            ops_sb_add(&s, "  ds_read_b64 v[%d:%d], v%d offset:%d\n",
                                       nxt_b + (ds_idx - 4) * 2, nxt_b + (ds_idx - 4) * 2 + 1,
                                       12 + ks + 1, (ds_idx - 4) * 2048);
                        ++ds_idx;
                    }
                    if (phase == 0 && ks == 0 && (step % 4 == 1) && gl_idx < 8) {
                        if (gl_idx < 4)
                            ops_sb_add(&s, "  global_load_dwordx4 v[%d:%d], v%d, s[4:5]\n",
                                       64 + gl_idx * 4, 67 + gl_idx * 4, 1 + gl_idx);
                        else
                            ops_sb_add(&s, "  global_load_dwordx4 v[%d:%d], v%d, s[6:7]\n",
                                       80 + (gl_idx - 4) * 4, 83 + (gl_idx - 4) * 4, 1 + (gl_idx - 4));
                        ++gl_idx;
                    }
                }
            }
            if (ks < 3) ops_sb_add(&s, "  s_waitcnt lgkmcnt(0)\n");
        }
        ops_sb_add(&s, "  s_setprio 0\n");
        if (phase == 0) {
            ops_sb_add(&s,
                "  s_add_u32 s4, s4, 128\n  s_addc_u32 s5, s5, 0\n"
                "  s_add_u32 s6, s6, 128\n  s_addc_u32 s7, s7, 0\n"
                "  s_barrier\n  s_waitcnt vmcnt(0)\n");
            for (int t = 0; t < 4; ++t)
                ops_sb_add(&s, "  ds_write_b128 v5, v[%d:%d] offset:%d\n", 64 + t * 4, 67 + t * 4, t * 8192);
            for (int t = 0; t < 4; ++t)
                ops_sb_add(&s, "  ds_write_b128 v5, v[%d:%d] offset:%d\n", 80 + t * 4, 83 + t * 4, 32768 + t * 8192);
            ops_sb_add(&s,
                "  s_sub_u32 s26, s26, 1\n  s_waitcnt lgkmcnt(0)\n  s_barrier\n"
                "  s_cmp_gt_u32 s26, 0\n  s_cbranch_scc1 .Lloop\n");
        }
    }
    emit_epilogue_fp8_fast(&s, fused_bias_silu, out_f32, 15);
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 5. GPU 2:4 Structured Magnitude Pruner + FP8 E4M3FNUZ Packer ------ */
struct ka_prune_2to4 {
    uint64_t src_va;
    uint64_t dst_vals_va;
    uint64_t dst_meta_va;
    uint32_t rows;
    uint32_t cols;      /* multiple of 16 */
    uint32_t is_bf16;   /* 1 = BF16 src, 0 = FP8 src */
    float inv_scale;
};

/* Emit F32 -> FP8 E4M3FNUZ encode (v_in -> low byte of v_out, scratch v_t0..v_t3). */
static void emit_encode_fp8_e4m3fnuz(struct ops_sb *s, int v_in, int v_out,
                                     int v_t0, int v_t1, int v_t2, int v_t3) {
    /* Clamp |x| to [0, 240.0], extract sign, biased exp (e_f32 - 119), round mantissa. */
    ops_sb_add(s,
        "  v_and_b32_e32 v%d, 0x80000000, v%d\n"
        "  v_lshrrev_b32_e32 v%d, 24, v%d\n"    /* t0 = sign << 7 */
        "  v_and_b32_e32 v%d, 0x7fffffff, v%d\n" /* t1 = |x| bits */
        "  v_min_f32_e32 v%d, 0x43700000, v%d\n" /* clamp to 240.0f */
        "  ; Underflow below 2^-10 (0x3a800000) -> 0x00\n"
        "  v_cmp_le_u32_e32 vcc, 0x3a800000, v%d\n"
        "  v_cndmask_b32_e32 v%d, 0, v%d, vcc\n"
        "  ; Normal (>= 2^-7 = 0x3c000000): add rounding 0x00080000, shift >> 20, sub (119<<3)\n"
        "  v_add_u32_e32 v%d, 0x00080000, v%d\n"
        "  v_lshrrev_b32_e32 v%d, 20, v%d\n"
        "  v_subrev_u32_e32 v%d, 952, v%d\n" /* 119 * 8 = 952 */
        "  ; Subnormal (< 2^-7): mul by 2^10 (1024.0f = 0x44800000), round to u32 0..7\n"
        "  v_mul_f32_e32 v%d, 0x44800000, v%d\n"
        "  v_add_f32_e32 v%d, 0.5, v%d\n"
        "  v_cvt_u32_f32_e32 v%d, v%d\n"
        "  v_min_u32_e32 v%d, 7, v%d\n"
        "  ; Select subnormal vs normal\n"
        "  v_cmp_gt_u32_e32 vcc, 0x3c000000, v%d\n"
        "  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n"
        "  v_min_u32_e32 v%d, 0x7f, v%d\n"
        "  v_cmp_ne_u32_e32 vcc, 0, v%d\n"
        "  v_or_b32_e32 v%d, v%d, v%d\n"
        "  v_cndmask_b32_e32 v%d, 0, v%d, vcc\n",
        v_t0, v_in, v_t0, v_t0,
        v_t1, v_in, v_t1, v_t1,
        v_t1, v_t1, v_t1,
        v_t2, v_t1, v_t2, v_t2, v_t2, v_t2,
        v_t3, v_t1, v_t3, v_t3, v_t3, v_t3, v_t3, v_t3,
        v_t1, v_out, v_t2, v_t3,
        v_out, v_out, v_out,
        v_t2, v_out, v_t0, v_out, v_t2);
}

static char *gen_prune_2to4_fp8(void) {
    /* Each thread processes 1 group of 4 elements along cols (total groups = rows * (cols/4)).
     * Finds top-2 magnitudes (i0 < i1 in 0..3), stores 2 compressed FP8 bytes at
     * dst_vals[group*2 .. group*2+1], and packs 4-bit nibble (i0 | (i1 << 2)) into
     * 32-bit metadata word via 8-lane wave pack (lane%8 owns nibble 0..7 -> 1 dword/8 groups!). */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_prune_2to4_fp8\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 40\n  .sgprs 28\n  .kernarg_size 40\n  .max_workgroup_size 256\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* src=s[4:5], dst_vals=s[6:7] */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* dst_meta=s[8:9], rows=s10, cols=s11 */
        "  s_load_dwordx2 s[12:13], s[0:1], 0x20\n" /* is_bf16=s12, inv_scale=s13 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; total_groups = rows * (cols >> 2)\n"
        "  s_lshr_b32 s14, s11, 2\n  s_mul_i32 s15, s10, s14\n"
        "  s_lshl_b32 s16, s2, 8\n  v_add_u32_e32 v1, s16, v0\n" /* g = global group id */
        "  v_cmp_gt_u32_e32 vcc, s15, v1\n  s_and_saveexec_b64 s[18:19], vcc\n"
        "  s_cbranch_execz .Ldone\n"
        "  ; Load 4 elements -> f32 in v[4:7]\n"
        "  s_cmp_eq_u32 s12, 0\n  s_cbranch_scc1 .Lload_fp8\n"
        "  v_lshlrev_b32_e32 v2, 3, v1\n" /* g * 8 bytes (4 bf16) */
        "  global_load_dwordx2 v[8:9], v2, s[4:5]\n  s_waitcnt vmcnt(0)\n"
        "  v_lshlrev_b32_e32 v4, 16, v8\n  v_and_b32_e32 v5, 0xffff0000, v8\n"
        "  v_lshlrev_b32_e32 v6, 16, v9\n  v_and_b32_e32 v7, 0xffff0000, v9\n"
        "  v_mul_f32_e32 v4, s13, v4\n  v_mul_f32_e32 v5, s13, v5\n"
        "  v_mul_f32_e32 v6, s13, v6\n  v_mul_f32_e32 v7, s13, v7\n"
        "  s_branch .Lloaded\n"
        ".Lload_fp8:\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n" /* g * 4 bytes (4 fp8) */
        "  global_load_dword v8, v2, s[4:5]\n  s_waitcnt vmcnt(0)\n"
        "  v_bfe_u32 v10, v8, 0, 8\n   v_bfe_u32 v11, v8, 8, 8\n"
        "  v_bfe_u32 v12, v8, 16, 8\n  v_bfe_u32 v13, v8, 24, 8\n");
    emit_decode_fp8_e4m3fnuz(&s, 10, 4, 20, 21, 22, 23);
    emit_decode_fp8_e4m3fnuz(&s, 11, 5, 20, 21, 22, 23);
    emit_decode_fp8_e4m3fnuz(&s, 12, 6, 20, 21, 22, 23);
    emit_decode_fp8_e4m3fnuz(&s, 13, 7, 20, 21, 22, 23);
    ops_sb_add(&s,
        ".Lloaded:\n"
        "  ; Magnitudes |v[4:7]| -> v[14:17]\n"
        "  v_and_b32_e32 v14, 0x7fffffff, v4\n  v_and_b32_e32 v15, 0x7fffffff, v5\n"
        "  v_and_b32_e32 v16, 0x7fffffff, v6\n  v_and_b32_e32 v17, 0x7fffffff, v7\n"
        "  ; Find best pair (i0 < i1) among 6 pairs (0,1),(0,2),(0,3),(1,2),(1,3),(2,3) maximizing |x_i0|+|x_i1|\n"
        "  v_add_f32_e32 v18, v14, v15\n  v_mov_b32_e32 v19, 0x4\n"  /* (0,1): 0|(1<<2)=4 */
        "  v_mov_b32_e32 v20, v4\n       v_mov_b32_e32 v21, v5\n"
        "  ; (0,2): 0|(2<<2)=8\n"
        "  v_add_f32_e32 v22, v14, v16\n  v_cmp_gt_f32_e32 vcc, v22, v18\n"
        "  v_mov_b32_e32 v23, 8\n"
        "  v_cndmask_b32_e32 v18, v18, v22, vcc\n  v_cndmask_b32_e32 v19, v19, v23, vcc\n"
        "  v_cndmask_b32_e32 v20, v20, v4, vcc\n   v_cndmask_b32_e32 v21, v21, v6, vcc\n"
        "  ; (0,3): 0|(3<<2)=12\n"
        "  v_add_f32_e32 v22, v14, v17\n  v_cmp_gt_f32_e32 vcc, v22, v18\n"
        "  v_mov_b32_e32 v23, 12\n"
        "  v_cndmask_b32_e32 v18, v18, v22, vcc\n  v_cndmask_b32_e32 v19, v19, v23, vcc\n"
        "  v_cndmask_b32_e32 v20, v20, v4, vcc\n   v_cndmask_b32_e32 v21, v21, v7, vcc\n"
        "  ; (1,2): 1|(2<<2)=9\n"
        "  v_add_f32_e32 v22, v15, v16\n  v_cmp_gt_f32_e32 vcc, v22, v18\n"
        "  v_mov_b32_e32 v23, 9\n"
        "  v_cndmask_b32_e32 v18, v18, v22, vcc\n  v_cndmask_b32_e32 v19, v19, v23, vcc\n"
        "  v_cndmask_b32_e32 v20, v20, v5, vcc\n   v_cndmask_b32_e32 v21, v21, v6, vcc\n"
        "  ; (1,3): 1|(3<<2)=13\n"
        "  v_add_f32_e32 v22, v15, v17\n  v_cmp_gt_f32_e32 vcc, v22, v18\n"
        "  v_mov_b32_e32 v23, 13\n"
        "  v_cndmask_b32_e32 v18, v18, v22, vcc\n  v_cndmask_b32_e32 v19, v19, v23, vcc\n"
        "  v_cndmask_b32_e32 v20, v20, v5, vcc\n   v_cndmask_b32_e32 v21, v21, v7, vcc\n"
        "  ; (2,3): 2|(3<<2)=14\n"
        "  v_add_f32_e32 v22, v16, v17\n  v_cmp_gt_f32_e32 vcc, v22, v18\n"
        "  v_mov_b32_e32 v23, 14\n"
        "  v_cndmask_b32_e32 v18, v18, v22, vcc\n  v_cndmask_b32_e32 v19, v19, v23, vcc\n"
        "  v_cndmask_b32_e32 v20, v20, v6, vcc\n   v_cndmask_b32_e32 v21, v21, v7, vcc\n");
    emit_encode_fp8_e4m3fnuz(&s, 20, 24, 28, 29, 30, 31);
    emit_encode_fp8_e4m3fnuz(&s, 21, 25, 28, 29, 30, 31);
    ops_sb_add(&s,
        "  v_lshlrev_b32_e32 v25, 8, v25\n  v_or_b32_e32 v24, v24, v25\n"
        "  v_lshlrev_b32_e32 v2, 1, v1\n" /* g * 2 bytes */
        "  global_store_short v2, v24, s[6:7]\n"
        "  ; Pack 2 consecutive 4-bit nibbles (even lane + odd lane) into 1 metadata byte using ds_bpermute\n"
        "  v_and_b32_e32 v26, 63, v0\n  v_xor_b32_e32 v27, 1, v26\n  v_lshlrev_b32_e32 v27, 2, v27\n"
        "  ds_bpermute_b32 v28, v27, v19\n  s_waitcnt lgkmcnt(0)\n"
        "  v_lshlrev_b32_e32 v28, 4, v28\n  v_or_b32_e32 v28, v19, v28\n"
        "  ; Even lanes write 1 byte at dst_meta[g >> 1]\n"
        "  v_and_b32_e32 v29, 1, v1\n  v_cmp_eq_u32_e32 vcc, 0, v29\n"
        "  s_and_saveexec_b64 s[20:21], vcc\n"
        "  v_lshrrev_b32_e32 v30, 1, v1\n"
        "  global_store_byte v30, v28, s[8:9]\n"
        "  s_mov_b64 exec, s[20:21]\n"
        "  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 6. General 2:4 Sparse FP8 GEMM (arbitrary M, N, K%4==0) ----------- */
struct ka_gemm_sp8 {
    uint64_t a_va;
    uint64_t b_comp_va;
    uint64_t c_va;
    uint64_t bias_va;
    uint64_t meta_va;
    uint32_t m, n, k;
    float scale_ab;
    uint32_t flags;
    uint32_t pad[2];
};

static char *gen_gemm_sparse_fp8_gen(void) {
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_gemm_sp8_gen\n"
        "  .wave64\n  .workgroup_id x y\n"
        "  .vgprs 36\n  .sgprs 40\n  .kernarg_size 64\n  .max_workgroup_size 256\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* A=s[4:5], B_comp=s[6:7] */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* C=s[8:9], bias=s[10:11] */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* meta=s[12:13], M=s14, N=s15 */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x30\n" /* K=s16, scale=s17, flags=s18 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  v_lshrrev_b32_e32 v1, 4, v0\n  v_and_b32_e32 v2, 15, v0\n"
        "  s_lshl_b32 s20, s3, 4\n  s_lshl_b32 s21, s2, 4\n"
        "  v_add_u32_e32 v1, s20, v1\n  v_add_u32_e32 v2, s21, v2\n"
        "  v_cmp_gt_u32_e32 vcc, s14, v1\n  s_and_saveexec_b64 s[22:23], vcc\n"
        "  v_cmp_gt_u32_e32 vcc, s15, v2\n  s_and_b64 exec, exec, vcc\n"
        "  s_cbranch_execz .Ldone\n"
        "  s_lshr_b32 s24, s16, 1\n" /* K/2 */
        "  s_lshr_b32 s25, s16, 3\n" /* K/8 */
        "  v_mov_b32_e32 v10, s16\n  v_mul_lo_u32 v3, v1, v10\n" /* A base */
        "  v_mov_b32_e32 v10, s24\n  v_mul_lo_u32 v4, v2, v10\n" /* B_comp base */
        "  v_mov_b32_e32 v10, s25\n  v_mul_lo_u32 v5, v2, v10\n" /* meta base */
        "  v_mov_b32_e32 v6, 0\n" /* acc */
        "  s_mov_b32 s26, 0\n"    /* g = 0 .. K/4 - 1 */
        "  s_lshr_b32 s27, s16, 2\n"
        ".Lgloop:\n"
        "  s_cmp_lt_u32 s26, s27\n  s_cbranch_scc0 .Lgdone\n"
        "  ; Read 2 compressed FP8 bytes from B_comp[row, g*2..g*2+1]\n"
        "  global_load_ushort v7, v4, s[6:7]\n"
        "  ; Read metadata nibble at meta[row, g>>1]\n"
        "  s_lshr_b32 s28, s26, 1\n  v_add_u32_e32 v8, s28, v5\n"
        "  global_load_ubyte v9, v8, s[12:13]\n"
        "  s_waitcnt vmcnt(0)\n"
        "  s_and_b32 s29, s26, 1\n  s_lshl_b32 s29, s29, 2\n"
        "  v_lshrrev_b32_e32 v9, s29, v9\n"
        "  v_and_b32_e32 v10, 3, v9\n" /* i0 */
        "  v_bfe_u32 v11, v9, 2, 2\n"  /* i1 */
        "  v_add_u32_e32 v12, v3, v10\n  v_add_u32_e32 v13, v3, v11\n"
        "  global_load_ubyte v14, v12, s[4:5]\n"
        "  global_load_ubyte v15, v13, s[4:5]\n"
        "  s_waitcnt vmcnt(0)\n"
        "  v_and_b32_e32 v16, 0xff, v7\n  v_bfe_u32 v17, v7, 8, 8\n");
    emit_decode_fp8_e4m3fnuz(&s, 14, 18, 24, 25, 26, 27);
    emit_decode_fp8_e4m3fnuz(&s, 16, 19, 24, 25, 26, 27);
    emit_decode_fp8_e4m3fnuz(&s, 15, 20, 24, 25, 26, 27);
    emit_decode_fp8_e4m3fnuz(&s, 17, 21, 24, 25, 26, 27);
    ops_sb_add(&s,
        "  v_fma_f32 v6, v18, v19, v6\n  v_fma_f32 v6, v20, v21, v6\n"
        "  v_add_u32_e32 v3, 4, v3\n  v_add_u32_e32 v4, 2, v4\n"
        "  s_add_u32 s26, s26, 1\n  s_branch .Lgloop\n"
        ".Lgdone:\n"
        "  v_mul_f32_e32 v6, s17, v6\n"
        "  s_and_b32 s30, s18, 64\n  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc1 .Lnb\n"
        "  v_lshlrev_b32_e32 v8, 2, v2\n  global_load_dword v9, v8, s[10:11]\n  s_waitcnt vmcnt(0)\n"
        "  v_add_f32_e32 v6, v6, v9\n"
        ".Lnb:\n  s_lshr_b32 s31, s18, 4\n  s_and_b32 s31, s31, 3\n");
    emit_scalar_epilogue(&s, 6, 31, 24, 25, "gsp8");
    ops_sb_add(&s,
        "  v_mov_b32_e32 v10, s15\n  v_mul_lo_u32 v11, v1, v10\n  v_add_u32_e32 v11, v11, v2\n"
        "  s_and_b32 s32, s18, 4\n  s_cmp_eq_u32 s32, 0\n  s_cbranch_scc0 .Ls16\n"
        "  v_lshlrev_b32_e32 v12, 2, v11\n  global_store_dword v12, v6, s[8:9]\n  s_branch .Lwe\n"
        ".Ls16:\n"
        "  v_lshrrev_b32_e32 v14, 16, v6\n  v_and_b32_e32 v14, 1, v14\n"
        "  v_add_u32_e32 v14, 0x7fff, v14\n  v_add_u32_e32 v6, v6, v14\n"
        "  v_lshrrev_b32_e32 v6, 16, v6\n"
        "  v_lshlrev_b32_e32 v12, 1, v11\n  global_store_short v12, v6, s[8:9]\n"
        ".Lwe:\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 7. High-speed 8-wave 256x256x128 2:4 Sparse FP8 SMFMAC (1,648 eff TF/s) ---- */
static char *gen_gemm_sparse_fp8_fast(int fused_bias_silu, int out_f32) {
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel %s\n"
        "  .wave64\n  .workgroup_id x y\n"
        "  .vgprs 128\n  .accvgprs 128\n  .sgprs 52\n  .lds 57344\n"
        "  .kernarg_size 64\n  .max_workgroup_size 512\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n"
        "  s_load_dwordx2 s[16:17], s[0:1], 0x30\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshl_b32 s18, s3, 8\n  s_lshl_b32 s19, s2, 8\n"
        "  s_mov_b32 s20, s16\n  s_lshr_b32 s28, s16, 1\n  s_lshr_b32 s29, s16, 3\n"
        "  s_lshl_b32 s21, s15, %d\n"
        "  s_mul_i32 s22, s18, s20\n  s_mul_hi_u32 s23, s18, s20\n"
        "  s_add_u32 s4, s4, s22\n    s_addc_u32 s5, s5, s23\n"
        "  s_mul_i32 s22, s19, s28\n  s_mul_hi_u32 s23, s19, s28\n"
        "  s_add_u32 s6, s6, s22\n    s_addc_u32 s7, s7, s23\n"
        "  s_mul_i32 s22, s19, s29\n  s_mul_hi_u32 s23, s19, s29\n"
        "  s_add_u32 s12, s12, s22\n  s_addc_u32 s13, s13, s23\n"
        "  s_mul_i32 s22, s18, s21\n  s_mul_hi_u32 s23, s18, s21\n"
        "  s_lshl_b32 s24, s19, %d\n"
        "  s_add_u32 s22, s22, s24\n  s_addc_u32 s23, s23, 0\n"
        "  s_add_u32 s8, s8, s22\n    s_addc_u32 s9, s9, s23\n",
        out_f32 ? "ops_gemm_sp8_fast_f32"
                : (fused_bias_silu ? "ops_gemm_sp8_fast_bs" : "ops_gemm_sp8_fast"),
        out_f32 ? 2 : 1, out_f32 ? 2 : 1);
    ops_sb_add(&s,
        "  s_lshl_b32 s24, s19, 2\n"
        "  s_add_u32 s10, s10, s24\n  s_addc_u32 s11, s11, 0\n"
        "  v_lshrrev_b32_e32 v114, 3, v0\n  v_and_b32_e32 v115, 7, v0\n"
        "  v_mov_b32_e32 v116, s20\n  v_mul_lo_u32 v1, v114, v116\n"
        "  v_lshlrev_b32_e32 v117, 4, v115\n  v_add_u32_e32 v1, v1, v117\n"
        "  s_lshl_b32 s25, s20, 6\n"
        "  v_add_u32_e32 v2, s25, v1\n  v_add_u32_e32 v3, s25, v2\n  v_add_u32_e32 v4, s25, v3\n"
        "  v_and_b32_e32 v116, 7, v114\n  v_xor_b32_e32 v116, v115, v116\n"
        "  v_lshlrev_b32_e32 v116, 4, v116\n  v_lshlrev_b32_e32 v8, 7, v114\n"
        "  v_add_u32_e32 v8, v8, v116\n"
        "  v_lshrrev_b32_e32 v114, 2, v0\n  v_and_b32_e32 v115, 3, v0\n"
        "  v_mov_b32_e32 v116, s28\n  v_mul_lo_u32 v5, v114, v116\n"
        "  v_lshlrev_b32_e32 v117, 4, v115\n  v_add_u32_e32 v5, v5, v117\n"
        "  s_lshl_b32 s25, s28, 7\n  v_add_u32_e32 v6, s25, v5\n"
        "  v_lshrrev_b32_e32 v116, 1, v114\n  v_and_b32_e32 v116, 3, v116\n"
        "  v_xor_b32_e32 v116, v115, v116\n  v_lshlrev_b32_e32 v116, 4, v116\n"
        "  v_lshlrev_b32_e32 v9, 6, v114\n  v_add_u32_e32 v9, v9, v116\n"
        "  v_add_u32_e32 v9, 0x8000, v9\n"
        "  v_lshrrev_b32_e32 v114, 1, v0\n  v_and_b32_e32 v115, 1, v0\n"
        "  v_mov_b32_e32 v116, s29\n  v_mul_lo_u32 v7, v114, v116\n"
        "  v_lshlrev_b32_e32 v117, 3, v115\n  v_add_u32_e32 v7, v7, v117\n"
        "  v_lshlrev_b32_e32 v10, 4, v114\n  v_add_u32_e32 v10, v10, v117\n"
        "  v_add_u32_e32 v10, 0xC000, v10\n"
        "  v_and_b32_e32 v114, 15, v0\n"
        "  v_and_b32_e32 v115, 63, v0\n  v_lshrrev_b32_e32 v115, 4, v115\n"
        "  v_lshrrev_b32_e32 v116, 6, v0\n"
        "  v_lshrrev_b32_e32 v117, 1, v116\n  v_lshlrev_b32_e32 v117, 13, v117\n"
        "  v_and_b32_e32 v118, 1, v116\n      v_lshlrev_b32_e32 v119, 13, v118\n"
        "  v_add_u32_e32 v119, 0x8000, v119\n"
        "  v_lshlrev_b32_e32 v120, 11, v118\n v_add_u32_e32 v120, 0xC000, v120\n"
        "  v_and_b32_e32 v121, 7, v114\n  v_lshlrev_b32_e32 v122, 7, v114\n"
        "  v_xor_b32_e32 v123, v115, v121\n  v_lshlrev_b32_e32 v123, 4, v123\n"
        "  v_add_u32_e32 v11, v122, v123\n   v_add_u32_e32 v11, v11, v117\n"
        "  v_or_b32_e32 v123, 4, v115\n      v_xor_b32_e32 v123, v123, v121\n"
        "  v_lshlrev_b32_e32 v123, 4, v123\n"
        "  v_add_u32_e32 v12, v122, v123\n   v_add_u32_e32 v12, v12, v117\n"
        "  v_lshrrev_b32_e32 v121, 1, v114\n  v_and_b32_e32 v121, 3, v121\n"
        "  v_lshrrev_b32_e32 v122, 1, v115\n"
        "  v_and_b32_e32 v123, 1, v115\n      v_lshlrev_b32_e32 v123, 3, v123\n"
        "  v_lshlrev_b32_e32 v124, 6, v114\n  v_add_u32_e32 v124, v124, v123\n"
        "  v_xor_b32_e32 v125, v122, v121\n   v_lshlrev_b32_e32 v125, 4, v125\n"
        "  v_add_u32_e32 v13, v124, v125\n    v_add_u32_e32 v13, v13, v119\n"
        "  v_or_b32_e32 v125, 2, v122\n       v_xor_b32_e32 v125, v125, v121\n"
        "  v_lshlrev_b32_e32 v125, 4, v125\n"
        "  v_add_u32_e32 v14, v124, v125\n    v_add_u32_e32 v14, v14, v119\n"
        "  v_lshlrev_b32_e32 v124, 4, v114\n  v_lshlrev_b32_e32 v125, 2, v115\n"
        "  v_add_u32_e32 v15, v124, v125\n    v_add_u32_e32 v15, v15, v120\n");
    for (int a = 0; a < 128; ++a) ops_sb_add(&s, "  v_accvgpr_write_b32 a%d, 0\n", a);
    for (int t = 0; t < 4; ++t)
        ops_sb_add(&s, "  global_load_dwordx4 v[%d:%d], v%d, s[4:5]\n", 88 + t * 4, 91 + t * 4, 1 + t);
    ops_sb_add(&s,
        "  global_load_dwordx4 v[104:107], v5, s[6:7]\n"
        "  global_load_dwordx4 v[108:111], v6, s[6:7]\n"
        "  global_load_dwordx2 v[112:113], v7, s[12:13]\n"
        "  s_add_u32 s4, s4, 128\n  s_addc_u32 s5, s5, 0\n"
        "  s_add_u32 s6, s6, 64\n   s_addc_u32 s7, s7, 0\n"
        "  s_add_u32 s12, s12, 16\n s_addc_u32 s13, s13, 0\n"
        "  s_lshr_b32 s26, s16, 7\n s_sub_u32 s26, s26, 1\n"
        "  s_waitcnt vmcnt(0)\n");
    for (int t = 0; t < 4; ++t)
        ops_sb_add(&s, "  ds_write_b128 v8, v[%d:%d] offset:%d\n", 88 + t * 4, 91 + t * 4, t * 8192);
    ops_sb_add(&s,
        "  ds_write_b128 v9, v[104:107] offset:0\n"
        "  ds_write_b128 v9, v[108:111] offset:8192\n"
        "  ds_write_b64  v10, v[112:113] offset:0\n"
        "  s_waitcnt lgkmcnt(0)\n  s_barrier\n"
        "  s_cmp_eq_u32 s26, 0\n  s_cbranch_scc1 .Lepilogue\n.Lloop:\n");
    for (int phase = 0; phase < 2; ++phase) {
        if (phase == 1) ops_sb_add(&s, ".Lepilogue:\n");
        for (int mi = 0; mi < 4; ++mi)
            ops_sb_add(&s, "  ds_read_b128 v[%d:%d], v11 offset:%d\n", 16 + mi * 4, 19 + mi * 4, mi * 2048);
        for (int ni = 0; ni < 8; ++ni)
            ops_sb_add(&s, "  ds_read_b64 v[%d:%d], v13 offset:%d\n", 32 + ni * 2, 33 + ni * 2, ni * 1024);
        for (int ni = 0; ni < 8; ++ni)
            ops_sb_add(&s, "  ds_read_b32 v%d, v15 offset:%d\n", 80 + ni, ni * 256);
        ops_sb_add(&s, "  s_waitcnt lgkmcnt(0)\n  s_setprio 1\n");
        for (int ks = 0; ks < 2; ++ks) {
            int cur_a = ks ? 48 : 16, cur_b = ks ? 64 : 32;
            int ds_idx = 0, gl_idx = 0;
            for (int mi = 0; mi < 4; ++mi) {
                for (int ni = 0; ni < 8; ++ni) {
                    int step = mi * 8 + ni, acc = step * 4;
                    ops_sb_add(&s, "  v_smfmac_f32_16x16x64_fp8_fp8 a[%d:%d], v[%d:%d], v[%d:%d], v%d abid:%d\n",
                               acc, acc + 3, cur_b + ni * 2, cur_b + ni * 2 + 1,
                               cur_a + mi * 4, cur_a + mi * 4 + 3, 80 + ni, ks);
                    if (ks == 0 && (step % 2 == 0) && ds_idx < 12) {
                        if (ds_idx < 4)
                            ops_sb_add(&s, "  ds_read_b128 v[%d:%d], v12 offset:%d\n",
                                       48 + ds_idx * 4, 51 + ds_idx * 4, ds_idx * 2048);
                        else
                            ops_sb_add(&s, "  ds_read_b64 v[%d:%d], v14 offset:%d\n",
                                       64 + (ds_idx - 4) * 2, 65 + (ds_idx - 4) * 2, (ds_idx - 4) * 1024);
                        ++ds_idx;
                    }
                    if (phase == 0 && ks == 0 && (step % 4 == 1) && gl_idx < 7) {
                        if (gl_idx < 4)
                            ops_sb_add(&s, "  global_load_dwordx4 v[%d:%d], v%d, s[4:5]\n",
                                       88 + gl_idx * 4, 91 + gl_idx * 4, 1 + gl_idx);
                        else if (gl_idx == 4)
                            ops_sb_add(&s, "  global_load_dwordx4 v[104:107], v5, s[6:7]\n");
                        else if (gl_idx == 5)
                            ops_sb_add(&s, "  global_load_dwordx4 v[108:111], v6, s[6:7]\n");
                        else
                            ops_sb_add(&s, "  global_load_dwordx2 v[112:113], v7, s[12:13]\n");
                        ++gl_idx;
                    }
                }
            }
            if (ks == 0) ops_sb_add(&s, "  s_waitcnt lgkmcnt(0)\n");
        }
        ops_sb_add(&s, "  s_setprio 0\n");
        if (phase == 0) {
            ops_sb_add(&s,
                "  s_add_u32 s4, s4, 128\n  s_addc_u32 s5, s5, 0\n"
                "  s_add_u32 s6, s6, 64\n   s_addc_u32 s7, s7, 0\n"
                "  s_add_u32 s12, s12, 16\n s_addc_u32 s13, s13, 0\n"
                "  s_barrier\n  s_waitcnt vmcnt(0)\n");
            for (int t = 0; t < 4; ++t)
                ops_sb_add(&s, "  ds_write_b128 v8, v[%d:%d] offset:%d\n", 88 + t * 4, 91 + t * 4, t * 8192);
            ops_sb_add(&s,
                "  ds_write_b128 v9, v[104:107] offset:0\n"
                "  ds_write_b128 v9, v[108:111] offset:8192\n"
                "  ds_write_b64  v10, v[112:113] offset:0\n"
                "  s_sub_u32 s26, s26, 1\n  s_waitcnt lgkmcnt(0)\n  s_barrier\n"
                "  s_cmp_gt_u32 s26, 0\n  s_cbranch_scc1 .Lloop\n");
        }
    }
    emit_epilogue_fp8_fast(&s, fused_bias_silu, out_f32, 17);
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 8. Zero-CPU-Sync GPU Token-to-Expert Planner (3-stage) ------------ */
struct ka_moe_plan {
    uint64_t topk_ids_va;
    uint64_t topk_weights_va;
    uint64_t expert_counts_va;
    uint64_t expert_offsets_va;
    uint64_t sorted_tokens_va;
    uint64_t sorted_slots_va;
    uint64_t sorted_weights_va;
    uint32_t total_slots;
    uint32_t top_k;
    uint32_t num_experts;
    uint32_t has_weights;
};

static const char k_moe_plan_hist_src[] =
    ".target gfx942\n.kernel ops_moe_plan_hist\n"
    "  .wave64\n  .workgroup_id x\n"
    "  .vgprs 10\n  .sgprs 28\n  .kernarg_size 72\n  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* ids=s[4:5], w=s[6:7] */
    "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* counts=s[8:9], offsets=s[10:11] */
    "  s_load_dwordx4 s[12:15], s[0:1], 0x38\n" /* total_slots=s12, top_k=s13, E=s14 */
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s16, s2, 8\n  v_add_u32_e32 v1, s16, v0\n"
    "  v_cmp_gt_u32_e32 vcc, s12, v1\n  s_and_saveexec_b64 s[18:19], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  v_lshlrev_b32_e32 v2, 2, v1\n"
    "  global_load_dword v3, v2, s[4:5]\n  s_waitcnt vmcnt(0)\n"
    "  v_cmp_gt_u32_e32 vcc, s14, v3\n  s_and_b64 exec, exec, vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  v_lshlrev_b32_e32 v4, 2, v3\n"
    "  v_mov_b32_e32 v5, 1\n"
    "  global_atomic_add v4, v5, s[8:9]\n"
    "  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

/* Single-thread exclusive prefix scan on expert_counts[0..E-1] -> expert_offsets[0..E],
 * and resets expert_counts[e] = 0 so Scatter increments it back to exact count[e]! */
static const char k_moe_plan_scan_src[] =
    ".target gfx942\n.kernel ops_moe_plan_scan\n"
    "  .wave64\n  .workgroup_id x\n"
    "  .vgprs 10\n  .sgprs 28\n  .kernarg_size 72\n  .max_workgroup_size 64\n"
    "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* counts=s[8:9], offsets=s[10:11] */
    "  s_load_dwordx4 s[12:15], s[0:1], 0x38\n" /* E=s14 */
    "  s_waitcnt lgkmcnt(0)\n"
    "  v_cmp_eq_u32_e32 vcc, 0, v0\n  s_and_saveexec_b64 s[18:19], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  v_mov_b32_e32 v1, 0\n" /* running sum */
    "  v_mov_b32_e32 v2, 0\n" /* byte off */
    "  v_mov_b32_e32 v3, 0\n" /* zero */
    "  s_mov_b32 s16, 0\n"
    ".Lloop:\n"
    "  s_cmp_lt_u32 s16, s14\n  s_cbranch_scc0 .Ltail\n"
    "  global_load_dword v4, v2, s[8:9]\n  s_waitcnt vmcnt(0)\n"
    "  global_store_dword v2, v1, s[10:11]\n"
    "  global_store_dword v2, v3, s[8:9]\n"
    "  v_add_u32_e32 v1, v1, v4\n"
    "  v_add_u32_e32 v2, 4, v2\n"
    "  s_add_u32 s16, s16, 1\n  s_branch .Lloop\n"
    ".Ltail:\n"
    "  global_store_dword v2, v1, s[10:11]\n"
    "  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

static const char k_moe_plan_scatter_src[] =
    ".target gfx942\n.kernel ops_moe_plan_scatter\n"
    "  .wave64\n  .workgroup_id x\n"
    "  .vgprs 16\n  .sgprs 36\n  .kernarg_size 72\n  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* ids=s[4:5], w=s[6:7] */
    "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* counts=s[8:9], offsets=s[10:11] */
    "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* sorted_tok=s[12:13], sorted_slots=s[14:15] */
    "  s_load_dwordx2 s[16:17], s[0:1], 0x30\n" /* sorted_w=s[16:17] */
    "  s_load_dwordx4 s[20:23], s[0:1], 0x38\n" /* total_slots=s20, top_k=s21, E=s22, has_w=s23 */
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s24, s2, 8\n  v_add_u32_e32 v1, s24, v0\n" /* flat slot s */
    "  v_cmp_gt_u32_e32 vcc, s20, v1\n  s_and_saveexec_b64 s[26:27], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  v_lshlrev_b32_e32 v2, 2, v1\n"
    "  global_load_dword v3, v2, s[4:5]\n  s_waitcnt vmcnt(0)\n" /* e = topk_ids[s] */
    "  v_cmp_gt_u32_e32 vcc, s22, v3\n  s_and_b64 exec, exec, vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  v_lshlrev_b32_e32 v4, 2, v3\n"
    "  global_load_dword v5, v4, s[10:11]\n" /* base = expert_offsets[e] */
    "  v_mov_b32_e32 v6, 1\n"
    "  global_atomic_add v7, v4, v6, s[8:9] sc0\n" /* local_pos = atomicAdd(&counts[e], 1) */
    "  s_waitcnt vmcnt(0)\n"
    "  v_add_u32_e32 v8, v5, v7\n  v_lshlrev_b32_e32 v8, 2, v8\n" /* dst byte off */
    "  ; Compute tok = slot / top_k via integer division loop (top_k <= 16, fast rcp + fixup)\n"
    "  v_cvt_f32_u32_e32 v9, v1\n  v_mov_b32_e32 v10, s21\n  v_cvt_f32_u32_e32 v10, v10\n"
    "  v_rcp_f32_e32 v10, v10\n  s_nop 0\n"
    "  v_mul_f32_e32 v9, v9, v10\n  v_cvt_u32_f32_e32 v9, v9\n"
    "  v_mov_b32_e32 v11, s21\n  v_mul_lo_u32 v12, v9, v11\n"
    "  v_cmp_gt_u32_e32 vcc, v12, v1\n  v_subrev_u32_e32 v13, 1, v9\n"
    "  v_cndmask_b32_e32 v9, v9, v13, vcc\n"
    "  v_mul_lo_u32 v12, v9, v11\n  v_add_u32_e32 v12, v12, v11\n"
    "  v_cmp_le_u32_e32 vcc, v12, v1\n  v_add_u32_e32 v13, 1, v9\n"
    "  v_cndmask_b32_e32 v9, v9, v13, vcc\n"
    "  global_store_dword v8, v9, s[12:13]\n"
    "  global_store_dword v8, v1, s[14:15]\n"
    "  s_cmp_eq_u32 s23, 0\n  s_cbranch_scc1 .Lwait\n"
    "  global_load_dword v14, v2, s[6:7]\n  s_waitcnt vmcnt(0)\n"
    "  global_store_dword v8, v14, s[16:17]\n"
    ".Lwait:\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

/* ---- 9. Grouped MoE GEMM + Fused LoRA A/B (zero CPU sync!) ------------- */
struct ka_moe_gemm {
    uint64_t x_va;
    uint64_t w_va;
    uint64_t lora_a_va;
    uint64_t lora_b_va;
    uint64_t offsets_va;
    uint64_t sorted_tok_va;
    uint64_t y_va;
    uint32_t total_slots;
    uint32_t num_experts;
    uint32_t n;
    uint32_t k;
    uint32_t lora_rank;
    float lora_scale;
    uint32_t flags; /* bit0: x_bf16, bit1: y_bf16 */
    uint32_t pad;
};

static char *gen_moe_grouped_gemm(void) {
    /* Grid = {ceil(N/64), total_slots, 1}, WG = {64, 1, 1} (1 wave64 per (slot, 64 output cols)).
     * Finds owning expert e via linear/binary scan of expert_offsets[0..E], reads
     * tok = sorted_tokens[slot], computes base dot x[tok] @ W[e, col]^T, AND when
     * lora_rank > 0 computes h_r = x[tok] @ A[e, r]^T into LDS[0..R-1] (wave-cooperative!)
     * then adds lora_scale * sum_r h_r * B[e, col, r]! Zero [total_slots, R] HBM traffic! */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_moe_grouped_gemm\n"
        "  .wave64\n  .workgroup_id x y\n"
        "  .vgprs 32\n  .sgprs 48\n  .lds 1024\n" /* up to R=256 f32 in LDS! */
        "  .kernarg_size 88\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* x=s[4:5], w=s[6:7] */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* lora_a=s[8:9], lora_b=s[10:11] */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* offsets=s[12:13], sorted_tok=s[14:15] */
        "  s_load_dwordx2 s[16:17], s[0:1], 0x30\n" /* y=s[16:17] */
        "  s_load_dwordx4 s[20:23], s[0:1], 0x38\n" /* total_slots=s20, E=s21, N=s22, K=s23 */
        "  s_load_dwordx4 s[24:27], s[0:1], 0x48\n" /* R=s24, lora_scale=s25, flags=s26 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; slot = wgid_y (s3); find expert e such that offsets[e] <= slot < offsets[e+1]\n"
        "  s_mov_b32 s28, 0\n" /* e = 0 */
        ".Lfind_e:\n"
        "  s_add_u32 s29, s28, 1\n  s_lshl_b32 s30, s29, 2\n"
        "  s_load_dword s31, s[12:13], s30\n  s_waitcnt lgkmcnt(0)\n"
        "  s_cmp_lt_u32 s3, s31\n  s_cbranch_scc1 .Lfound_e\n"
        "  s_mov_b32 s28, s29\n  s_cmp_lt_u32 s28, s21\n  s_cbranch_scc1 .Lfind_e\n"
        "  s_endpgm\n"
        ".Lfound_e:\n"
        "  s_mov_b32 s30, s3\n"
        "  s_and_b32 s31, s26, 4\n  s_cmp_eq_u32 s31, 0\n  s_cbranch_scc1 .Ltok_ok\n"
        "  s_lshl_b32 s29, s3, 2\n  s_load_dword s30, s[14:15], s29\n  s_waitcnt lgkmcnt(0)\n"
        ".Ltok_ok:\n"
        "  ; Advance x to x[tok, 0]\n"
        "  s_and_b32 s31, s26, 1\n" /* x_bf16 */
        "  s_cmp_eq_u32 s31, 0\n  s_cbranch_scc0 .Lx_is_16\n"
        "  s_lshl_b32 s32, s23, 2\n  s_branch .Lx_str_ok\n"
        ".Lx_is_16:\n  s_lshl_b32 s32, s23, 1\n"
        ".Lx_str_ok:\n"
        "  s_mul_i32 s33, s30, s32\n  s_mul_hi_u32 s34, s30, s32\n"
        "  s_add_u32 s4, s4, s33\n  s_addc_u32 s5, s5, s34\n"
        "  ; Advance W to W[e, 0, 0] (BF16: e * N * K * 2)\n"
        "  s_mul_i32 s33, s22, s23\n  s_lshl_b32 s33, s33, 1\n"
        "  s_mul_i32 s34, s28, s33\n  s_mul_hi_u32 s35, s28, s33\n"
        "  s_add_u32 s6, s6, s34\n  s_addc_u32 s7, s7, s35\n"
        "  ; If R > 0, compute h[r] = dot(x[tok], A[e, r]) into LDS[r*4] (wave lanes compute r in parallel!)\n"
        "  s_cmp_eq_u32 s24, 0\n  s_cbranch_scc1 .Lno_lora_a\n"
        "  s_mul_i32 s33, s24, s23\n  s_lshl_b32 s33, s33, 1\n"
        "  s_mul_i32 s34, s28, s33\n  s_mul_hi_u32 s35, s28, s33\n"
        "  s_add_u32 s8, s8, s34\n  s_addc_u32 s9, s9, s35\n"
        "  ; Each lane r_idx = v0 (for r_idx < R, supports R <= 64) computes dot(x, A[e, r_idx])\n"
        "  v_cmp_gt_u32_e32 vcc, s24, v0\n  s_and_saveexec_b64 s[36:37], vcc\n"
        "  v_mov_b32_e32 v1, 0\n" /* acc_r */
        "  v_mov_b32_e32 v2, s23\n  v_mul_lo_u32 v2, v0, v2\n  v_lshlrev_b32_e32 v2, 1, v2\n" /* A off */
        "  v_mov_b32_e32 v3, 0\n" /* x off */
        "  s_mov_b32 s38, 0\n"
        ".Llora_ak:\n"
        "  s_cmp_lt_u32 s38, s23\n  s_cbranch_scc0 .Llora_ak_done\n"
        "  global_load_ushort v4, v2, s[8:9]\n"
        "  s_cmp_eq_u32 s31, 0\n  s_cbranch_scc0 .Llax16\n"
        "  global_load_dword v5, v3, s[4:5]\n  s_waitcnt vmcnt(0)\n  v_add_u32_e32 v3, 4, v3\n  s_branch .Llax_ok\n"
        ".Llax16:\n"
        "  global_load_ushort v5, v3, s[4:5]\n  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v5, 16, v5\n  v_add_u32_e32 v3, 2, v3\n"
        ".Llax_ok:\n"
        "  v_lshlrev_b32_e32 v4, 16, v4\n  v_fma_f32 v1, v4, v5, v1\n"
        "  v_add_u32_e32 v2, 2, v2\n  s_add_u32 s38, s38, 1\n  s_branch .Llora_ak\n"
        ".Llora_ak_done:\n"
        "  v_lshlrev_b32_e32 v6, 2, v0\n  ds_write_b32 v6, v1\n"
        "  s_mov_b64 exec, s[36:37]\n  s_waitcnt lgkmcnt(0)\n"
        ".Lno_lora_a:\n");
    ops_sb_add(&s,
        "  ; Output column col = wgid_x * 64 + lane\n"
        "  s_lshl_b32 s33, s2, 6\n  v_add_u32_e32 v1, s33, v0\n"
        "  v_cmp_gt_u32_e32 vcc, s22, v1\n  s_and_saveexec_b64 s[36:37], vcc\n"
        "  s_cbranch_execz .Ldone\n"
        "  ; Base GEMV: acc = dot(x[tok], W[e, col])\n"
        "  v_mov_b32_e32 v2, s23\n  v_mul_lo_u32 v2, v1, v2\n  v_lshlrev_b32_e32 v2, 1, v2\n"
        "  v_mov_b32_e32 v3, 0\n  v_mov_b32_e32 v7, 0\n"
        "  s_mov_b32 s38, 0\n"
        ".Lw_kloop:\n"
        "  s_cmp_lt_u32 s38, s23\n  s_cbranch_scc0 .Lw_kdone\n"
        "  global_load_ushort v4, v2, s[6:7]\n"
        "  s_cmp_eq_u32 s31, 0\n  s_cbranch_scc0 .Lwx16\n"
        "  global_load_dword v5, v3, s[4:5]\n  s_waitcnt vmcnt(0)\n  v_add_u32_e32 v3, 4, v3\n  s_branch .Lwx_ok\n"
        ".Lwx16:\n"
        "  global_load_ushort v5, v3, s[4:5]\n  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v5, 16, v5\n  v_add_u32_e32 v3, 2, v3\n"
        ".Lwx_ok:\n"
        "  v_lshlrev_b32_e32 v4, 16, v4\n  v_fma_f32 v7, v4, v5, v7\n"
        "  v_add_u32_e32 v2, 2, v2\n  s_add_u32 s38, s38, 1\n  s_branch .Lw_kloop\n"
        ".Lw_kdone:\n"
        "  ; Fused LoRA B: acc += lora_scale * dot(h[0..R-1], B[e, col, 0..R-1])\n"
        "  s_cmp_eq_u32 s24, 0\n  s_cbranch_scc1 .Lstore_y\n"
        "  s_mul_i32 s33, s22, s24\n  s_lshl_b32 s33, s33, 1\n"
        "  s_mul_i32 s34, s28, s33\n  s_mul_hi_u32 s35, s28, s33\n"
        "  s_add_u32 s10, s10, s34\n  s_addc_u32 s11, s11, s35\n"
        "  v_mov_b32_e32 v2, s24\n  v_mul_lo_u32 v2, v1, v2\n  v_lshlrev_b32_e32 v2, 1, v2\n"
        "  v_mov_b32_e32 v8, 0\n  v_mov_b32_e32 v9, 0\n  s_mov_b32 s38, 0\n"
        ".Llora_br:\n"
        "  s_cmp_lt_u32 s38, s24\n  s_cbranch_scc0 .Llora_bdone\n"
        "  global_load_ushort v4, v2, s[10:11]\n  ds_read_b32 v5, v8\n"
        "  s_waitcnt vmcnt(0) lgkmcnt(0)\n"
        "  v_lshlrev_b32_e32 v4, 16, v4\n  v_fma_f32 v9, v4, v5, v9\n"
        "  v_add_u32_e32 v2, 2, v2\n  v_add_u32_e32 v8, 4, v8\n"
        "  s_add_u32 s38, s38, 1\n  s_branch .Llora_br\n"
        ".Llora_bdone:\n"
        "  v_mul_f32_e32 v9, s25, v9\n  v_add_f32_e32 v7, v7, v9\n"
        ".Lstore_y:\n"
        "  ; Store y[slot, col]\n"
        "  s_mul_i32 s33, s3, s22\n"
        "  s_and_b32 s34, s26, 2\n  s_cmp_eq_u32 s34, 0\n  s_cbranch_scc0 .Ly16\n"
        "  s_lshl_b32 s33, s33, 2\n  s_add_u32 s16, s16, s33\n  s_addc_u32 s17, s17, 0\n"
        "  v_lshlrev_b32_e32 v10, 2, v1\n  global_store_dword v10, v7, s[16:17]\n  s_branch .Lwait\n"
        ".Ly16:\n"
        "  s_lshl_b32 s33, s33, 1\n  s_add_u32 s16, s16, s33\n  s_addc_u32 s17, s17, 0\n"
        "  v_lshrrev_b32_e32 v11, 16, v7\n  v_and_b32_e32 v11, 1, v11\n"
        "  v_add_u32_e32 v11, 0x7fff, v11\n  v_add_u32_e32 v7, v7, v11\n"
        "  v_lshrrev_b32_e32 v7, 16, v7\n"
        "  v_lshlrev_b32_e32 v10, 1, v1\n  global_store_short v10, v7, s[16:17]\n"
        ".Lwait:\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 9. Deterministic MoE Top-K Combine Fwd/Bwd & Grouped MoE+LoRA Bwd -- */
struct ka_moe_combine {
    uint64_t src_va, st_va, sw_va, dst_va;
    uint32_t num_tokens, total_slots, hidden_dim, flags; /* bit0: bf16, bit1: has_sw */
};

static const char k_moe_combine_fwd_src[] =
    ".target gfx942\n.kernel ops_moe_combine_fwd\n"
    "  .wave64\n  .workgroup_id x y\n"
    "  .vgprs 10\n  .sgprs 32\n  .kernarg_size 48\n  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* y_routed, sorted_tok */
    "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* sorted_w, out */
    "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* T, S, D, flags */
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s16, s2, 8\n  v_add_u32_e32 v1, s16, v0\n" /* col */
    "  v_cmp_gt_u32_e32 vcc, s14, v1\n  s_and_saveexec_b64 s[18:19], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  s_and_b32 s20, s15, 1\n" /* is_bf16 */
    "  s_cmp_eq_u32 s20, 0\n  s_cbranch_scc0 .Ls16\n"
    "  s_lshl_b32 s21, s14, 2\n  v_lshlrev_b32_e32 v2, 2, v1\n  s_branch .Ls_ok\n"
    ".Ls16:\n  s_lshl_b32 s21, s14, 1\n  v_lshlrev_b32_e32 v2, 1, v1\n"
    ".Ls_ok:\n"
    "  v_mov_b32_e32 v3, 0\n  s_mov_b32 s22, 0\n" /* s = 0 */
    ".Lsloop:\n"
    "  s_cmp_lt_u32 s22, s13\n  s_cbranch_scc0 .Lsdone\n"
    "  s_lshl_b32 s23, s22, 2\n  s_load_dword s24, s[6:7], s23\n  s_waitcnt lgkmcnt(0)\n"
    "  s_cmp_eq_u32 s24, s3\n  s_cbranch_scc0 .Lsnext\n"
    "  s_mov_b32 s25, 0x3f800000\n"
    "  s_and_b32 s26, s15, 2\n  s_cmp_eq_u32 s26, 0\n  s_cbranch_scc1 .Lwok\n"
    "  s_load_dword s25, s[8:9], s23\n  s_waitcnt lgkmcnt(0)\n"
    ".Lwok:\n"
    "  s_cmp_eq_u32 s20, 0\n  s_cbranch_scc0 .Lld16\n"
    "  global_load_dword v4, v2, s[4:5]\n  s_waitcnt vmcnt(0)\n  s_branch .Lfma\n"
    ".Lld16:\n"
    "  global_load_ushort v4, v2, s[4:5]\n  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v4, 16, v4\n"
    ".Lfma:\n  v_mul_f32_e32 v4, s25, v4\n  v_add_f32_e32 v3, v3, v4\n"
    ".Lsnext:\n"
    "  s_add_u32 s4, s4, s21\n  s_addc_u32 s5, s5, 0\n"
    "  s_add_u32 s22, s22, 1\n  s_branch .Lsloop\n"
    ".Lsdone:\n"
    "  s_mul_i32 s26, s3, s21\n  s_mul_hi_u32 s27, s3, s21\n"
    "  s_add_u32 s10, s10, s26\n  s_addc_u32 s11, s11, s27\n"
    "  s_cmp_eq_u32 s20, 0\n  s_cbranch_scc0 .Lst16\n"
    "  global_store_dword v2, v3, s[10:11]\n  s_branch .Lwt\n"
    ".Lst16:\n"
    "  v_lshrrev_b32_e32 v5, 16, v3\n  v_and_b32_e32 v5, 1, v5\n"
    "  v_add_u32_e32 v5, 0x7fff, v5\n  v_add_u32_e32 v3, v3, v5\n  v_lshrrev_b32_e32 v3, 16, v3\n"
    "  global_store_short v2, v3, s[10:11]\n"
    ".Lwt:\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

static const char k_moe_combine_bwd_src[] =
    ".target gfx942\n.kernel ops_moe_combine_bwd\n"
    "  .wave64\n  .workgroup_id x y\n"
    "  .vgprs 8\n  .sgprs 32\n  .kernarg_size 48\n  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* d_out, sorted_tok */
    "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* sorted_w, d_y_routed */
    "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* T, S, D, flags */
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s16, s2, 8\n  v_add_u32_e32 v1, s16, v0\n"
    "  v_cmp_gt_u32_e32 vcc, s14, v1\n  s_and_saveexec_b64 s[18:19], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  s_lshl_b32 s20, s3, 2\n  s_load_dword s21, s[6:7], s20\n" /* tok */
    "  s_mov_b32 s22, 0x3f800000\n"
    "  s_and_b32 s23, s15, 2\n  s_cmp_eq_u32 s23, 0\n  s_cbranch_scc1 .Lwok\n"
    "  s_load_dword s22, s[8:9], s20\n"
    ".Lwok:\n  s_waitcnt lgkmcnt(0)\n"
    "  s_and_b32 s24, s15, 1\n  s_cmp_eq_u32 s24, 0\n  s_cbranch_scc0 .L16\n"
    "  s_lshl_b32 s25, s14, 2\n"
    "  s_mul_i32 s26, s21, s25\n  s_mul_hi_u32 s27, s21, s25\n"
    "  s_add_u32 s4, s4, s26\n    s_addc_u32 s5, s5, s27\n"
    "  s_mul_i32 s26, s3, s25\n   s_mul_hi_u32 s27, s3, s25\n"
    "  s_add_u32 s10, s10, s26\n  s_addc_u32 s11, s11, s27\n"
    "  v_lshlrev_b32_e32 v2, 2, v1\n"
    "  global_load_dword v3, v2, s[4:5]\n  s_waitcnt vmcnt(0)\n"
    "  v_mul_f32_e32 v3, s22, v3\n"
    "  global_store_dword v2, v3, s[10:11]\n  s_branch .Lwt\n"
    ".L16:\n"
    "  s_lshl_b32 s25, s14, 1\n"
    "  s_mul_i32 s26, s21, s25\n  s_mul_hi_u32 s27, s21, s25\n"
    "  s_add_u32 s4, s4, s26\n    s_addc_u32 s5, s5, s27\n"
    "  s_mul_i32 s26, s3, s25\n   s_mul_hi_u32 s27, s3, s25\n"
    "  s_add_u32 s10, s10, s26\n  s_addc_u32 s11, s11, s27\n"
    "  v_lshlrev_b32_e32 v2, 1, v1\n"
    "  global_load_ushort v3, v2, s[4:5]\n  s_waitcnt vmcnt(0)\n"
    "  v_lshlrev_b32_e32 v3, 16, v3\n  v_mul_f32_e32 v3, s22, v3\n"
    "  v_lshrrev_b32_e32 v4, 16, v3\n  v_and_b32_e32 v4, 1, v4\n"
    "  v_add_u32_e32 v4, 0x7fff, v4\n  v_add_u32_e32 v3, v3, v4\n  v_lshrrev_b32_e32 v3, 16, v3\n"
    "  global_store_short v2, v3, s[10:11]\n"
    ".Lwt:\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

struct ka_moe_bwd {
    uint64_t x_va, w_va, la_va, lb_va, dy_va, off_va, stok_va, out_va;
    uint32_t num_tokens, total_slots, num_experts, n, k, lora_rank;
    float lora_scale;
    uint32_t flags; /* bit0: x_bf16, bit1: dy_bf16, bit2: zero_out, bit3: dlora_is_a */
};

static char *gen_moe_bwd_dx(void) {
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_moe_bwd_dx\n"
        "  .wave64\n  .workgroup_id x y\n"
        "  .vgprs 20\n  .sgprs 52\n  .kernarg_size 96\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n"
        "  s_load_dwordx4 s[16:19], s[0:1], 0x30\n"
        "  s_load_dwordx4 s[20:23], s[0:1], 0x40\n"
        "  s_load_dwordx4 s[24:27], s[0:1], 0x50\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshl_b32 s28, s2, 6\n  v_add_u32_e32 v1, s28, v0\n"
        "  v_cmp_gt_u32_e32 vcc, s24, v1\n  s_and_saveexec_b64 s[46:47], vcc\n"
        "  s_cbranch_execz .Ldone\n"
        "  s_lshl_b32 s29, s24, 2\n"
        "  s_mul_i32 s30, s3, s29\n  s_mul_hi_u32 s31, s3, s29\n"
        "  s_add_u32 s18, s18, s30\n  s_addc_u32 s19, s19, s31\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  v_mov_b32_e32 v3, 0\n"
        "  s_and_b32 s30, s27, 4\n  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc0 .Lz_ok\n"
        "  global_load_dword v3, v2, s[18:19]\n  s_waitcnt vmcnt(0)\n"
        ".Lz_ok:\n"
        "  s_and_b32 s32, s27, 2\n"
        "  s_cmp_eq_u32 s32, 0\n  s_cbranch_scc0 .Ldy16\n"
        "  s_lshl_b32 s33, s23, 2\n  s_branch .Ldy_ok\n"
        ".Ldy16:\n  s_lshl_b32 s33, s23, 1\n"
        ".Ldy_ok:\n"
        "  s_mov_b32 s34, 0\n"
        ".Leloop:\n"
        "  s_cmp_lt_u32 s34, s22\n  s_cbranch_scc0 .Ledone\n"
        "  s_lshl_b32 s35, s34, 2\n"
        "  s_load_dwordx2 s[36:37], s[14:15], s35\n  s_waitcnt lgkmcnt(0)\n"
        ".Lsloop:\n"
        "  s_cmp_lt_u32 s36, s37\n  s_cbranch_scc0 .Lenext\n"
        "  s_mov_b32 s38, s36\n"
        "  s_and_b32 s35, s27, 16\n  s_cmp_eq_u32 s35, 0\n  s_cbranch_scc1 .Ldx_tok\n"
        "  s_lshl_b32 s35, s36, 2\n  s_load_dword s38, s[16:17], s35\n  s_waitcnt lgkmcnt(0)\n"
        ".Ldx_tok:\n"
        "  s_cmp_eq_u32 s38, s3\n  s_cbranch_scc0 .Lsnext\n"
        "  s_mul_i32 s40, s36, s33\n  s_mul_hi_u32 s41, s36, s33\n"
        "  s_add_u32 s40, s12, s40\n  s_addc_u32 s41, s13, s41\n"
        "  s_mul_i32 s39, s23, s24\n  s_lshl_b32 s39, s39, 1\n"
        "  s_mul_i32 s42, s34, s39\n  s_mul_hi_u32 s43, s34, s39\n"
        "  s_add_u32 s42, s6, s42\n  s_addc_u32 s43, s7, s43\n"
        "  s_lshl_b32 s44, s24, 1\n"
        "  v_lshlrev_b32_e32 v4, 1, v1\n"
        "  s_mov_b32 s45, 0\n"
        ".Lnloop:\n"
        "  s_cmp_lt_u32 s45, s23\n  s_cbranch_scc0 .Lndone\n"
        "  s_cmp_eq_u32 s32, 0\n  s_cbranch_scc0 .Lldy16\n"
        "  s_lshl_b32 s35, s45, 2\n  v_mov_b32_e32 v5, s35\n"
        "  global_load_dword v6, v5, s[40:41]\n  s_branch .Lldw\n"
        ".Lldy16:\n"
        "  s_lshl_b32 s35, s45, 1\n  v_mov_b32_e32 v5, s35\n"
        "  global_load_ushort v6, v5, s[40:41]\n"
        ".Lldw:\n"
        "  global_load_ushort v7, v4, s[42:43]\n  s_waitcnt vmcnt(0)\n"
        "  s_cmp_eq_u32 s32, 0\n  s_cbranch_scc1 .Ldy_f32\n"
        "  v_lshlrev_b32_e32 v6, 16, v6\n"
        ".Ldy_f32:\n"
        "  v_lshlrev_b32_e32 v7, 16, v7\n"
        "  v_fma_f32 v3, v6, v7, v3\n"
        "  s_add_u32 s42, s42, s44\n  s_addc_u32 s43, s43, 0\n"
        "  s_add_u32 s45, s45, 1\n  s_branch .Lnloop\n"
        ".Lndone:\n");
    ops_sb_add(&s,
        "  s_cmp_eq_u32 s25, 0\n  s_cbranch_scc1 .Lsnext\n"
        "  s_mul_i32 s39, s25, s24\n  s_lshl_b32 s39, s39, 1\n"
        "  s_mul_i32 s42, s34, s39\n  s_mul_hi_u32 s43, s34, s39\n"
        "  s_add_u32 s42, s8, s42\n  s_addc_u32 s43, s9, s43\n"
        "  s_mov_b32 s45, 0\n"
        ".Lrloop:\n"
        "  s_cmp_lt_u32 s45, s25\n  s_cbranch_scc0 .Lsnext\n"
        "  s_mul_i32 s39, s23, s25\n  s_lshl_b32 s39, s39, 1\n"
        "  s_mul_i32 s48, s34, s39\n  s_mul_hi_u32 s49, s34, s39\n"
        "  s_add_u32 s48, s10, s48\n  s_addc_u32 s49, s11, s49\n"
        "  s_lshl_b32 s35, s45, 1\n  s_add_u32 s48, s48, s35\n  s_addc_u32 s49, s49, 0\n"
        "  s_lshl_b32 s39, s25, 1\n"
        "  v_mov_b32_e32 v8, 0\n  s_mov_b32 s50, 0\n"
        ".Lrnloop:\n"
        "  s_cmp_lt_u32 s50, s23\n  s_cbranch_scc0 .Lrndone\n"
        "  s_cmp_eq_u32 s32, 0\n  s_cbranch_scc0 .Lrn16\n"
        "  s_lshl_b32 s35, s50, 2\n  v_mov_b32_e32 v5, s35\n"
        "  global_load_dword v6, v5, s[40:41]\n  s_branch .Lrnb\n"
        ".Lrn16:\n"
        "  s_lshl_b32 s35, s50, 1\n  v_mov_b32_e32 v5, s35\n"
        "  global_load_ushort v6, v5, s[40:41]\n"
        ".Lrnb:\n"
        "  v_mov_b32_e32 v9, 0\n  global_load_ushort v7, v9, s[48:49]\n  s_waitcnt vmcnt(0)\n"
        "  s_cmp_eq_u32 s32, 0\n  s_cbranch_scc1 .Lrnf32\n"
        "  v_lshlrev_b32_e32 v6, 16, v6\n"
        ".Lrnf32:\n"
        "  v_lshlrev_b32_e32 v7, 16, v7\n  v_fma_f32 v8, v6, v7, v8\n"
        "  s_add_u32 s48, s48, s39\n  s_addc_u32 s49, s49, 0\n"
        "  s_add_u32 s50, s50, 1\n  s_branch .Lrnloop\n"
        ".Lrndone:\n"
        "  global_load_ushort v7, v4, s[42:43]\n  s_waitcnt vmcnt(0)\n"
        "  v_lshlrev_b32_e32 v7, 16, v7\n"
        "  v_mul_f32_e32 v8, s26, v8\n"
        "  v_fma_f32 v3, v8, v7, v3\n"
        "  s_add_u32 s42, s42, s44\n  s_addc_u32 s43, s43, 0\n"
        "  s_add_u32 s45, s45, 1\n  s_branch .Lrloop\n"
        ".Lsnext:\n  s_add_u32 s36, s36, 1\n  s_branch .Lsloop\n"
        ".Lenext:\n  s_add_u32 s34, s34, 1\n  s_branch .Leloop\n"
        ".Ledone:\n"
        "  global_store_dword v2, v3, s[18:19]\n  s_waitcnt vmcnt(0)\n"
        ".Ldone:\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

static char *gen_moe_bwd_dw(void) {
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_moe_bwd_dw\n"
        "  .wave64\n  .workgroup_id x y z\n"
        "  .vgprs 14\n  .sgprs 44\n  .kernarg_size 96\n  .max_workgroup_size 256\n"
        "  s_load_dwordx2 s[6:7], s[0:1], 0x0\n"
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n"
        "  s_load_dwordx4 s[16:19], s[0:1], 0x30\n"
        "  s_load_dwordx4 s[20:23], s[0:1], 0x40\n"
        "  s_load_dwordx4 s[24:27], s[0:1], 0x50\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  v_lshrrev_b32_e32 v1, 4, v0\n  v_and_b32_e32 v2, 15, v0\n"
        "  s_lshl_b32 s28, s3, 4\n  s_lshl_b32 s29, s2, 4\n"
        "  v_add_u32_e32 v1, s28, v1\n"
        "  v_add_u32_e32 v2, s29, v2\n"
        "  v_cmp_gt_u32_e32 vcc, s23, v1\n  s_and_saveexec_b64 s[40:41], vcc\n"
        "  v_cmp_gt_u32_e32 vcc, s24, v2\n  s_and_b64 exec, exec, vcc\n"
        "  s_cbranch_execz .Ldone\n"
        "  s_mul_i32 s30, s23, s24\n  s_lshl_b32 s30, s30, 2\n"
        "  s_mul_i32 s31, s4, s30\n  s_mul_hi_u32 s32, s4, s30\n"
        "  s_add_u32 s18, s18, s31\n  s_addc_u32 s19, s19, s32\n"
        "  v_mov_b32_e32 v3, s24\n  v_mul_lo_u32 v3, v1, v3\n  v_add_u32_e32 v3, v3, v2\n"
        "  v_lshlrev_b32_e32 v3, 2, v3\n"
        "  v_mov_b32_e32 v4, 0\n"
        "  s_and_b32 s30, s27, 4\n  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc0 .Lz_ok\n"
        "  global_load_dword v4, v3, s[18:19]\n  s_waitcnt vmcnt(0)\n"
        ".Lz_ok:\n"
        "  s_lshl_b32 s30, s4, 2\n  s_load_dwordx2 s[32:33], s[14:15], s30\n  s_waitcnt lgkmcnt(0)\n"
        "  s_and_b32 s34, s27, 1\n  s_and_b32 s35, s27, 2\n"
        "  s_cmp_eq_u32 s34, 0\n  s_cbranch_scc0 .Lx16\n"
        "  s_lshl_b32 s36, s24, 2\n  v_lshlrev_b32_e32 v5, 2, v2\n  s_branch .Lx_ok\n"
        ".Lx16:\n  s_lshl_b32 s36, s24, 1\n  v_lshlrev_b32_e32 v5, 1, v2\n"
        ".Lx_ok:\n"
        "  s_cmp_eq_u32 s35, 0\n  s_cbranch_scc0 .Ldy16\n"
        "  s_lshl_b32 s37, s23, 2\n  v_lshlrev_b32_e32 v6, 2, v1\n  s_branch .Ldy_ok\n"
        ".Ldy16:\n  s_lshl_b32 s37, s23, 1\n  v_lshlrev_b32_e32 v6, 1, v1\n"
        ".Ldy_ok:\n"
        ".Lsloop:\n"
        "  s_cmp_lt_u32 s32, s33\n  s_cbranch_scc0 .Lsdone\n"
        "  s_mov_b32 s38, s32\n"
        "  s_and_b32 s30, s27, 16\n  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc1 .Ldw_tok\n"
        "  s_lshl_b32 s30, s32, 2\n  s_load_dword s38, s[16:17], s30\n  s_waitcnt lgkmcnt(0)\n"
        ".Ldw_tok:\n"
        "  s_mul_i32 s30, s38, s36\n  s_mul_hi_u32 s31, s38, s36\n"
        "  s_add_u32 s30, s6, s30\n   s_addc_u32 s31, s7, s31\n"
        "  s_mul_i32 s38, s32, s37\n  s_mul_hi_u32 s39, s32, s37\n"
        "  s_add_u32 s38, s12, s38\n  s_addc_u32 s39, s13, s39\n"
        "  s_cmp_eq_u32 s34, 0\n  s_cbranch_scc0 .Lldx16\n"
        "  global_load_dword v7, v5, s[30:31]\n  s_branch .Lldy\n"
        ".Lldx16:\n  global_load_ushort v7, v5, s[30:31]\n"
        ".Lldy:\n"
        "  s_cmp_eq_u32 s35, 0\n  s_cbranch_scc0 .Lldy16\n"
        "  global_load_dword v8, v6, s[38:39]\n  s_branch .Lwt\n"
        ".Lldy16:\n  global_load_ushort v8, v6, s[38:39]\n"
        ".Lwt:\n  s_waitcnt vmcnt(0)\n"
        "  s_cmp_eq_u32 s34, 0\n  s_cbranch_scc1 .Lx_f\n  v_lshlrev_b32_e32 v7, 16, v7\n"
        ".Lx_f:\n"
        "  s_cmp_eq_u32 s35, 0\n  s_cbranch_scc1 .Ly_f\n  v_lshlrev_b32_e32 v8, 16, v8\n"
        ".Ly_f:\n"
        "  v_fma_f32 v4, v8, v7, v4\n"
        "  s_add_u32 s32, s32, 1\n  s_branch .Lsloop\n"
        ".Lsdone:\n"
        "  global_store_dword v3, v4, s[18:19]\n  s_waitcnt vmcnt(0)\n"
        ".Ldone:\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

static char *gen_moe_bwd_dlora(void) {
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_moe_bwd_dlora\n"
        "  .wave64\n  .workgroup_id x y z\n"
        "  .vgprs 18\n  .sgprs 52\n  .kernarg_size 96\n  .max_workgroup_size 256\n"
        "  s_load_dwordx2 s[6:7], s[0:1], 0x0\n"
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n"
        "  s_load_dwordx4 s[16:19], s[0:1], 0x30\n"
        "  s_load_dwordx4 s[20:23], s[0:1], 0x40\n"
        "  s_load_dwordx4 s[24:27], s[0:1], 0x50\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  v_lshrrev_b32_e32 v1, 4, v0\n  v_and_b32_e32 v2, 15, v0\n"
        "  s_lshl_b32 s28, s3, 4\n  s_lshl_b32 s29, s2, 4\n"
        "  v_add_u32_e32 v1, s28, v1\n  v_add_u32_e32 v2, s29, v2\n"
        "  s_and_b32 s30, s27, 8\n  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc0 .Lis_a\n"
        "  s_mov_b32 s31, s23\n  s_mov_b32 s32, s25\n  s_branch .Ldim_ok\n"
        ".Lis_a:\n  s_mov_b32 s31, s25\n  s_mov_b32 s32, s24\n"
        ".Ldim_ok:\n"
        "  v_cmp_gt_u32_e32 vcc, s31, v1\n  s_and_saveexec_b64 s[46:47], vcc\n"
        "  v_cmp_gt_u32_e32 vcc, s32, v2\n  s_and_b64 exec, exec, vcc\n"
        "  s_cbranch_execz .Ldone\n"
        "  s_mul_i32 s33, s31, s32\n  s_lshl_b32 s33, s33, 2\n"
        "  s_mul_i32 s34, s4, s33\n  s_mul_hi_u32 s35, s4, s33\n"
        "  s_add_u32 s18, s18, s34\n  s_addc_u32 s19, s19, s35\n"
        "  v_mov_b32_e32 v3, s32\n  v_mul_lo_u32 v3, v1, v3\n  v_add_u32_e32 v3, v3, v2\n"
        "  v_lshlrev_b32_e32 v3, 2, v3\n"
        "  v_mov_b32_e32 v4, 0\n"
        "  s_and_b32 s33, s27, 4\n  s_cmp_eq_u32 s33, 0\n  s_cbranch_scc0 .Lz_ok\n"
        "  global_load_dword v4, v3, s[18:19]\n  s_waitcnt vmcnt(0)\n"
        ".Lz_ok:\n"
        "  s_lshl_b32 s33, s4, 2\n  s_load_dwordx2 s[34:35], s[14:15], s33\n  s_waitcnt lgkmcnt(0)\n"
        "  s_and_b32 s36, s27, 1\n  s_and_b32 s37, s27, 2\n"
        "  s_cmp_eq_u32 s36, 0\n  s_cbranch_scc0 .Lx16\n  s_lshl_b32 s38, s24, 2\n  s_branch .Lx_ok\n"
        ".Lx16:\n  s_lshl_b32 s38, s24, 1\n"
        ".Lx_ok:\n"
        "  s_cmp_eq_u32 s37, 0\n  s_cbranch_scc0 .Ldy16\n  s_lshl_b32 s39, s23, 2\n  s_branch .Ldy_ok\n"
        ".Ldy16:\n  s_lshl_b32 s39, s23, 1\n"
        ".Ldy_ok:\n"
        "  s_mul_i32 s40, s25, s24\n  s_lshl_b32 s40, s40, 1\n"
        "  s_mul_i32 s41, s4, s40\n  s_mul_hi_u32 s42, s4, s40\n"
        "  s_add_u32 s8, s8, s41\n   s_addc_u32 s9, s9, s42\n"
        "  s_mul_i32 s40, s23, s25\n  s_lshl_b32 s40, s40, 1\n"
        "  s_mul_i32 s41, s4, s40\n  s_mul_hi_u32 s42, s4, s40\n"
        "  s_add_u32 s10, s10, s41\n  s_addc_u32 s11, s11, s42\n"
        "  v_mov_b32_e32 v12, 0\n"
        ".Lsloop:\n"
        "  s_cmp_lt_u32 s34, s35\n  s_cbranch_scc0 .Lsdone\n"
        "  s_mov_b32 s40, s34\n"
        "  s_and_b32 s33, s27, 16\n  s_cmp_eq_u32 s33, 0\n  s_cbranch_scc1 .Ldl_tok\n"
        "  s_lshl_b32 s33, s34, 2\n  s_load_dword s40, s[16:17], s33\n  s_waitcnt lgkmcnt(0)\n"
        ".Ldl_tok:\n"
        "  s_mul_i32 s42, s40, s38\n  s_mul_hi_u32 s43, s40, s38\n"
        "  s_add_u32 s42, s6, s42\n   s_addc_u32 s43, s7, s43\n"
        "  s_mul_i32 s44, s34, s39\n  s_mul_hi_u32 s45, s34, s39\n"
        "  s_add_u32 s44, s12, s44\n  s_addc_u32 s45, s13, s45\n"
        "  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc0 .Ldo_a\n"
        "  v_mov_b32_e32 v5, s24\n  v_mul_lo_u32 v5, v2, v5\n  v_lshlrev_b32_e32 v5, 1, v5\n"
        "  v_mov_b32_e32 v6, 0\n  s_mov_b32 s48, 0\n"
        ".Lbk:\n"
        "  s_cmp_lt_u32 s48, s24\n  s_cbranch_scc0 .Lbk_dn\n"
        "  s_cmp_eq_u32 s36, 0\n  s_cbranch_scc0 .Lbk16\n"
        "  s_lshl_b32 s49, s48, 2\n  v_mov_b32_e32 v7, s49\n  global_load_dword v8, v7, s[42:43]\n  s_branch .Lbka\n"
        ".Lbk16:\n"
        "  s_lshl_b32 s49, s48, 1\n  v_mov_b32_e32 v7, s49\n  global_load_ushort v8, v7, s[42:43]\n"
        ".Lbka:\n"
        "  global_load_ushort v9, v5, s[8:9]\n  s_waitcnt vmcnt(0)\n"
        "  s_cmp_eq_u32 s36, 0\n  s_cbranch_scc1 .Lbk_f\n  v_lshlrev_b32_e32 v8, 16, v8\n"
        ".Lbk_f:\n  v_lshlrev_b32_e32 v9, 16, v9\n  v_fma_f32 v6, v8, v9, v6\n"
        "  v_add_u32_e32 v5, 2, v5\n  s_add_u32 s48, s48, 1\n  s_branch .Lbk\n"
        ".Lbk_dn:\n"
        "  s_cmp_eq_u32 s37, 0\n  s_cbranch_scc0 .Lbdy16\n"
        "  v_lshlrev_b32_e32 v7, 2, v1\n  global_load_dword v8, v7, s[44:45]\n  s_waitcnt vmcnt(0)\n  s_branch .Lbacc\n"
        ".Lbdy16:\n"
        "  v_lshlrev_b32_e32 v7, 1, v1\n  global_load_ushort v8, v7, s[44:45]\n  s_waitcnt vmcnt(0)\n"
        "  v_lshlrev_b32_e32 v8, 16, v8\n"
        ".Lbacc:\n  v_fma_f32 v12, v8, v6, v12\n  s_branch .Lsnext\n");
    ops_sb_add(&s,
        ".Ldo_a:\n"
        "  v_lshlrev_b32_e32 v5, 1, v1\n"
        "  s_lshl_b32 s50, s25, 1\n"
        "  v_mov_b32_e32 v6, 0\n  s_mov_b32 s48, 0\n"
        ".Lan:\n"
        "  s_cmp_lt_u32 s48, s23\n  s_cbranch_scc0 .Lan_dn\n"
        "  s_cmp_eq_u32 s37, 0\n  s_cbranch_scc0 .Lan16\n"
        "  s_lshl_b32 s49, s48, 2\n  v_mov_b32_e32 v7, s49\n  global_load_dword v8, v7, s[44:45]\n  s_branch .Lanb\n"
        ".Lan16:\n"
        "  s_lshl_b32 s49, s48, 1\n  v_mov_b32_e32 v7, s49\n  global_load_ushort v8, v7, s[44:45]\n"
        ".Lanb:\n"
        "  global_load_ushort v9, v5, s[10:11]\n  s_waitcnt vmcnt(0)\n"
        "  s_cmp_eq_u32 s37, 0\n  s_cbranch_scc1 .Lan_f\n  v_lshlrev_b32_e32 v8, 16, v8\n"
        ".Lan_f:\n  v_lshlrev_b32_e32 v9, 16, v9\n  v_fma_f32 v6, v8, v9, v6\n"
        "  v_add_u32_e32 v5, s50, v5\n  s_add_u32 s48, s48, 1\n  s_branch .Lan\n"
        ".Lan_dn:\n"
        "  s_cmp_eq_u32 s36, 0\n  s_cbranch_scc0 .Lax16\n"
        "  v_lshlrev_b32_e32 v7, 2, v2\n  global_load_dword v8, v7, s[42:43]\n  s_waitcnt vmcnt(0)\n  s_branch .Laacc\n"
        ".Lax16:\n"
        "  v_lshlrev_b32_e32 v7, 1, v2\n  global_load_ushort v8, v7, s[42:43]\n  s_waitcnt vmcnt(0)\n"
        "  v_lshlrev_b32_e32 v8, 16, v8\n"
        ".Laacc:\n  v_fma_f32 v12, v6, v8, v12\n"
        ".Lsnext:\n  s_add_u32 s34, s34, 1\n  s_branch .Lsloop\n"
        ".Lsdone:\n"
        "  v_mul_f32_e32 v12, s26, v12\n"
        "  v_add_f32_e32 v4, v4, v12\n"
        "  global_store_dword v3, v4, s[18:19]\n  s_waitcnt vmcnt(0)\n"
        ".Ldone:\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- Module kernel source lookup --------------------------------------- */

const char *ops_gemm_kernel_src(enum kiln_ops_kid kid, char **owned_out) {
    *owned_out = NULL;
    switch (kid) {
    case OPS_KID_GEMM_BF16_GEN:         *owned_out = gen_gemm_bf16_gen(); return *owned_out;
    case OPS_KID_GEMM_BF16_MFMA:        *owned_out = gen_gemm_bf16_mfma(); return *owned_out;
    case OPS_KID_GEMM_FP8_GEN:          *owned_out = gen_gemm_fp8_gen(); return *owned_out;
    case OPS_KID_GEMM_FP8_FAST:         *owned_out = gen_gemm_fp8_fast(0, 0); return *owned_out;
    case OPS_KID_GEMM_FP8_FAST_BS:      *owned_out = gen_gemm_fp8_fast(1, 0); return *owned_out;
    case OPS_KID_GEMM_FP8_FAST_F32:     *owned_out = gen_gemm_fp8_fast(0, 1); return *owned_out;
    case OPS_KID_PRUNE_2TO4_FP8:        *owned_out = gen_prune_2to4_fp8(); return *owned_out;
    case OPS_KID_GEMM_SPARSE_FP8_GEN:   *owned_out = gen_gemm_sparse_fp8_gen(); return *owned_out;
    case OPS_KID_GEMM_SPARSE_FP8_FAST:  *owned_out = gen_gemm_sparse_fp8_fast(0, 0); return *owned_out;
    case OPS_KID_GEMM_SPARSE_FP8_FAST_BS: *owned_out = gen_gemm_sparse_fp8_fast(1, 0); return *owned_out;
    case OPS_KID_GEMM_SPARSE_FP8_FAST_F32: *owned_out = gen_gemm_sparse_fp8_fast(0, 1); return *owned_out;
    case OPS_KID_MOE_PLAN_HIST:         return k_moe_plan_hist_src;
    case OPS_KID_MOE_PLAN_SCAN:         return k_moe_plan_scan_src;
    case OPS_KID_MOE_PLAN_SCATTER:      return k_moe_plan_scatter_src;
    case OPS_KID_MOE_GROUPED_GEMM:      *owned_out = gen_moe_grouped_gemm(); return *owned_out;
    case OPS_KID_MOE_COMBINE_FWD:       return k_moe_combine_fwd_src;
    case OPS_KID_MOE_COMBINE_BWD:       return k_moe_combine_bwd_src;
    case OPS_KID_MOE_BWD_DX:            *owned_out = gen_moe_bwd_dx(); return *owned_out;
    case OPS_KID_MOE_BWD_DW:            *owned_out = gen_moe_bwd_dw(); return *owned_out;
    case OPS_KID_MOE_BWD_DLORA:         *owned_out = gen_moe_bwd_dlora(); return *owned_out;
    default: return NULL;
    }
}

/* ---- Public API Entry Points ------------------------------------------- */

int kiln_ops_gemm_bf16(kiln_ops_ctx *ctx, const struct kiln_ops_gemm_desc *d) {
    if (!ctx || !d || !d->a || !d->b || !d->c || !d->m || !d->n || !d->k) return -EINVAL;
    if (d->out_dtype != KILN_DTYPE_F32 && d->out_dtype != KILN_DTYPE_BF16) return -EINVAL;

    struct ka_gemm_bf16 ka;
    memset(&ka, 0, sizeof(ka));
    ka.a_va = kiln_gpu_buffer_address(d->a);
    ka.b_va = kiln_gpu_buffer_address(d->b);
    ka.c_va = kiln_gpu_buffer_address(d->c);
    ka.bias_va = d->bias ? kiln_gpu_buffer_address(d->bias) : 0ULL;
    ka.m = d->m; ka.n = d->n; ka.k = d->k;
    ka.alpha = (d->alpha == 0.0f) ? 1.0f : d->alpha;
    ka.beta = d->beta;
    ka.flags = (d->trans_a ? 1u : 0u) |
               (d->trans_b ? 2u : 0u) |
               (d->out_dtype == KILN_DTYPE_BF16 ? 4u : 0u) |
               (((uint32_t)d->epilogue & 3u) << 4) |
               (d->bias ? 64u : 0u);

    if (kiln_gpu_vendor(ctx->gpu) == KILN_GPU_VENDOR_NVIDIA && !d->trans_a && d->trans_b) {
        uint32_t slots = ctx->nv_sm_count ? ctx->nv_sm_count * 2u : 376u;
        if ((d->m % 128u == 0) && (d->n % 64u == 0) && (d->k % 32u == 0)) {
            uint32_t gn128 = (d->n + 127u) / 128u;
            uint32_t gm128 = d->m / 128u;
            uint64_t t128  = (uint64_t)gn128 * gm128;
            /* Split-K=3 on 128x128 when tiles suffer a large tail wave & K is large
             * (e.g. Muse-1.5 FFN Down 1024x6656x19968: 416->1248 CTAs, 55%->83% eff!) */
            if (t128 >= slots && t128 < (uint64_t)slots * 2u &&
                d->k >= 8192u && (d->k % 96u == 0u) &&
                d->beta == 0.0f && !d->bias && d->epilogue == KILN_EPILOGUE_NONE &&
                (((uint64_t)d->m * d->n) % 8u == 0u)) {
                uint32_t sk = 3u;
                uint64_t need = (uint64_t)sk * d->m * d->n * 4u;
                if (ctx->nv_splitk_cap < need) {
                    if (ctx->nv_splitk_buf) {
                        (void)kiln_gpu_wait_idle(ctx->gpu, 30000u);
                        kiln_gpu_buffer_free(ctx->nv_splitk_buf);
                    }
                    ctx->nv_splitk_buf = NULL;
                    ctx->nv_splitk_cap = 0;
                    if (kiln_gpu_buffer_alloc(ctx->gpu, need, KILN_GPU_HEAP_VRAM,
                                              &ctx->nv_splitk_buf) == 0) {
                        ctx->nv_splitk_cap = need;
                    }
                }
                if (ctx->nv_splitk_buf) {
                    struct ka_gemm_bf16 ska = ka;
                    ska.c_va = kiln_gpu_buffer_address(ctx->nv_splitk_buf);
                    ska.pad[0] = sk;
                    int r = ops_launch_nv_fast(ctx, NV_FAST_BF16_128x128_SK, 256u, 1u, 1u,
                                               gn128, gm128, sk, &ska, 1);
                    if (r != 0) return r;
                    struct {
                        uint64_t p_va, c_va;
                        uint32_t mn, sk, flags;
                        float alpha;
                    } rka = {
                        ska.c_va, ka.c_va,
                        d->m * d->n, sk, ka.flags, ka.alpha,
                    };
                    uint32_t n8 = (d->m * d->n) / 8u;
                    return ops_launch_nv_fast(ctx, NV_FAST_SPLITK_REDUCE, 256u, 1u, 1u,
                                              (n8 + 255u) / 256u, 1u, 1u, &rka, 1);
                }
            }
            if (t128 >= 360u) {
                return ops_launch_nv_fast(ctx, NV_FAST_BF16_128x128, 256u, 1u, 1u,
                                          gn128, gm128, 1u, &ka, 1);
            }
        }
        if ((d->m % 64u == 0) && (d->n % 64u == 0) && (d->k % 32u == 0)) {
            return ops_launch_nv_fast(ctx, NV_FAST_BF16_64x128, 256u, 1u, 1u,
                                      (d->n + 127u) / 128u, d->m / 64u, 1u, &ka, 1);
        }
        if (d->m <= 16u && (d->k % 8u == 0)) {
            return ops_launch_nv_fast(ctx, NV_FAST_BF16_SMALL_M, 128u, 1u, 1u,
                                      (d->n + 3u) / 4u, 1u, 1u, &ka, 1);
        }
    }

    if ((d->m % 64u == 0) && (d->n % 64u == 0) && (d->k % 16u == 0)) {
        return ops_launch(ctx, OPS_KID_GEMM_BF16_MFMA, 256u, 1u, 1u,
                          d->n / 64u, d->m / 64u, 1u, &ka, 1);
    }
    return ops_launch(ctx, OPS_KID_GEMM_BF16_GEN, 256u, 1u, 1u,
                      (d->n + 15u) / 16u, (d->m + 15u) / 16u, 1u, &ka, 1);
}

int kiln_ops_fused_ffn_bf16(kiln_ops_ctx *ctx,
                            const kiln_gpu_buffer *x_bf16,
                            const kiln_gpu_buffer *w_gate_bf16,
                            const kiln_gpu_buffer *w_up_bf16,
                            kiln_gpu_buffer *y_bf16,
                            uint32_t m, uint32_t n_inter, uint32_t k_in) {
    if (!ctx || !x_bf16 || !w_gate_bf16 || !w_up_bf16 || !y_bf16 ||
        !m || !n_inter || !k_in)
        return -EINVAL;
    if (kiln_gpu_vendor(ctx->gpu) != KILN_GPU_VENDOR_NVIDIA) return -ENOTSUP;

    struct {
        uint64_t x_va;
        uint64_t wg_va;
        uint64_t wu_va;
        uint64_t y_va;
        uint32_t m;
        uint32_t n_inter;
        uint32_t k_in;
        uint32_t pad;
    } ka = {
        .x_va = kiln_gpu_buffer_address(x_bf16),
        .wg_va = kiln_gpu_buffer_address(w_gate_bf16),
        .wu_va = kiln_gpu_buffer_address(w_up_bf16),
        .y_va = kiln_gpu_buffer_address(y_bf16),
        .m = m,
        .n_inter = n_inter,
        .k_in = k_in,
        .pad = 0u,
    };

    if ((m % 64u == 0u) && (n_inter % 64u == 0u) && (k_in % 32u == 0u)) {
        return ops_launch_nv_fast(ctx, NV_FAST_FUSED_FFN_BF16_MMA, 256u, 1u, 1u,
                                  n_inter / 64u, m / 64u, 1u, &ka, 1);
    }
    if ((k_in % 8u) == 0u) {
        return ops_launch_nv_fast(ctx, NV_FAST_FUSED_FFN_BF16_SMALL_M, 128u, 1u, 1u,
                                  (n_inter + 3u) / 4u, 1u, 1u, &ka, 1);
    }
    return -ENOTSUP;
}

int kiln_ops_gemm_fp8(kiln_ops_ctx *ctx,
                        const kiln_gpu_buffer *a_fp8,
                        const kiln_gpu_buffer *b_fp8,
                        kiln_gpu_buffer *c_out,
                        const kiln_gpu_buffer *bias_f32,
                        uint32_t m, uint32_t n, uint32_t k,
                        float scale_ab,
                        enum kiln_ops_dtype out_dtype,
                        enum kiln_ops_epilogue epilogue) {
    if (!ctx || !a_fp8 || !b_fp8 || !c_out || !m || !n || !k) return -EINVAL;
    if (out_dtype != KILN_DTYPE_F32 && out_dtype != KILN_DTYPE_BF16) return -EINVAL;

    struct ka_gemm_fp8 ka;
    memset(&ka, 0, sizeof(ka));
    ka.a_va = kiln_gpu_buffer_address(a_fp8);
    ka.b_va = kiln_gpu_buffer_address(b_fp8);
    ka.c_va = kiln_gpu_buffer_address(c_out);
    ka.bias_va = bias_f32 ? kiln_gpu_buffer_address(bias_f32) : 0ULL;
    ka.m = m; ka.n = n; ka.k = k;
    ka.scale_ab = (scale_ab == 0.0f) ? 1.0f : scale_ab;
    ka.flags = (out_dtype == KILN_DTYPE_BF16 ? 4u : 0u) |
               (((uint32_t)epilogue & 3u) << 4) |
               (bias_f32 ? 64u : 0u);

    if (kiln_gpu_vendor(ctx->gpu) == KILN_GPU_VENDOR_NVIDIA) {
        uint32_t slots = ctx->nv_sm_count ? ctx->nv_sm_count * 2u : 376u;
        if ((m % 128u == 0) && (n % 64u == 0) && (k % 64u == 0)) {
            uint32_t gn128 = (n + 127u) / 128u;
            uint32_t gm128 = m / 128u;
            uint64_t t128  = (uint64_t)gn128 * gm128;
            if (t128 >= slots && t128 < (uint64_t)slots * 2u &&
                k >= 8192u && (k % 192u == 0u) &&
                !bias_f32 && epilogue == KILN_EPILOGUE_NONE &&
                (((uint64_t)m * n) % 8u == 0u)) {
                uint32_t sk = 3u;
                uint64_t need = (uint64_t)sk * m * n * 4u;
                if (ctx->nv_splitk_cap < need) {
                    if (ctx->nv_splitk_buf) {
                        (void)kiln_gpu_wait_idle(ctx->gpu, 30000u);
                        kiln_gpu_buffer_free(ctx->nv_splitk_buf);
                    }
                    ctx->nv_splitk_buf = NULL;
                    ctx->nv_splitk_cap = 0;
                    if (kiln_gpu_buffer_alloc(ctx->gpu, need, KILN_GPU_HEAP_VRAM,
                                              &ctx->nv_splitk_buf) == 0) {
                        ctx->nv_splitk_cap = need;
                    }
                }
                if (ctx->nv_splitk_buf) {
                    struct ka_gemm_fp8 ska = ka;
                    ska.c_va = kiln_gpu_buffer_address(ctx->nv_splitk_buf);
                    ska.pad[1] = sk;
                    int r = ops_launch_nv_fast(ctx, NV_FAST_FP8_128x128_SK, 256u, 1u, 1u,
                                               gn128, gm128, sk, &ska, 1);
                    if (r != 0) return r;
                    struct {
                        uint64_t p_va, c_va;
                        uint32_t mn, sk, flags;
                        float alpha;
                    } rka = {
                        ska.c_va, ka.c_va,
                        m * n, sk, ka.flags, ka.scale_ab,
                    };
                    uint32_t n8 = (m * n) / 8u;
                    return ops_launch_nv_fast(ctx, NV_FAST_SPLITK_REDUCE, 256u, 1u, 1u,
                                              (n8 + 255u) / 256u, 1u, 1u, &rka, 1);
                }
            }
            if (t128 >= 360u) {
                return ops_launch_nv_fast(ctx, NV_FAST_FP8_128x128, 256u, 1u, 1u,
                                          gn128, gm128, 1u, &ka, 1);
            }
        }
        if ((m % 64u == 0) && (n % 64u == 0) && (k % 64u == 0)) {
            return ops_launch_nv_fast(ctx, NV_FAST_FP8_64x128, 256u, 1u, 1u,
                                      (n + 127u) / 128u, m / 64u, 1u, &ka, 1);
        }
        if (m <= 16u && (k % 16u == 0u)) {
            return ops_launch_nv_fast(ctx, NV_FAST_FP8_SMALL_M, 128u, 1u, 1u,
                                      (n + 3u) / 4u, 1u, 1u, &ka, 1);
        }
    }

    if ((m % 256u == 0) && (n % 256u == 0) && (k % 128u == 0)) {
        if (out_dtype == KILN_DTYPE_BF16 && epilogue == KILN_EPILOGUE_NONE && !bias_f32) {
            return ops_launch(ctx, OPS_KID_GEMM_FP8_FAST, 512u, 1u, 1u,
                              n / 256u, m / 256u, 1u, &ka, 1);
        }
        if (out_dtype == KILN_DTYPE_BF16 && epilogue == KILN_EPILOGUE_SILU && bias_f32) {
            return ops_launch(ctx, OPS_KID_GEMM_FP8_FAST_BS, 512u, 1u, 1u,
                              n / 256u, m / 256u, 1u, &ka, 1);
        }
        if (out_dtype == KILN_DTYPE_F32 && epilogue == KILN_EPILOGUE_NONE && !bias_f32) {
            return ops_launch(ctx, OPS_KID_GEMM_FP8_FAST_F32, 512u, 1u, 1u,
                              n / 256u, m / 256u, 1u, &ka, 1);
        }
    }
    return ops_launch(ctx, OPS_KID_GEMM_FP8_GEN, 256u, 1u, 1u,
                      (n + 15u) / 16u, (m + 15u) / 16u, 1u, &ka, 1);
}

int kiln_ops_prune_2to4_fp8(kiln_ops_ctx *ctx,
                              const kiln_gpu_buffer *src,
                              enum kiln_ops_dtype src_dtype,
                              kiln_gpu_buffer *dst_vals_fp8,
                              kiln_gpu_buffer *dst_meta_u32,
                              uint32_t rows, uint32_t cols,
                              float inv_scale) {
    if (!ctx || !src || !dst_vals_fp8 || !dst_meta_u32 || !rows || !cols || (cols & 7u))
        return -EINVAL;
    if (src_dtype != KILN_DTYPE_BF16 && src_dtype != KILN_DTYPE_FP8_E4M3FNUZ)
        return -EINVAL;

    struct ka_prune_2to4 ka;
    memset(&ka, 0, sizeof(ka));
    ka.src_va = kiln_gpu_buffer_address(src);
    ka.dst_vals_va = kiln_gpu_buffer_address(dst_vals_fp8);
    ka.dst_meta_va = kiln_gpu_buffer_address(dst_meta_u32);
    ka.rows = rows;
    ka.cols = cols;
    ka.is_bf16 = (src_dtype == KILN_DTYPE_BF16) ? 1u : 0u;
    ka.inv_scale = (inv_scale == 0.0f) ? 1.0f : inv_scale;

    uint32_t groups = rows * (cols / 4u);
    return ops_launch(ctx, OPS_KID_PRUNE_2TO4_FP8, 256u, 1u, 1u,
                      (groups + 255u) / 256u, 1u, 1u, &ka, 1);
}

int kiln_ops_gemm_sparse_fp8(kiln_ops_ctx *ctx,
                               const kiln_gpu_buffer *a_dense_fp8,
                               const kiln_gpu_buffer *b_sparse_fp8,
                               const kiln_gpu_buffer *b_meta_u32,
                               kiln_gpu_buffer *c_out,
                               const kiln_gpu_buffer *bias_f32,
                               uint32_t m, uint32_t n, uint32_t k,
                               float scale_ab,
                               enum kiln_ops_dtype out_dtype,
                               enum kiln_ops_epilogue epilogue) {
    if (!ctx || !a_dense_fp8 || !b_sparse_fp8 || !b_meta_u32 || !c_out || !m || !n || !k || (k & 7u))
        return -EINVAL;
    if (out_dtype != KILN_DTYPE_F32 && out_dtype != KILN_DTYPE_BF16) return -EINVAL;

    struct ka_gemm_sp8 ka;
    memset(&ka, 0, sizeof(ka));
    ka.a_va = kiln_gpu_buffer_address(a_dense_fp8);
    ka.b_comp_va = kiln_gpu_buffer_address(b_sparse_fp8);
    ka.c_va = kiln_gpu_buffer_address(c_out);
    ka.bias_va = bias_f32 ? kiln_gpu_buffer_address(bias_f32) : 0ULL;
    ka.meta_va = kiln_gpu_buffer_address(b_meta_u32);
    ka.m = m; ka.n = n; ka.k = k;
    ka.scale_ab = (scale_ab == 0.0f) ? 1.0f : scale_ab;
    ka.flags = (out_dtype == KILN_DTYPE_BF16 ? 4u : 0u) |
               (((uint32_t)epilogue & 3u) << 4) |
               (bias_f32 ? 64u : 0u);

    if ((m % 256u == 0) && (n % 256u == 0) && (k % 128u == 0)) {
        if (out_dtype == KILN_DTYPE_BF16 && epilogue == KILN_EPILOGUE_NONE && !bias_f32) {
            return ops_launch(ctx, OPS_KID_GEMM_SPARSE_FP8_FAST, 512u, 1u, 1u,
                              n / 256u, m / 256u, 1u, &ka, 1);
        }
        if (out_dtype == KILN_DTYPE_BF16 && epilogue == KILN_EPILOGUE_SILU && bias_f32) {
            return ops_launch(ctx, OPS_KID_GEMM_SPARSE_FP8_FAST_BS, 512u, 1u, 1u,
                              n / 256u, m / 256u, 1u, &ka, 1);
        }
        if (out_dtype == KILN_DTYPE_F32 && epilogue == KILN_EPILOGUE_NONE && !bias_f32) {
            return ops_launch(ctx, OPS_KID_GEMM_SPARSE_FP8_FAST_F32, 512u, 1u, 1u,
                              n / 256u, m / 256u, 1u, &ka, 1);
        }
    }
    return ops_launch(ctx, OPS_KID_GEMM_SPARSE_FP8_GEN, 256u, 1u, 1u,
                      (n + 15u) / 16u, (m + 15u) / 16u, 1u, &ka, 1);
}

int kiln_ops_moe_plan(kiln_ops_ctx *ctx,
                        const kiln_gpu_buffer *topk_ids,
                        const kiln_gpu_buffer *topk_weights,
                        kiln_gpu_buffer *expert_counts,
                        kiln_gpu_buffer *expert_offsets,
                        kiln_gpu_buffer *sorted_tokens,
                        kiln_gpu_buffer *sorted_slots,
                        kiln_gpu_buffer *sorted_weights,
                        uint32_t num_tokens, uint32_t top_k, uint32_t num_experts) {
    if (!ctx || !topk_ids || !expert_counts || !expert_offsets || !sorted_tokens ||
        !sorted_slots || !num_tokens || !top_k || !num_experts)
        return -EINVAL;
    if (topk_weights && !sorted_weights) return -EINVAL;

    int r = kiln_gpu_fill(ctx->gpu, expert_counts, 0, (uint64_t)num_experts * 4u, 0u);
    if (r != 0) return r;

    uint32_t total_slots = num_tokens * top_k;
    struct ka_moe_plan ka;
    memset(&ka, 0, sizeof(ka));
    ka.topk_ids_va = kiln_gpu_buffer_address(topk_ids);
    ka.topk_weights_va = topk_weights ? kiln_gpu_buffer_address(topk_weights) : 0ULL;
    ka.expert_counts_va = kiln_gpu_buffer_address(expert_counts);
    ka.expert_offsets_va = kiln_gpu_buffer_address(expert_offsets);
    ka.sorted_tokens_va = kiln_gpu_buffer_address(sorted_tokens);
    ka.sorted_slots_va = kiln_gpu_buffer_address(sorted_slots);
    ka.sorted_weights_va = sorted_weights ? kiln_gpu_buffer_address(sorted_weights) : 0ULL;
    ka.total_slots = total_slots;
    ka.top_k = top_k;
    ka.num_experts = num_experts;
    ka.has_weights = (topk_weights && sorted_weights) ? 1u : 0u;

    uint32_t wg = (total_slots + 255u) / 256u;
    r = ops_launch(ctx, OPS_KID_MOE_PLAN_HIST, 256u, 1u, 1u, wg, 1u, 1u, &ka, 1);
    if (r != 0) return r;
    r = ops_launch(ctx, OPS_KID_MOE_PLAN_SCAN, 64u, 1u, 1u, 1u, 1u, 1u, &ka, 1);
    if (r != 0) return r;
    return ops_launch(ctx, OPS_KID_MOE_PLAN_SCATTER, 256u, 1u, 1u, wg, 1u, 1u, &ka, 1);
}

int kiln_ops_grouped_moe_gemm(kiln_ops_ctx *ctx,
                                const struct kiln_ops_moe_gemm_desc *d) {
    if (!ctx || !d || !d->x || !d->w || !d->expert_offsets || !d->y ||
        !d->total_slots || !d->num_experts || !d->n || !d->k)
        return -EINVAL;
    if (d->lora_rank > 64u) return -EINVAL;
    if (d->lora_rank > 0 && (!d->lora_a || !d->lora_b)) return -EINVAL;

    struct ka_moe_gemm ka;
    memset(&ka, 0, sizeof(ka));
    ka.x_va = kiln_gpu_buffer_address(d->x);
    ka.w_va = kiln_gpu_buffer_address(d->w);
    ka.lora_a_va = d->lora_a ? kiln_gpu_buffer_address(d->lora_a) : 0ULL;
    ka.lora_b_va = d->lora_b ? kiln_gpu_buffer_address(d->lora_b) : 0ULL;
    ka.offsets_va = kiln_gpu_buffer_address(d->expert_offsets);
    ka.sorted_tok_va = d->sorted_tokens ? kiln_gpu_buffer_address(d->sorted_tokens) : 0ULL;
    ka.y_va = kiln_gpu_buffer_address(d->y);
    ka.total_slots = d->total_slots;
    ka.num_experts = d->num_experts;
    ka.n = d->n;
    ka.k = d->k;
    ka.lora_rank = d->lora_rank;
    ka.lora_scale = d->lora_scale;
    ka.flags = (d->x_dtype == KILN_DTYPE_BF16 ? 1u : 0u) |
               (d->y_dtype == KILN_DTYPE_BF16 ? 2u : 0u) |
               (d->sorted_tokens ? 4u : 0u);

    if (kiln_gpu_vendor(ctx->gpu) == KILN_GPU_VENDOR_NVIDIA &&
        d->lora_rank == 0u &&
        d->x_dtype == KILN_DTYPE_BF16 && d->y_dtype == KILN_DTYPE_BF16 &&
        (d->n % 64u == 0u) && (d->k % 64u == 0u)) {
        if (d->total_slots > (uint64_t)d->num_experts * 16u) {
            return ops_launch_nv_fast(ctx, NV_FAST_MOE_BF16_MMA_M64, 256u, 1u, 1u,
                                      d->n / 64u, d->num_experts, 1u, &ka, 1);
        }
        return ops_launch_nv_fast(ctx, NV_FAST_MOE_BF16_MMA, 128u, 1u, 1u,
                                  d->n / 64u, d->num_experts, 1u, &ka, 1);
    }

    return ops_launch(ctx, OPS_KID_MOE_GROUPED_GEMM, 64u, 1u, 1u,
                      (d->n + 63u) / 64u, d->total_slots, 1u, &ka, 1);
}

int kiln_ops_moe_combine_fwd(kiln_ops_ctx *ctx, const kiln_gpu_buffer *y_routed,
                               const kiln_gpu_buffer *sorted_tokens,
                               const kiln_gpu_buffer *sorted_weights,
                               kiln_gpu_buffer *out, uint32_t num_tokens,
                               uint32_t total_slots, uint32_t hidden_dim,
                               enum kiln_ops_dtype io_dtype) {
    if (!ctx || !y_routed || !sorted_tokens || !out || !num_tokens || !total_slots || !hidden_dim)
        return -EINVAL;
    if (io_dtype != KILN_DTYPE_F32 && io_dtype != KILN_DTYPE_BF16) return -EINVAL;
    struct ka_moe_combine ka = {
        .src_va = kiln_gpu_buffer_address(y_routed),
        .st_va = kiln_gpu_buffer_address(sorted_tokens),
        .sw_va = sorted_weights ? kiln_gpu_buffer_address(sorted_weights) : 0ULL,
        .dst_va = kiln_gpu_buffer_address(out),
        .num_tokens = num_tokens, .total_slots = total_slots, .hidden_dim = hidden_dim,
        .flags = (io_dtype == KILN_DTYPE_BF16 ? 1u : 0u) | (sorted_weights ? 2u : 0u),
    };
    return ops_launch(ctx, OPS_KID_MOE_COMBINE_FWD, 256u, 1u, 1u,
                      (hidden_dim + 255u) / 256u, num_tokens, 1u, &ka, 1);
}

int kiln_ops_moe_combine_bwd(kiln_ops_ctx *ctx, const kiln_gpu_buffer *d_out,
                               const kiln_gpu_buffer *sorted_tokens,
                               const kiln_gpu_buffer *sorted_weights,
                               kiln_gpu_buffer *d_y_routed, uint32_t num_tokens,
                               uint32_t total_slots, uint32_t hidden_dim,
                               enum kiln_ops_dtype io_dtype) {
    if (!ctx || !d_out || !sorted_tokens || !d_y_routed || !num_tokens || !total_slots || !hidden_dim)
        return -EINVAL;
    if (io_dtype != KILN_DTYPE_F32 && io_dtype != KILN_DTYPE_BF16) return -EINVAL;
    struct ka_moe_combine ka = {
        .src_va = kiln_gpu_buffer_address(d_out),
        .st_va = kiln_gpu_buffer_address(sorted_tokens),
        .sw_va = sorted_weights ? kiln_gpu_buffer_address(sorted_weights) : 0ULL,
        .dst_va = kiln_gpu_buffer_address(d_y_routed),
        .num_tokens = num_tokens, .total_slots = total_slots, .hidden_dim = hidden_dim,
        .flags = (io_dtype == KILN_DTYPE_BF16 ? 1u : 0u) | (sorted_weights ? 2u : 0u),
    };
    return ops_launch(ctx, OPS_KID_MOE_COMBINE_BWD, 256u, 1u, 1u,
                      (hidden_dim + 255u) / 256u, total_slots, 1u, &ka, 1);
}

int kiln_ops_grouped_moe_bwd(kiln_ops_ctx *ctx,
                               const struct kiln_ops_moe_bwd_desc *d) {
    if (!ctx || !d || !d->x || !d->w || !d->d_y || !d->expert_offsets ||
        !d->num_tokens || !d->total_slots || !d->num_experts || !d->n || !d->k)
        return -EINVAL;
    if (d->lora_rank > 64u) return -EINVAL;
    if (d->lora_rank > 0 && (!d->lora_a || !d->lora_b)) return -EINVAL;

    struct ka_moe_bwd ka;
    memset(&ka, 0, sizeof(ka));
    ka.x_va = kiln_gpu_buffer_address(d->x);
    ka.w_va = kiln_gpu_buffer_address(d->w);
    ka.la_va = d->lora_a ? kiln_gpu_buffer_address(d->lora_a) : 0ULL;
    ka.lb_va = d->lora_b ? kiln_gpu_buffer_address(d->lora_b) : 0ULL;
    ka.dy_va = kiln_gpu_buffer_address(d->d_y);
    ka.off_va = kiln_gpu_buffer_address(d->expert_offsets);
    ka.stok_va = d->sorted_tokens ? kiln_gpu_buffer_address(d->sorted_tokens) : 0ULL;
    ka.num_tokens = d->num_tokens;
    ka.total_slots = d->total_slots;
    ka.num_experts = d->num_experts;
    ka.n = d->n;
    ka.k = d->k;
    ka.lora_rank = d->lora_rank;
    ka.lora_scale = d->lora_scale;
    uint32_t base_flags = (d->x_dtype == KILN_DTYPE_BF16 ? 1u : 0u) |
                          (d->dy_dtype == KILN_DTYPE_BF16 ? 2u : 0u) |
                          (d->zero_grads ? 4u : 0u) |
                          (d->sorted_tokens ? 16u : 0u);

    if (d->d_x) {
        ka.out_va = kiln_gpu_buffer_address(d->d_x);
        ka.flags = base_flags;
        int r = ops_launch(ctx, OPS_KID_MOE_BWD_DX, 64u, 1u, 1u,
                           (d->k + 63u) / 64u, d->num_tokens, 1u, &ka, 1);
        if (r != 0) return r;
    }
    if (d->d_w) {
        ka.out_va = kiln_gpu_buffer_address(d->d_w);
        ka.flags = base_flags;
        int r = ops_launch(ctx, OPS_KID_MOE_BWD_DW, 256u, 1u, 1u,
                           (d->k + 15u) / 16u, (d->n + 15u) / 16u, d->num_experts, &ka, 1);
        if (r != 0) return r;
    }
    if (d->lora_rank > 0 && d->d_lora_b) {
        ka.out_va = kiln_gpu_buffer_address(d->d_lora_b);
        ka.flags = base_flags;
        int r = ops_launch(ctx, OPS_KID_MOE_BWD_DLORA, 256u, 1u, 1u,
                           (d->lora_rank + 15u) / 16u, (d->n + 15u) / 16u, d->num_experts, &ka, 1);
        if (r != 0) return r;
    }
    if (d->lora_rank > 0 && d->d_lora_a) {
        ka.out_va = kiln_gpu_buffer_address(d->d_lora_a);
        ka.flags = base_flags | 8u;
        int r = ops_launch(ctx, OPS_KID_MOE_BWD_DLORA, 256u, 1u, 1u,
                           (d->k + 15u) / 16u, (d->lora_rank + 15u) / 16u, d->num_experts, &ka, 1);
        if (r != 0) return r;
    }
    return 0;
}
