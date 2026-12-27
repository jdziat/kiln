/* SPDX-License-Identifier: MIT */
/* libkiln_ops Module 5: QAT (QuEST FHT + Trust-Region STE & GSQ SmoothSign)
 * and RLVR Turbocharger (Zero-copy BF16->Q4/FP8 Repack, Fused CISPO/DAPO/GRPO
 * + Schulman K3-KL, and PM4_IB Q4 Decode / FFN / Split-K GQA FlashDecoding). */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "ops_internal.h"

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ---- 1. Fast Walsh-Hadamard Transform (block 64 or 128, self-inverse) -- */
struct ka_fht {
    uint64_t x_va, y_va;
    uint32_t rows, cols, block_size, is_bf16;
};

static char *gen_hadamard_fht(void) {
    /* Grid = {cols / block_size, rows, 1}, WG = {64, 1, 1}.
     * Zero LDS, zero s_barrier: 6 stages of ds_bpermute_b32 XOR butterflies!
     * For block_size == 128, each lane holds 2 elements (v2, v3) and runs stage 7 in VGPRs! */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_hadamard_fht\n"
        "  .wave64\n  .workgroup_id x y\n"
        "  .vgprs 16\n  .sgprs 28\n  .kernarg_size 32\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* x, y */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* rows=s8, cols=s9, bs=s10, bf16=s11 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; Base elem = wgid_y * cols + wgid_x * block_size\n"
        "  s_mul_i32 s12, s3, s9\n  s_mul_i32 s13, s2, s10\n  s_add_u32 s12, s12, s13\n"
        "  s_cmp_eq_u32 s11, 0\n  s_cbranch_scc0 .Lld16\n"
        "  s_lshl_b32 s14, s12, 2\n  s_lshr_b32 s15, s12, 30\n"
        "  s_add_u32 s4, s4, s14\n  s_addc_u32 s5, s5, s15\n"
        "  s_add_u32 s6, s6, s14\n  s_addc_u32 s7, s7, s15\n"
        "  v_lshlrev_b32_e32 v1, 2, v0\n  global_load_dword v2, v1, s[4:5]\n"
        "  v_mov_b32_e32 v3, 0\n"
        "  s_cmp_eq_u32 s10, 128\n  s_cbranch_scc0 .Lld_wait\n"
        "  v_add_u32_e32 v4, 256, v1\n  global_load_dword v3, v4, s[4:5]\n"
        "  s_branch .Lld_wait\n"
        ".Lld16:\n"
        "  s_lshl_b32 s14, s12, 1\n  s_lshr_b32 s15, s12, 31\n"
        "  s_add_u32 s4, s4, s14\n  s_addc_u32 s5, s5, s15\n"
        "  s_add_u32 s6, s6, s14\n  s_addc_u32 s7, s7, s15\n"
        "  v_lshlrev_b32_e32 v1, 1, v0\n  global_load_ushort v2, v1, s[4:5]\n"
        "  v_mov_b32_e32 v3, 0\n"
        "  s_cmp_eq_u32 s10, 128\n  s_cbranch_scc0 .Lld16_w\n"
        "  v_add_u32_e32 v4, 128, v1\n  global_load_ushort v3, v4, s[4:5]\n"
        ".Lld16_w:\n  s_waitcnt vmcnt(0)\n"
        "  v_lshlrev_b32_e32 v2, 16, v2\n  v_lshlrev_b32_e32 v3, 16, v3\n"
        "  s_branch .Lbfly\n"
        ".Lld_wait:\n  s_waitcnt vmcnt(0)\n"
        ".Lbfly:\n");
    /* 6 butterfly stages: stride = 1, 2, 4, 8, 16, 32 on v2 (and v3 when bs==128). */
    for (int st = 0; st < 6; ++st) {
        int bit = 1 << st;
        ops_sb_add(&s,
            "  v_xor_b32_e32 v5, %d, v0\n  v_lshlrev_b32_e32 v5, 2, v5\n"
            "  ds_bpermute_b32 v6, v5, v2\n  ds_bpermute_b32 v7, v5, v3\n"
            "  s_waitcnt lgkmcnt(0)\n"
            "  v_and_b32_e32 v8, %d, v0\n  v_cmp_eq_u32_e32 vcc, 0, v8\n"
            "  ; If (lane & bit) == 0: val = val + peer; else: val = peer - val\n"
            "  v_add_f32_e32 v9, v2, v6\n  v_sub_f32_e32 v10, v6, v2\n"
            "  v_cndmask_b32_e32 v2, v10, v9, vcc\n"
            "  v_add_f32_e32 v9, v3, v7\n  v_sub_f32_e32 v10, v7, v3\n"
            "  v_cndmask_b32_e32 v3, v10, v9, vcc\n",
            bit, bit);
    }
    ops_sb_add(&s,
        "  s_cmp_eq_u32 s10, 128\n  s_cbranch_scc0 .Lnorm64\n"
        "  ; Stage 7 (bs=128): (v2, v3) = (v2+v3, v2-v3) * 1/sqrt(128) (0x3db504f3)\n"
        "  v_add_f32_e32 v9, v2, v3\n  v_sub_f32_e32 v10, v2, v3\n"
        "  v_mul_f32_e32 v2, 0x3db504f3, v9\n  v_mul_f32_e32 v3, 0x3db504f3, v10\n"
        "  s_branch .Lstore\n"
        ".Lnorm64:\n"
        "  v_mul_f32_e32 v2, 0x3e000000, v2\n" /* * 0.125f = 1/sqrt(64) */
        ".Lstore:\n"
        "  s_cmp_eq_u32 s11, 0\n  s_cbranch_scc0 .Lst16\n"
        "  global_store_dword v1, v2, s[6:7]\n"
        "  s_cmp_eq_u32 s10, 128\n  s_cbranch_scc0 .Lwt\n"
        "  global_store_dword v4, v3, s[6:7]\n  s_branch .Lwt\n"
        ".Lst16:\n"
        "  v_lshrrev_b32_e32 v9, 16, v2\n  v_and_b32_e32 v9, 1, v9\n"
        "  v_add_u32_e32 v9, 0x7fff, v9\n  v_add_u32_e32 v2, v2, v9\n  v_lshrrev_b32_e32 v2, 16, v2\n"
        "  global_store_short v1, v2, s[6:7]\n"
        "  s_cmp_eq_u32 s10, 128\n  s_cbranch_scc0 .Lwt\n"
        "  v_lshrrev_b32_e32 v9, 16, v3\n  v_and_b32_e32 v9, 1, v9\n"
        "  v_add_u32_e32 v9, 0x7fff, v9\n  v_add_u32_e32 v3, v3, v9\n  v_lshrrev_b32_e32 v3, 16, v3\n"
        "  global_store_short v4, v3, s[6:7]\n"
        ".Lwt:\n  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 2. QuEST (1.58b/INT4 Trust-Region) & GSQ SmoothSign QAT ----------- */
struct ka_quest_gsq {
    uint64_t a_va;      /* fwd: x; bwd: dy */
    uint64_t b_va;      /* fwd: y_q; bwd: x */
    uint64_t alpha_va;  /* [rows] F32 */
    uint64_t out_va;    /* bwd: dx */
    uint32_t rows, cols, mode, is_bf16;
    float mult;         /* fwd: scale_mult; bwd: clip_mult */
    float tau;          /* GSQ temperature */
};

static char *gen_quest_gsq_fwd(void) {
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_quest_gsq_fwd\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 16\n  .sgprs 32\n  .kernarg_size 56\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* x, y_q */
        "  s_load_dwordx2 s[8:9], s[0:1], 0x10\n"   /* alpha */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* rows, cols, mode, bf16 */
        "  s_load_dwordx2 s[16:17], s[0:1], 0x30\n" /* scale_mult, tau */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_cmp_eq_u32 s15, 0\n  s_cbranch_scc0 .Ls16\n"
        "  s_lshl_b32 s18, s13, 2\n  s_branch .Lsok\n"
        ".Ls16:\n  s_lshl_b32 s18, s13, 1\n"
        ".Lsok:\n"
        "  s_mul_i32 s20, s2, s18\n  s_mul_hi_u32 s21, s2, s18\n"
        "  s_add_u32 s4, s4, s20\n  s_addc_u32 s5, s5, s21\n"
        "  s_add_u32 s6, s6, s20\n  s_addc_u32 s7, s7, s21\n"
        "  ; Pass 1: per-row RMS -> alpha = scale_mult * sqrt(mean(x^2) + 1e-8)\n"
        "  v_mov_b32_e32 v1, 0\n  v_mov_b32_e32 v2, v0\n"
        ".Lrmlp:\n"
        "  v_cmp_gt_u32_e32 vcc, s13, v2\n  s_and_saveexec_b64 s[22:23], vcc\n"
        "  s_cbranch_execz .Lrmdn\n"
        "  s_cmp_eq_u32 s15, 0\n  s_cbranch_scc0 .Lx16\n"
        "  v_lshlrev_b32_e32 v3, 2, v2\n  global_load_dword v4, v3, s[4:5]\n"
        "  s_waitcnt vmcnt(0)\n  s_branch .Lxsq\n"
        ".Lx16:\n"
        "  v_lshlrev_b32_e32 v3, 1, v2\n  global_load_ushort v4, v3, s[4:5]\n"
        "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v4, 16, v4\n"
        ".Lxsq:\n  v_fma_f32 v1, v4, v4, v1\n"
        "  s_mov_b64 exec, s[22:23]\n  v_add_u32_e32 v2, 64, v2\n  s_branch .Lrmlp\n"
        ".Lrmdn:\n  s_mov_b64 exec, s[22:23]\n");
    ops_emit_wave64_sum_f32(&s, 1, 24);
    ops_sb_add(&s,
        "  v_mov_b32_e32 v5, s13\n  v_cvt_f32_u32_e32 v5, v5\n"
        "  v_rcp_f32_e32 v5, v5\n  s_nop 0\n"
        "  v_mul_f32_e32 v1, v1, v5\n  v_add_f32_e32 v1, 0x322bcc77, v1\n"
        "  v_sqrt_f32_e32 v1, v1\n  s_nop 0\n"
        "  v_mul_f32_e32 v1, s16, v1\n" /* alpha */
        "  v_max_f32_e32 v1, 0x322bcc77, v1\n"
        "  v_rcp_f32_e32 v6, v1\n  s_nop 0\n" /* inv_alpha */
        "  ; Write alpha[row] from lane 0\n"
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n  s_and_saveexec_b64 s[22:23], vcc\n"
        "  s_lshl_b32 s25, s2, 2\n  v_mov_b32_e32 v7, s25\n"
        "  global_store_dword v7, v1, s[8:9]\n  s_mov_b64 exec, s[22:23]\n"
        "  ; Pass 2: quantize according to mode (0=1.58b ternary, 1=INT4, 2=GSQ SmoothSign)\n"
        "  v_mov_b32_e32 v2, v0\n"
        ".Lqlp:\n"
        "  v_cmp_gt_u32_e32 vcc, s13, v2\n  s_and_saveexec_b64 s[22:23], vcc\n"
        "  s_cbranch_execz .Ldone\n"
        "  s_cmp_eq_u32 s15, 0\n  s_cbranch_scc0 .Lq16\n"
        "  v_lshlrev_b32_e32 v3, 2, v2\n  global_load_dword v4, v3, s[4:5]\n"
        "  s_waitcnt vmcnt(0)\n  s_branch .Lqop\n"
        ".Lq16:\n"
        "  v_lshlrev_b32_e32 v3, 1, v2\n  global_load_ushort v4, v3, s[4:5]\n"
        "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v4, 16, v4\n"
        ".Lqop:\n"
        "  v_mul_f32_e32 v8, v4, v6\n" /* xn = x / alpha */
        "  s_cmp_eq_u32 s14, 0\n  s_cbranch_scc0 .Lchk_i4\n"
        "  ; 1.58-bit ternary: round(xn) clamped to [-1, 1], * alpha\n"
        "  v_rndne_f32_e32 v8, v8\n  v_max_f32_e32 v8, -1.0, v8\n  v_min_f32_e32 v8, 1.0, v8\n"
        "  v_mul_f32_e32 v4, v8, v1\n  s_branch .Lqwr\n"
        ".Lchk_i4:\n"
        "  s_cmp_eq_u32 s14, 1\n  s_cbranch_scc0 .Lgsq\n"
        "  ; Symmetric INT4: clamp(round(xn * 7), -7, 7) * (alpha / 7)\n"
        "  v_mul_f32_e32 v8, 0x40e00000, v8\n  v_rndne_f32_e32 v8, v8\n"
        "  v_max_f32_e32 v8, 0xc0e00000, v8\n  v_min_f32_e32 v8, 0x40e00000, v8\n"
        "  v_mul_f32_e32 v8, 0x3e124925, v8\n  v_mul_f32_e32 v4, v8, v1\n  s_branch .Lqwr\n"
        ".Lgsq:\n"
        "  ; GSQ SmoothSign: alpha * tanh(clamp(xn / tau, -10, 10))\n"
        "  v_mov_b32_e32 v9, s17\n  v_rcp_f32_e32 v9, v9\n  s_nop 0\n"
        "  v_mul_f32_e32 v8, v8, v9\n"
        "  v_max_f32_e32 v8, 0xc1200000, v8\n  v_min_f32_e32 v8, 0x41200000, v8\n"
        "  ; tanh(u) = 1 - 2 / (exp2(2*u*log2e) + 1)\n"
        "  v_mul_f32_e32 v9, 0x4038aa3b, v8\n" /* 2 * log2(e) = 2.8853901 */
        "  v_exp_f32_e32 v9, v9\n  s_nop 0\n  v_add_f32_e32 v9, 1.0, v9\n"
        "  v_rcp_f32_e32 v9, v9\n  s_nop 0\n  v_mul_f32_e32 v9, 2.0, v9\n"
        "  v_sub_f32_e32 v8, 1.0, v9\n  v_mul_f32_e32 v4, v8, v1\n"
        ".Lqwr:\n"
        "  s_cmp_eq_u32 s15, 0\n  s_cbranch_scc0 .Lqw16\n"
        "  global_store_dword v3, v4, s[6:7]\n  s_branch .Lqnxt\n"
        ".Lqw16:\n"
        "  v_lshrrev_b32_e32 v9, 16, v4\n  v_and_b32_e32 v9, 1, v9\n"
        "  v_add_u32_e32 v9, 0x7fff, v9\n  v_add_u32_e32 v4, v4, v9\n  v_lshrrev_b32_e32 v4, 16, v4\n"
        "  global_store_short v3, v4, s[6:7]\n"
        ".Lqnxt:\n  s_mov_b64 exec, s[22:23]\n  v_add_u32_e32 v2, 64, v2\n  s_branch .Lqlp\n"
        ".Ldone:\n  s_mov_b64 exec, s[22:23]\n  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

static const char k_quest_gsq_bwd_src[] =
    ".target gfx942\n.kernel ops_quest_gsq_bwd\n"
    "  .wave64\n  .workgroup_id x y\n"
    "  .vgprs 14\n  .sgprs 32\n  .kernarg_size 56\n  .max_workgroup_size 256\n"
    "  ; wgid_y (s3) = row, wgid_x (s2) = col block\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* dy, x */
    "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* alpha, dx */
    "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* rows, cols, mode, bf16 */
    "  s_load_dwordx2 s[16:17], s[0:1], 0x30\n" /* clip_mult, tau */
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s18, s2, 8\n  v_add_u32_e32 v1, s18, v0\n"
    "  v_cmp_gt_u32_e32 vcc, s13, v1\n  s_and_saveexec_b64 s[20:21], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  s_lshl_b32 s22, s3, 2\n  s_load_dword s23, s[8:9], s22\n  s_waitcnt lgkmcnt(0)\n" /* alpha */
    "  s_cmp_eq_u32 s15, 0\n  s_cbranch_scc0 .Lb16\n"
    "  s_lshl_b32 s24, s13, 2\n"
    "  s_mul_i32 s25, s3, s24\n  s_mul_hi_u32 s26, s3, s24\n"
    "  s_add_u32 s4, s4, s25\n    s_addc_u32 s5, s5, s26\n"
    "  s_add_u32 s6, s6, s25\n    s_addc_u32 s7, s7, s26\n"
    "  s_add_u32 s10, s10, s25\n  s_addc_u32 s11, s11, s26\n"
    "  v_lshlrev_b32_e32 v2, 2, v1\n"
    "  global_load_dword v3, v2, s[4:5]\n  global_load_dword v4, v2, s[6:7]\n"
    "  s_waitcnt vmcnt(0)\n  s_branch .Lbop\n"
    ".Lb16:\n"
    "  s_lshl_b32 s24, s13, 1\n"
    "  s_mul_i32 s25, s3, s24\n  s_mul_hi_u32 s26, s3, s24\n"
    "  s_add_u32 s4, s4, s25\n    s_addc_u32 s5, s5, s26\n"
    "  s_add_u32 s6, s6, s25\n    s_addc_u32 s7, s7, s26\n"
    "  s_add_u32 s10, s10, s25\n  s_addc_u32 s11, s11, s26\n"
    "  v_lshlrev_b32_e32 v2, 1, v1\n"
    "  global_load_ushort v3, v2, s[4:5]\n  global_load_ushort v4, v2, s[6:7]\n"
    "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v3, 16, v3\n  v_lshlrev_b32_e32 v4, 16, v4\n"
    ".Lbop:\n"
    "  s_cmp_eq_u32 s14, 2\n  s_cbranch_scc1 .Lbgsq\n"
    "  ; QuEST Trust-Region STE: dx = (|x| <= clip_mult * alpha) ? dy : 0\n"
    "  v_mov_b32_e32 v5, s16\n  v_mul_f32_e32 v5, s23, v5\n" /* clip_lim */
    "  v_and_b32_e32 v6, 0x7fffffff, v4\n"
    "  v_cmp_le_f32_e32 vcc, v6, v5\n"
    "  v_cndmask_b32_e32 v3, 0, v3, vcc\n  s_branch .Lbwr\n"
    ".Lbgsq:\n"
    "  ; GSQ SmoothSign STE: dx = dy * sech^2(clamp(x / (tau * alpha), -10, 10)) / tau\n"
    "  v_mov_b32_e32 v5, s17\n  v_mul_f32_e32 v6, s23, v5\n" /* tau * alpha */
    "  v_max_f32_e32 v6, 0x322bcc77, v6\n  v_rcp_f32_e32 v6, v6\n  s_nop 0\n"
    "  v_mul_f32_e32 v6, v4, v6\n"
    "  v_max_f32_e32 v6, 0xc1200000, v6\n  v_min_f32_e32 v6, 0x41200000, v6\n"
    "  v_mul_f32_e32 v7, 0x4038aa3b, v6\n  v_exp_f32_e32 v7, v7\n  s_nop 0\n"
    "  v_add_f32_e32 v7, 1.0, v7\n  v_rcp_f32_e32 v7, v7\n  s_nop 0\n"
    "  v_mul_f32_e32 v7, 2.0, v7\n  v_sub_f32_e32 v7, 1.0, v7\n" /* tanh */
    "  v_mul_f32_e32 v7, v7, v7\n   v_sub_f32_e32 v7, 1.0, v7\n" /* sech^2 */
    "  v_rcp_f32_e32 v8, v5\n  s_nop 0\n  v_mul_f32_e32 v7, v7, v8\n"
    "  v_mul_f32_e32 v3, v3, v7\n"
    ".Lbwr:\n"
    "  s_cmp_eq_u32 s15, 0\n  s_cbranch_scc0 .Lbw16\n"
    "  global_store_dword v2, v3, s[10:11]\n  s_branch .Lwt\n"
    ".Lbw16:\n"
    "  v_lshrrev_b32_e32 v9, 16, v3\n  v_and_b32_e32 v9, 1, v9\n"
    "  v_add_u32_e32 v9, 0x7fff, v9\n  v_add_u32_e32 v3, v3, v9\n  v_lshrrev_b32_e32 v3, 16, v3\n"
    "  global_store_short v2, v3, s[10:11]\n"
    ".Lwt:\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

/* ---- 3. Zero-Copy In-VRAM BF16 -> Q4_0 & BF16 -> FP8 Repackers --------- */
struct ka_repack_q4 {
    uint64_t src_va, q4_va, scales_va;
    uint32_t total_blocks; /* rows * (cols / 32) */
    uint32_t pad;
};

static const char k_repack_bf16_q4_src[] =
    ".target gfx942\n.kernel ops_repack_bf16_q4\n"
    "  .wave64\n  .workgroup_id x\n"
    "  .vgprs 16\n  .sgprs 24\n  .kernarg_size 32\n  .max_workgroup_size 64\n"
    "  ; 1 wave64 = 2 Q4_0 blocks of 32 elements (half = lane>>5, in_blk = lane&31)\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* src, q4 */
    "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* scales=s[8:9], total_blks=s10 */
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s12, s2, 1\n" /* blk0 = wgid_x * 2 */
    "  v_lshrrev_b32_e32 v1, 5, v0\n  v_add_u32_e32 v1, s12, v1\n" /* blk */
    "  v_cmp_gt_u32_e32 vcc, s10, v1\n  s_and_saveexec_b64 s[14:15], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  v_and_b32_e32 v2, 31, v0\n" /* in_blk 0..31 */
    "  v_lshlrev_b32_e32 v3, 5, v1\n  v_add_u32_e32 v3, v3, v2\n" /* flat elem */
    "  v_lshlrev_b32_e32 v4, 1, v3\n"
    "  global_load_ushort v5, v4, s[4:5]\n  s_waitcnt vmcnt(0)\n"
    "  v_lshlrev_b32_e32 v5, 16, v5\n" /* x f32 */
    "  v_and_b32_e32 v6, 0x7fffffff, v5\n" /* |x| */
    "  ; Independent 32-lane max reduction (lanes 0..31 -> lane 31; lanes 32..63 -> lane 63)\n"
    "  s_nop 1\n"
    "  v_max_f32_dpp v6, v6, v6 row_shr:1 row_mask:0xf bank_mask:0xf\n  s_nop 0\n"
    "  v_max_f32_dpp v6, v6, v6 row_shr:2 row_mask:0xf bank_mask:0xf\n  s_nop 0\n"
    "  v_max_f32_dpp v6, v6, v6 row_shr:4 row_mask:0xf bank_mask:0xf\n  s_nop 0\n"
    "  v_max_f32_dpp v6, v6, v6 row_shr:8 row_mask:0xf bank_mask:0xf\n  s_nop 0\n"
    "  v_max_f32_dpp v6, v6, v6 row_bcast:15 row_mask:0xa bank_mask:0xf\n  s_nop 1\n"
    "  v_readlane_b32 s16, v6, 31\n  v_readlane_b32 s17, v6, 63\n"
    "  v_cmp_gt_u32_e32 vcc, 32, v0\n"
    "  v_mov_b32_e32 v7, s17\n  v_mov_b32_e32 v6, s16\n  v_cndmask_b32_e32 v6, v7, v6, vcc\n" /* block absmax */
    "  ; scale = absmax / 7.0f; inv_scale = (absmax > 1e-30) ? (7.0f / absmax) : 0.0f\n"
    "  v_mul_f32_e32 v7, 0x3e124925, v6\n" /* scale = absmax / 7.0f */
    "  v_max_f32_e32 v8, 0x0d800000, v7\n  v_rcp_f32_e32 v8, v8\n  s_nop 0\n"
    "  v_cmp_lt_f32_e32 vcc, 0x0d800000, v6\n  v_cndmask_b32_e32 v8, 0, v8, vcc\n"
    "  ; Store scale from in_blk == 0\n"
    "  v_cmp_eq_u32_e32 vcc, 0, v2\n  s_and_saveexec_b64 s[18:19], vcc\n"
    "  v_lshlrev_b32_e32 v9, 2, v1\n  global_store_dword v9, v7, s[8:9]\n"
    "  s_mov_b64 exec, s[18:19]\n"
    "  ; q = clamp(round(x * inv_scale), -8, 7) + 8 -> u4 [0..15]\n"
    "  v_mul_f32_e32 v10, v5, v8\n  v_rndne_f32_e32 v10, v10\n"
    "  v_max_f32_e32 v10, 0xc1000000, v10\n  v_min_f32_e32 v10, 0x40e00000, v10\n"
    "  v_add_f32_e32 v10, 0x41000000, v10\n  v_cvt_u32_f32_e32 v10, v10\n"
    "  v_and_b32_e32 v10, 15, v10\n"
    "  ; Pack adjacent pair (even=lo, odd=hi) via ds_bpermute_b32\n"
    "  v_xor_b32_e32 v11, 1, v0\n  v_lshlrev_b32_e32 v11, 2, v11\n"
    "  ds_bpermute_b32 v12, v11, v10\n  s_waitcnt lgkmcnt(0)\n"
    "  v_lshlrev_b32_e32 v12, 4, v12\n  v_or_b32_e32 v12, v10, v12\n"
    "  v_and_b32_e32 v13, 1, v2\n  v_cmp_eq_u32_e32 vcc, 0, v13\n"
    "  s_and_saveexec_b64 s[18:19], vcc\n"
    "  v_lshrrev_b32_e32 v14, 1, v3\n"
    "  global_store_byte v14, v12, s[6:7]\n"
    "  s_mov_b64 exec, s[18:19]\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

struct ka_repack_fp8 {
    uint64_t src_va, dst_va;
    uint32_t count;
    float inv_scale;
};

static const char k_repack_bf16_fp8_src[] =
    ".target gfx942\n.kernel ops_repack_bf16_fp8\n"
    "  .wave64\n  .workgroup_id x\n"
    "  .vgprs 12\n  .sgprs 20\n  .kernarg_size 24\n  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"   /* src, dst */
    "  s_load_dwordx2 s[8:9], s[0:1], 0x10\n"  /* count, inv_scale */
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s10, s2, 8\n  v_add_u32_e32 v1, s10, v0\n"
    "  v_cmp_gt_u32_e32 vcc, s8, v1\n  s_and_saveexec_b64 s[12:13], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  v_lshlrev_b32_e32 v2, 1, v1\n"
    "  global_load_ushort v3, v2, s[4:5]\n  s_waitcnt vmcnt(0)\n"
    "  v_lshlrev_b32_e32 v3, 16, v3\n  v_mul_f32_e32 v3, s9, v3\n"
    "  v_and_b32_e32 v4, 0x80000000, v3\n  v_lshrrev_b32_e32 v4, 24, v4\n"
    "  v_and_b32_e32 v5, 0x7fffffff, v3\n  v_min_f32_e32 v5, 0x43700000, v5\n"
    "  v_cmp_le_u32_e32 vcc, 0x3a800000, v5\n  v_cndmask_b32_e32 v5, 0, v5, vcc\n"
    "  v_add_u32_e32 v6, 0x00080000, v5\n  v_lshrrev_b32_e32 v6, 20, v6\n"
    "  v_subrev_u32_e32 v6, 952, v6\n"
    "  v_mul_f32_e32 v7, 0x44800000, v5\n  v_add_f32_e32 v7, 0.5, v7\n"
    "  v_cvt_u32_f32_e32 v7, v7\n  v_min_u32_e32 v7, 7, v7\n"
    "  v_cmp_gt_u32_e32 vcc, 0x3c000000, v5\n  v_cndmask_b32_e32 v8, v6, v7, vcc\n"
    "  v_min_u32_e32 v8, 0x7f, v8\n  v_cmp_ne_u32_e32 vcc, 0, v8\n"
    "  v_or_b32_e32 v6, v8, v4\n  v_cndmask_b32_e32 v8, 0, v6, vcc\n"
    "  global_store_byte v1, v8, s[6:7]\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

/* ---- 4. Fused CISPO/DAPO/GRPO + Schulman K3-KL (zero [G*T, V] logits!) - */
struct ka_cispo {
    uint64_t hidden_va, lm_head_va, targets_va, old_logp_va, ref_logp_va, adv_va;
    uint64_t out_logp_va, out_loss_va, out_lse_va, d_hidden_va;
    uint32_t num_tokens, hidden_dim, vocab_size, flags; /* bit0: bf16, bit1: has_ref */
    float eps_low, eps_high, kl_beta, inv_scale;
};

static void emit_cispo_wave_dot(struct ops_sb *s, int s_a, int s_b, int s_d, int s_bf16,
                                int v_res, int v_i, int v_off, int v_va, int v_vb,
                                int s_tmp, const char *lbl) {
    ops_sb_add(s,
        "  v_mov_b32_e32 v%d, 0\n  v_mov_b32_e32 v%d, v0\n"
        ".L%s_lp:\n"
        "  v_cmp_gt_u32_e32 vcc, s%d, v%d\n  s_and_saveexec_b64 s[50:51], vcc\n"
        "  s_cbranch_execz .L%s_dn\n"
        "  s_cmp_eq_u32 s%d, 0\n  s_cbranch_scc0 .L%s_16\n"
        "  v_lshlrev_b32_e32 v%d, 2, v%d\n"
        "  global_load_dword v%d, v%d, s[%d:%d]\n  global_load_dword v%d, v%d, s[%d:%d]\n"
        "  s_waitcnt vmcnt(0)\n  s_branch .L%s_f\n"
        ".L%s_16:\n"
        "  v_lshlrev_b32_e32 v%d, 1, v%d\n"
        "  global_load_ushort v%d, v%d, s[%d:%d]\n  global_load_ushort v%d, v%d, s[%d:%d]\n"
        "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v%d, 16, v%d\n  v_lshlrev_b32_e32 v%d, 16, v%d\n"
        ".L%s_f:\n  v_fma_f32 v%d, v%d, v%d, v%d\n"
        "  s_mov_b64 exec, s[50:51]\n  v_add_u32_e32 v%d, 64, v%d\n  s_branch .L%s_lp\n"
        ".L%s_dn:\n  s_mov_b64 exec, s[50:51]\n",
        v_res, v_i, lbl, s_d, v_i, lbl, s_bf16, lbl,
        v_off, v_i, v_va, v_off, s_a, s_a + 1, v_vb, v_off, s_b, s_b + 1, lbl,
        lbl, v_off, v_i, v_va, v_off, s_a, s_a + 1, v_vb, v_off, s_b, s_b + 1,
        v_va, v_va, v_vb, v_vb,
        lbl, v_res, v_va, v_vb, v_res, v_i, v_i, lbl, lbl);
    ops_emit_wave64_sum_f32(s, v_res, s_tmp);
}

static char *gen_cispo_lse(void) {
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_cispo_lse\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 24\n  .sgprs 60\n  .kernarg_size 112\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* hidden, lm_head */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* targets, old_logp */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* ref_logp, adv */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x30\n" /* out_logp, out_loss */
        "  s_load_dwordx2 s[44:45], s[0:1], 0x40\n" /* out_lse */
        "  s_load_dwordx4 s[20:23], s[0:1], 0x50\n" /* T, D, V, flags */
        "  s_load_dwordx4 s[24:27], s[0:1], 0x60\n" /* eps_lo, eps_hi, kl_beta, inv_scale */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshl_b32 s28, s2, 2\n  s_load_dword s29, s[8:9], s28\n  s_waitcnt lgkmcnt(0)\n"
        "  s_cmp_lt_i32 s29, 0\n  s_cbranch_scc0 .Lact\n"
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n  s_and_saveexec_b64 s[50:51], vcc\n"
        "  v_mov_b32_e32 v1, s28\n  v_mov_b32_e32 v2, 0\n"
        "  global_store_dword v1, v2, s[16:17]\n  global_store_dword v1, v2, s[18:19]\n"
        "  global_store_dword v1, v2, s[44:45]\n  s_waitcnt vmcnt(0)\n  s_endpgm\n"
        ".Lact:\n"
        "  s_and_b32 s30, s23, 1\n  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc0 .Ls16\n"
        "  s_lshl_b32 s31, s21, 2\n  s_branch .Lsok\n"
        ".Ls16:\n  s_lshl_b32 s31, s21, 1\n"
        ".Lsok:\n"
        "  s_mul_i32 s32, s2, s31\n  s_mul_hi_u32 s33, s2, s31\n"
        "  s_add_u32 s4, s4, s32\n  s_addc_u32 s5, s5, s33\n"
        "  v_mov_b32_e32 v10, 0xff7fffff\n  v_mov_b32_e32 v11, 0\n  v_mov_b32_e32 v12, 0\n"
        "  s_mov_b32 s34, s6\n  s_mov_b32 s35, s7\n  s_mov_b32 s36, 0\n"
        ".Lvl:\n  s_cmp_lt_u32 s36, s22\n  s_cbranch_scc0 .Lvd\n");
    emit_cispo_wave_dot(&s, 4, 34, 21, 30, 1, 2, 3, 4, 5, 38, "clse");
    ops_sb_add(&s,
        "  v_max_f32_e32 v13, v10, v1\n"
        "  v_sub_f32_e32 v14, v10, v13\n  v_mul_f32_e32 v14, 0x3fb8aa3b, v14\n"
        "  v_exp_f32_e32 v14, v14\n  s_nop 0\n"
        "  v_sub_f32_e32 v15, v1, v13\n  v_mul_f32_e32 v15, 0x3fb8aa3b, v15\n"
        "  v_exp_f32_e32 v15, v15\n  s_nop 0\n"
        "  v_fma_f32 v11, v11, v14, v15\n  v_mov_b32_e32 v10, v13\n"
        "  s_cmp_eq_u32 s36, s29\n  s_cbranch_scc0 .Lnt\n  v_mov_b32_e32 v12, v1\n"
        ".Lnt:\n  s_add_u32 s34, s34, s31\n  s_addc_u32 s35, s35, 0\n"
        "  s_add_u32 s36, s36, 1\n  s_branch .Lvl\n"
        ".Lvd:\n"
        "  v_log_f32_e32 v14, v11\n  s_nop 0\n  v_mov_b32_e32 v19, 0x3f317218\n"
        "  v_fma_f32 v10, v14, v19, v10\n" /* lse */
        "  v_sub_f32_e32 v16, v12, v10\n"  /* log_pi = z_target - lse */
        "  ; Load old_logp (s40), adv (s41), optional ref_logp (s42)\n"
        "  s_load_dword s40, s[10:11], s28\n  s_load_dword s41, s[14:15], s28\n"
        "  s_mov_b32 s42, 0\n"
        "  s_and_b32 s43, s23, 2\n  s_cmp_eq_u32 s43, 0\n  s_cbranch_scc1 .Lnr\n"
        "  s_load_dword s42, s[12:13], s28\n"
        ".Lnr:\n  s_waitcnt lgkmcnt(0)\n"
        "  ; ratio = exp(clamp(log_pi - old_logp, -20, 20)); clipped = clamp(ratio, 1-eps_lo, 1+eps_hi)\n"
        "  v_subrev_f32_e32 v17, s40, v16\n"
        "  v_max_f32_e32 v17, 0xc1a00000, v17\n  v_min_f32_e32 v17, 0x41a00000, v17\n"
        "  v_mul_f32_e32 v17, 0x3fb8aa3b, v17\n  v_exp_f32_e32 v17, v17\n  s_nop 0\n"
        "  v_mov_b32_e32 v18, 1.0\n  v_subrev_f32_e32 v18, s24, v18\n" /* 1 - eps_lo */
        "  v_mov_b32_e32 v19, 1.0\n  v_add_f32_e32 v19, s25, v19\n"    /* 1 + eps_hi */
        "  v_max_f32_e32 v17, v18, v17\n  v_min_f32_e32 v17, v19, v17\n" /* clipped_ratio */
        "  ; CISPO objective = -clipped_ratio * adv * log_pi + kl_beta * K3_KL\n"
        "  v_mul_f32_e32 v20, s41, v17\n  v_mul_f32_e32 v20, v20, v16\n"
        "  v_xor_b32_e32 v20, 0x80000000, v20\n"
        "  s_and_b32 s43, s23, 2\n  s_cmp_eq_u32 s43, 0\n  s_cbranch_scc1 .Lwr\n"
        "  ; K3-KL = exp(ref - log_pi) - (ref - log_pi) - 1\n"
        "  v_sub_f32_e32 v21, s42, v16\n"
        "  v_max_f32_e32 v21, 0xc1a00000, v21\n  v_min_f32_e32 v21, 0x41a00000, v21\n"
        "  v_mul_f32_e32 v22, 0x3fb8aa3b, v21\n  v_exp_f32_e32 v22, v22\n  s_nop 0\n"
        "  v_sub_f32_e32 v22, v22, v21\n  v_subrev_f32_e32 v22, 1.0, v22\n"
        "  v_mul_f32_e32 v22, s26, v22\n  v_add_f32_e32 v20, v20, v22\n"
        ".Lwr:\n"
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n  s_and_saveexec_b64 s[50:51], vcc\n"
        "  v_mov_b32_e32 v1, s28\n"
        "  global_store_dword v1, v16, s[16:17]\n" /* out_logp */
        "  global_store_dword v1, v20, s[18:19]\n" /* out_loss */
        "  global_store_dword v1, v10, s[44:45]\n" /* out_lse */
        "  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

static char *gen_cispo_dhidden(void) {
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_cispo_dhidden\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 24\n  .sgprs 60\n  .kernarg_size 112\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* hidden, lm_head */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* targets, old_logp */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* ref_logp, adv */
        "  s_load_dwordx2 s[16:17], s[0:1], 0x30\n" /* out_logp */
        "  s_load_dwordx4 s[44:47], s[0:1], 0x40\n" /* out_lse=s[44:45], d_hidden=s[46:47] */
        "  s_load_dwordx4 s[20:23], s[0:1], 0x50\n" /* T, D, V, flags */
        "  s_load_dwordx4 s[24:27], s[0:1], 0x60\n" /* eps_lo, eps_hi, kl_beta, inv_scale */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; Advance d_hidden to d_hidden[t, 0] and zero it\n"
        "  s_lshl_b32 s48, s21, 2\n  s_mul_i32 s32, s2, s48\n  s_mul_hi_u32 s33, s2, s48\n"
        "  s_add_u32 s46, s46, s32\n  s_addc_u32 s47, s47, s33\n"
        "  v_mov_b32_e32 v2, v0\n  v_mov_b32_e32 v3, 0\n"
        ".Lzlp:\n  v_cmp_gt_u32_e32 vcc, s21, v2\n  s_and_saveexec_b64 s[50:51], vcc\n"
        "  s_cbranch_execz .Lzdn\n  v_lshlrev_b32_e32 v4, 2, v2\n"
        "  global_store_dword v4, v3, s[46:47]\n  s_mov_b64 exec, s[50:51]\n"
        "  v_add_u32_e32 v2, 64, v2\n  s_branch .Lzlp\n"
        ".Lzdn:\n  s_mov_b64 exec, s[50:51]\n  s_waitcnt vmcnt(0)\n"
        "  s_lshl_b32 s28, s2, 2\n  s_load_dword s29, s[8:9], s28\n  s_waitcnt lgkmcnt(0)\n"
        "  s_cmp_lt_i32 s29, 0\n  s_cbranch_scc1 .Ldone\n"
        "  s_cmp_ge_u32 s29, s22\n  s_cbranch_scc1 .Ldone\n"
        "  ; Compute scalar g_lp = dL/d_log_pi = (-clipped_ratio*adv + kl_beta*(1 - exp(ref - log_pi))) * inv_scale\n"
        "  s_load_dword s40, s[10:11], s28\n  s_load_dword s41, s[14:15], s28\n"
        "  s_load_dword s42, s[16:17], s28\n  s_load_dword s49, s[44:45], s28\n" /* log_pi, lse */
        "  s_mov_b32 s43, 0\n"
        "  s_and_b32 s30, s23, 2\n  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc1 .Lnr\n"
        "  s_load_dword s43, s[12:13], s28\n"
        ".Lnr:\n  s_waitcnt lgkmcnt(0)\n"
        "  v_mov_b32_e32 v16, s42\n  v_subrev_f32_e32 v17, s40, v16\n"
        "  v_max_f32_e32 v17, 0xc1a00000, v17\n  v_min_f32_e32 v17, 0x41a00000, v17\n"
        "  v_mul_f32_e32 v17, 0x3fb8aa3b, v17\n  v_exp_f32_e32 v17, v17\n  s_nop 0\n"
        "  v_mov_b32_e32 v18, 1.0\n  v_subrev_f32_e32 v18, s24, v18\n"
        "  v_mov_b32_e32 v19, 1.0\n  v_add_f32_e32 v19, s25, v19\n"
        "  v_max_f32_e32 v17, v18, v17\n  v_min_f32_e32 v17, v19, v17\n"
        "  v_mul_f32_e32 v20, s41, v17\n  v_xor_b32_e32 v20, 0x80000000, v20\n" /* -clipped * adv */
        "  s_and_b32 s30, s23, 2\n  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc1 .Lnkl\n"
        "  v_sub_f32_e32 v21, s43, v16\n"
        "  v_max_f32_e32 v21, 0xc1a00000, v21\n  v_min_f32_e32 v21, 0x41a00000, v21\n"
        "  v_mul_f32_e32 v21, 0x3fb8aa3b, v21\n  v_exp_f32_e32 v21, v21\n  s_nop 0\n"
        "  v_sub_f32_e32 v21, 1.0, v21\n  v_mul_f32_e32 v21, s26, v21\n"
        "  v_add_f32_e32 v20, v20, v21\n"
        ".Lnkl:\n"
        "  v_mul_f32_e32 v20, s27, v20\n" /* v20 = g_lp */
        "  ; d_hidden[t, :] = g_lp * lm_head[target, :] - g_lp * sum_v p_v * lm_head[v, :]\n"
        "  s_and_b32 s30, s23, 1\n  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc0 .Ls16\n"
        "  s_lshl_b32 s31, s21, 2\n  s_branch .Lsok\n"
        ".Ls16:\n  s_lshl_b32 s31, s21, 1\n"
        ".Lsok:\n"
        "  s_mul_i32 s32, s2, s31\n  s_mul_hi_u32 s33, s2, s31\n"
        "  s_add_u32 s4, s4, s32\n  s_addc_u32 s5, s5, s33\n"
        "  ; First add g_lp * lm_head[target, :]\n"
        "  s_mul_i32 s32, s29, s31\n  s_mul_hi_u32 s33, s29, s31\n"
        "  s_add_u32 s34, s6, s32\n  s_addc_u32 s35, s7, s33\n"
        "  v_mov_b32_e32 v2, v0\n"
        ".Lta:\n  v_cmp_gt_u32_e32 vcc, s21, v2\n  s_and_saveexec_b64 s[50:51], vcc\n"
        "  s_cbranch_execz .Ltad\n  v_lshlrev_b32_e32 v3, 2, v2\n"
        "  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc0 .Lt16\n"
        "  global_load_dword v5, v3, s[34:35]\n  s_waitcnt vmcnt(0)\n  s_branch .Ltf\n"
        ".Lt16:\n  v_lshlrev_b32_e32 v6, 1, v2\n  global_load_ushort v5, v6, s[34:35]\n"
        "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v5, 16, v5\n"
        ".Ltf:\n  v_mul_f32_e32 v5, v20, v5\n  global_store_dword v3, v5, s[46:47]\n"
        "  s_waitcnt vmcnt(0)\n  s_mov_b64 exec, s[50:51]\n  v_add_u32_e32 v2, 64, v2\n  s_branch .Lta\n"
        ".Ltad:\n  s_mov_b64 exec, s[50:51]\n"
        "  ; Subtract g_lp * sum_v p_v * lm_head[v, :]\n"
        "  v_xor_b32_e32 v20, 0x80000000, v20\n" /* -g_lp */
        "  s_mov_b32 s34, s6\n  s_mov_b32 s35, s7\n  s_mov_b32 s36, 0\n"
        ".Lvl:\n  s_cmp_lt_u32 s36, s22\n  s_cbranch_scc0 .Ldone\n");
    emit_cispo_wave_dot(&s, 4, 34, 21, 30, 1, 2, 3, 4, 5, 38, "cdh");
    ops_sb_add(&s,
        "  v_subrev_f32_e32 v10, s49, v1\n  v_mul_f32_e32 v10, 0x3fb8aa3b, v10\n"
        "  v_exp_f32_e32 v10, v10\n  s_nop 0\n  v_mul_f32_e32 v10, v10, v20\n"
        "  v_mov_b32_e32 v2, v0\n"
        ".Lva:\n  v_cmp_gt_u32_e32 vcc, s21, v2\n  s_and_saveexec_b64 s[50:51], vcc\n"
        "  s_cbranch_execz .Lvad\n  v_lshlrev_b32_e32 v3, 2, v2\n"
        "  global_load_dword v4, v3, s[46:47]\n"
        "  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc0 .Lv16\n"
        "  global_load_dword v5, v3, s[34:35]\n  s_waitcnt vmcnt(0)\n  s_branch .Lvf\n"
        ".Lv16:\n  v_lshlrev_b32_e32 v6, 1, v2\n  global_load_ushort v5, v6, s[34:35]\n"
        "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v5, 16, v5\n"
        ".Lvf:\n  v_fma_f32 v4, v10, v5, v4\n  global_store_dword v3, v4, s[46:47]\n"
        "  s_waitcnt vmcnt(0)\n  s_mov_b64 exec, s[50:51]\n  v_add_u32_e32 v2, 64, v2\n  s_branch .Lva\n"
        ".Lvad:\n  s_mov_b64 exec, s[50:51]\n"
        "  s_add_u32 s34, s34, s31\n  s_addc_u32 s35, s35, 0\n"
        "  s_add_u32 s36, s36, 1\n  s_branch .Lvl\n"
        ".Ldone:\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 5. High-Speed Q4 Decode GEMV, Fused Q4 FFN SwiGLU, Split-K GQA ---- */
struct ka_decode_q4 {
    uint64_t x_va, w_va, s_va, y_va;
    uint32_t n_out, k_in, residual_add, pad;
};

static char *gen_decode_q4_gemv(void) {
    /* Grid = {N, 1, 1}, WG = {64, 1, 1}: 1 wave64 per output row, arbitrary K%32==0!
     * Each lane processes 2 consecutive elements (1 packed Q4 byte) per 128-elem stride! */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_decode_q4_gemv\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 16\n  .sgprs 28\n  .kernarg_size 48\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* x, w_q4 */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* scales, y */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* N, K, res_add */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshr_b32 s16, s13, 1\n" /* row_bytes_q4 = K / 2 */
        "  s_lshr_b32 s17, s13, 5\n" /* row_blks = K / 32 */
        "  s_lshl_b32 s18, s17, 2\n" /* row_bytes_s = (K / 32) * 4 */
        "  s_mul_i32 s20, s2, s16\n  s_mul_hi_u32 s21, s2, s16\n"
        "  s_add_u32 s6, s6, s20\n  s_addc_u32 s7, s7, s21\n"
        "  s_mul_i32 s20, s2, s18\n  s_mul_hi_u32 s21, s2, s18\n"
        "  s_add_u32 s8, s8, s20\n  s_addc_u32 s9, s9, s21\n"
        "  v_mov_b32_e32 v1, 0\n" /* acc */
        "  v_mov_b32_e32 v2, v0\n" /* byte idx in [0, K/2) */
        ".Llp:\n"
        "  v_cmp_gt_u32_e32 vcc, s16, v2\n  s_and_saveexec_b64 s[22:23], vcc\n"
        "  s_cbranch_execz .Ldn\n"
        "  global_load_ubyte v3, v2, s[6:7]\n" /* 2 nibbles */
        "  v_lshrrev_b32_e32 v4, 4, v2\n  v_lshlrev_b32_e32 v4, 2, v4\n" /* blk * 4 */
        "  global_load_dword v5, v4, s[8:9]\n" /* block scale */
        "  v_lshlrev_b32_e32 v6, 3, v2\n" /* (byte*2)*4 = byte*8 */
        "  global_load_dwordx2 v[8:9], v6, s[4:5]\n" /* x[2*b], x[2*b+1] */
        "  s_waitcnt vmcnt(0)\n"
        "  v_and_b32_e32 v10, 15, v3\n  v_cvt_f32_u32_e32 v10, v10\n"
        "  v_subrev_f32_e32 v10, 0x41000000, v10\n" /* q0 - 8.0f */
        "  v_lshrrev_b32_e32 v11, 4, v3\n  v_cvt_f32_u32_e32 v11, v11\n"
        "  v_subrev_f32_e32 v11, 0x41000000, v11\n" /* q1 - 8.0f */
        "  v_mul_f32_e32 v10, v10, v8\n  v_fma_f32 v10, v11, v9, v10\n"
        "  v_fma_f32 v1, v10, v5, v1\n"
        "  s_mov_b64 exec, s[22:23]\n  v_add_u32_e32 v2, 64, v2\n  s_branch .Llp\n"
        ".Ldn:\n  s_mov_b64 exec, s[22:23]\n");
    ops_emit_wave64_sum_f32(&s, 1, 24);
    ops_sb_add(&s,
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n  s_and_saveexec_b64 s[22:23], vcc\n"
        "  s_lshl_b32 s25, s2, 2\n  v_mov_b32_e32 v2, s25\n"
        "  s_cmp_eq_u32 s14, 0\n  s_cbranch_scc1 .Lst\n"
        "  global_load_dword v3, v2, s[10:11]\n  s_waitcnt vmcnt(0)\n"
        "  v_add_f32_e32 v1, v1, v3\n"
        ".Lst:\n  global_store_dword v2, v1, s[10:11]\n  s_waitcnt vmcnt(0)\n"
        "  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

struct ka_decode_ffn_q4 {
    uint64_t x_va, wg_va, sg_va, wu_va, su_va, y_va;
    uint32_t n_inter, k_in;
};

static char *gen_decode_ffn_q4(void) {
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_decode_ffn_q4\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 20\n  .sgprs 36\n  .kernarg_size 56\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* x, wg */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* sg, wu */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* su, y */
        "  s_load_dwordx2 s[16:17], s[0:1], 0x30\n" /* N_inter, K */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshr_b32 s18, s17, 1\n  s_lshr_b32 s19, s17, 5\n  s_lshl_b32 s20, s19, 2\n"
        "  s_mul_i32 s22, s2, s18\n  s_mul_hi_u32 s23, s2, s18\n"
        "  s_add_u32 s6, s6, s22\n   s_addc_u32 s7, s7, s23\n"
        "  s_add_u32 s10, s10, s22\n s_addc_u32 s11, s11, s23\n"
        "  s_mul_i32 s22, s2, s20\n  s_mul_hi_u32 s23, s2, s20\n"
        "  s_add_u32 s8, s8, s22\n   s_addc_u32 s9, s9, s23\n"
        "  s_add_u32 s12, s12, s22\n s_addc_u32 s13, s13, s23\n"
        "  v_mov_b32_e32 v1, 0\n  v_mov_b32_e32 v2, 0\n  v_mov_b32_e32 v3, v0\n"
        ".Llp:\n  v_cmp_gt_u32_e32 vcc, s18, v3\n  s_and_saveexec_b64 s[24:25], vcc\n"
        "  s_cbranch_execz .Ldn\n"
        "  global_load_ubyte v4, v3, s[6:7]\n  global_load_ubyte v5, v3, s[10:11]\n"
        "  v_lshrrev_b32_e32 v6, 4, v3\n  v_lshlrev_b32_e32 v6, 2, v6\n"
        "  global_load_dword v7, v6, s[8:9]\n  global_load_dword v8, v6, s[12:13]\n"
        "  v_lshlrev_b32_e32 v9, 3, v3\n  global_load_dwordx2 v[10:11], v9, s[4:5]\n"
        "  s_waitcnt vmcnt(0)\n"
        "  v_and_b32_e32 v12, 15, v4\n  v_cvt_f32_u32_e32 v12, v12\n  v_subrev_f32_e32 v12, 0x41000000, v12\n"
        "  v_lshrrev_b32_e32 v13, 4, v4\n  v_cvt_f32_u32_e32 v13, v13\n  v_subrev_f32_e32 v13, 0x41000000, v13\n"
        "  v_mul_f32_e32 v12, v12, v10\n  v_fma_f32 v12, v13, v11, v12\n  v_fma_f32 v1, v12, v7, v1\n"
        "  v_and_b32_e32 v12, 15, v5\n  v_cvt_f32_u32_e32 v12, v12\n  v_subrev_f32_e32 v12, 0x41000000, v12\n"
        "  v_lshrrev_b32_e32 v13, 4, v5\n  v_cvt_f32_u32_e32 v13, v13\n  v_subrev_f32_e32 v13, 0x41000000, v13\n"
        "  v_mul_f32_e32 v12, v12, v10\n  v_fma_f32 v12, v13, v11, v12\n  v_fma_f32 v2, v12, v8, v2\n"
        "  s_mov_b64 exec, s[24:25]\n  v_add_u32_e32 v3, 64, v3\n  s_branch .Llp\n"
        ".Ldn:\n  s_mov_b64 exec, s[24:25]\n");
    ops_emit_wave64_sum_f32(&s, 1, 26);
    ops_emit_wave64_sum_f32(&s, 2, 26);
    ops_sb_add(&s,
        "  v_mul_f32_e32 v4, 0xbfb8aa3b, v1\n  v_exp_f32_e32 v4, v4\n  s_nop 0\n"
        "  v_add_f32_e32 v4, 1.0, v4\n  v_rcp_f32_e32 v4, v4\n  s_nop 0\n"
        "  v_mul_f32_e32 v1, v1, v4\n  v_mul_f32_e32 v1, v1, v2\n"
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n  s_and_saveexec_b64 s[24:25], vcc\n"
        "  s_lshl_b32 s27, s2, 2\n  v_mov_b32_e32 v3, s27\n"
        "  global_store_dword v3, v1, s[14:15]\n  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

struct ka_decode_gqa {
    uint64_t q_va, k_va, v_va, po_va, plse_va, out_va;
    uint32_t heads_q, heads_kv, seq_len, head_dim, split_k;
    float sm_scale;
};

static char *gen_decode_gqa_s1(void) {
    /* Grid = {split_k, heads_q, 1}, WG = {64, 1, 1}. Supports head_dim <= 128. */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_decode_gqa_s1\n"
        "  .wave64\n  .workgroup_id x y\n"
        "  .vgprs 28\n  .sgprs 48\n  .kernarg_size 72\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* q, k */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* v, po */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* plse, out */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x30\n" /* Hq, Hkv, S, D */
        "  s_load_dwordx2 s[20:21], s[0:1], 0x40\n" /* split_k, sm_scale */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; hq = s3, sk = s2; hkv = (hq * Hkv) / Hq\n"
        "  s_mov_b32 s22, 0\n  s_mul_i32 s23, s3, s17\n"
        ".Lhkv:\n  s_cmp_ge_u32 s23, s16\n  s_cbranch_scc0 .Lhkvd\n"
        "  s_sub_u32 s23, s23, s16\n  s_add_u32 s22, s22, 1\n  s_branch .Lhkv\n"
        ".Lhkvd:\n"
        "  s_lshl_b32 s24, s19, 2\n" /* row_bytes = D * 4 */
        "  s_mul_i32 s25, s3, s24\n  s_add_u32 s4, s4, s25\n  s_addc_u32 s5, s5, 0\n"
        "  ; Load q[hq] -> (v10, v11)\n"
        "  v_mov_b32_e32 v10, 0\n  v_mov_b32_e32 v11, 0\n  v_add_u32_e32 v1, 64, v0\n"
        "  v_cmp_gt_u32_e32 vcc, s19, v0\n  s_and_saveexec_b64 s[36:37], vcc\n"
        "  v_lshlrev_b32_e32 v2, 2, v0\n  global_load_dword v10, v2, s[4:5]\n"
        "  s_mov_b64 exec, s[36:37]\n"
        "  v_cmp_gt_u32_e32 vcc, s19, v1\n  s_and_saveexec_b64 s[36:37], vcc\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n  global_load_dword v11, v2, s[4:5]\n"
        "  s_mov_b64 exec, s[36:37]\n  s_waitcnt vmcnt(0)\n"
        "  ; Split range: chunk = (S + split_k - 1) / split_k via loop; k0 = sk*chunk, k1 = min(S, k0+chunk)\n"
        "  s_add_u32 s26, s18, s20\n  s_sub_u32 s26, s26, 1\n  s_mov_b32 s27, 0\n"
        ".Lch:\n  s_cmp_ge_u32 s26, s20\n  s_cbranch_scc0 .Lchd\n"
        "  s_sub_u32 s26, s26, s20\n  s_add_u32 s27, s27, 1\n  s_branch .Lch\n"
        ".Lchd:\n"
        "  s_mul_i32 s28, s2, s27\n  s_add_u32 s29, s28, s27\n  s_min_u32 s29, s29, s18\n"
        "  ; Advance K, V to (hkv * S + k0)\n"
        "  s_mul_i32 s30, s22, s18\n  s_add_u32 s30, s30, s28\n"
        "  s_mul_i32 s31, s30, s24\n  s_mul_hi_u32 s32, s30, s24\n"
        "  s_add_u32 s6, s6, s31\n  s_addc_u32 s7, s7, s32\n"
        "  s_add_u32 s8, s8, s31\n  s_addc_u32 s9, s9, s32\n"
        "  v_mov_b32_e32 v12, 0\n  v_mov_b32_e32 v13, 0\n"
        "  v_mov_b32_e32 v14, 0xff7fffff\n  v_mov_b32_e32 v15, 0\n"
        "  s_mov_b32 s33, s28\n"
        ".Lkl:\n  s_cmp_lt_u32 s33, s29\n  s_cbranch_scc0 .Lkd\n"
        "  v_mov_b32_e32 v16, 0\n  v_mov_b32_e32 v17, 0\n"
        "  v_mov_b32_e32 v18, 0\n  v_mov_b32_e32 v19, 0\n"
        "  v_cmp_gt_u32_e32 vcc, s19, v0\n  s_and_saveexec_b64 s[36:37], vcc\n"
        "  v_lshlrev_b32_e32 v2, 2, v0\n  global_load_dword v16, v2, s[6:7]\n"
        "  global_load_dword v18, v2, s[8:9]\n  s_mov_b64 exec, s[36:37]\n"
        "  v_cmp_gt_u32_e32 vcc, s19, v1\n  s_and_saveexec_b64 s[36:37], vcc\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n  global_load_dword v17, v2, s[6:7]\n"
        "  global_load_dword v19, v2, s[8:9]\n  s_mov_b64 exec, s[36:37]\n  s_waitcnt vmcnt(0)\n"
        "  v_mul_f32_e32 v20, v10, v16\n  v_fma_f32 v20, v11, v17, v20\n");
    ops_emit_wave64_sum_f32(&s, 20, 38);
    ops_sb_add(&s,
        "  v_mul_f32_e32 v20, s21, v20\n  v_max_f32_e32 v21, v14, v20\n"
        "  v_sub_f32_e32 v22, v14, v21\n  v_mul_f32_e32 v22, 0x3fb8aa3b, v22\n"
        "  v_exp_f32_e32 v22, v22\n  s_nop 0\n"
        "  v_sub_f32_e32 v23, v20, v21\n  v_mul_f32_e32 v23, 0x3fb8aa3b, v23\n"
        "  v_exp_f32_e32 v23, v23\n  s_nop 0\n"
        "  v_fma_f32 v15, v15, v22, v23\n"
        "  v_mul_f32_e32 v12, v12, v22\n  v_fma_f32 v12, v23, v18, v12\n"
        "  v_mul_f32_e32 v13, v13, v22\n  v_fma_f32 v13, v23, v19, v13\n"
        "  v_mov_b32_e32 v14, v21\n"
        "  s_add_u32 s6, s6, s24\n  s_addc_u32 s7, s7, 0\n"
        "  s_add_u32 s8, s8, s24\n  s_addc_u32 s9, s9, 0\n"
        "  s_add_u32 s33, s33, 1\n  s_branch .Lkl\n"
        ".Lkd:\n"
        "  ; Normalize partial O and compute partial LSE (-FLT_MAX if empty split)\n"
        "  v_cmp_lt_f32_e32 vcc, 0, v15\n"
        "  v_max_f32_e32 v22, 0x0d800000, v15\n  v_rcp_f32_e32 v23, v22\n  v_log_f32_e32 v24, v22\n  s_nop 0\n"
        "  v_mul_f32_e32 v12, v12, v23\n  v_mul_f32_e32 v13, v13, v23\n"
        "  v_mov_b32_e32 v25, 0x3f317218\n  v_fma_f32 v24, v24, v25, v14\n"
        "  v_mov_b32_e32 v26, 0xff7fffff\n  v_cndmask_b32_e32 v14, v26, v24, vcc\n"
        "  v_cndmask_b32_e32 v12, 0, v12, vcc\n  v_cndmask_b32_e32 v13, 0, v13, vcc\n"
        "  ; Store partial_lse[hq * split_k + sk] and partial_out[(hq * split_k + sk) * D]\n"
        "  s_mul_i32 s34, s3, s20\n  s_add_u32 s34, s34, s2\n"
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n  s_and_saveexec_b64 s[36:37], vcc\n"
        "  s_lshl_b32 s35, s34, 2\n  v_mov_b32_e32 v2, s35\n"
        "  global_store_dword v2, v14, s[12:13]\n  s_mov_b64 exec, s[36:37]\n"
        "  s_mul_i32 s31, s34, s24\n  s_mul_hi_u32 s32, s34, s24\n"
        "  s_add_u32 s10, s10, s31\n  s_addc_u32 s11, s11, s32\n"
        "  v_cmp_gt_u32_e32 vcc, s19, v0\n  s_and_saveexec_b64 s[36:37], vcc\n"
        "  v_lshlrev_b32_e32 v2, 2, v0\n  global_store_dword v2, v12, s[10:11]\n"
        "  s_mov_b64 exec, s[36:37]\n"
        "  v_cmp_gt_u32_e32 vcc, s19, v1\n  s_and_saveexec_b64 s[36:37], vcc\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n  global_store_dword v2, v13, s[10:11]\n"
        "  s_mov_b64 exec, s[36:37]\n  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

static char *gen_decode_gqa_s2(void) {
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_decode_gqa_s2\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 20\n  .sgprs 36\n  .kernarg_size 72\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* v=s[8:9], po=s[10:11] */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* plse=s[12:13], out=s[14:15] */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x30\n" /* Hq, Hkv, S, D */
        "  s_load_dword s20, s[0:1], 0x40\n"        /* split_k */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; hq = s2\n"
        "  s_lshl_b32 s24, s19, 2\n" /* D * 4 */
        "  s_mul_i32 s25, s2, s24\n  s_add_u32 s14, s14, s25\n  s_addc_u32 s15, s15, 0\n"
        "  s_mul_i32 s26, s2, s20\n" /* base_sk = hq * split_k */
        "  s_lshl_b32 s27, s26, 2\n  s_add_u32 s12, s12, s27\n  s_addc_u32 s13, s13, 0\n"
        "  s_mul_i32 s28, s26, s24\n  s_mul_hi_u32 s29, s26, s24\n"
        "  s_add_u32 s10, s10, s28\n  s_addc_u32 s11, s11, s29\n"
        "  v_add_u32_e32 v1, 64, v0\n"
        "  v_mov_b32_e32 v12, 0\n  v_mov_b32_e32 v13, 0\n"
        "  v_mov_b32_e32 v14, 0xff7fffff\n  v_mov_b32_e32 v15, 0\n"
        "  s_mov_b32 s30, 0\n"
        ".Lsl:\n  s_cmp_lt_u32 s30, s20\n  s_cbranch_scc0 .Lsd\n"
        "  s_lshl_b32 s31, s30, 2\n  s_load_dword s32, s[12:13], s31\n  s_waitcnt lgkmcnt(0)\n"
        "  v_mov_b32_e32 v16, 0\n  v_mov_b32_e32 v17, 0\n"
        "  v_cmp_gt_u32_e32 vcc, s19, v0\n  s_and_saveexec_b64 s[32:33], vcc\n"
        "  v_lshlrev_b32_e32 v2, 2, v0\n  global_load_dword v16, v2, s[10:11]\n"
        "  s_mov_b64 exec, s[32:33]\n"
        "  v_cmp_gt_u32_e32 vcc, s19, v1\n  s_and_saveexec_b64 s[32:33], vcc\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n  global_load_dword v17, v2, s[10:11]\n"
        "  s_mov_b64 exec, s[32:33]\n  s_waitcnt vmcnt(0)\n"
        "  ; Reload plse[sk] into s34 (s32 was used for saveexec)\n"
        "  s_load_dword s34, s[12:13], s31\n  s_waitcnt lgkmcnt(0)\n"
        "  v_mov_b32_e32 v18, s34\n  v_max_f32_e32 v19, v14, v18\n"
        "  v_sub_f32_e32 v3, v14, v19\n  v_mul_f32_e32 v3, 0x3fb8aa3b, v3\n"
        "  v_exp_f32_e32 v3, v3\n  s_nop 0\n"
        "  v_sub_f32_e32 v4, v18, v19\n  v_mul_f32_e32 v4, 0x3fb8aa3b, v4\n"
        "  v_exp_f32_e32 v4, v4\n  s_nop 0\n"
        "  v_fma_f32 v15, v15, v3, v4\n"
        "  v_mul_f32_e32 v12, v12, v3\n  v_fma_f32 v12, v4, v16, v12\n"
        "  v_mul_f32_e32 v13, v13, v3\n  v_fma_f32 v13, v4, v17, v13\n"
        "  v_mov_b32_e32 v14, v19\n"
        "  s_add_u32 s10, s10, s24\n  s_addc_u32 s11, s11, 0\n"
        "  s_add_u32 s30, s30, 1\n  s_branch .Lsl\n"
        ".Lsd:\n"
        "  v_max_f32_e32 v15, 0x0d800000, v15\n  v_rcp_f32_e32 v15, v15\n  s_nop 0\n"
        "  v_mul_f32_e32 v12, v12, v15\n  v_mul_f32_e32 v13, v13, v15\n"
        "  v_cmp_gt_u32_e32 vcc, s19, v0\n  s_and_saveexec_b64 s[32:33], vcc\n"
        "  v_lshlrev_b32_e32 v2, 2, v0\n  global_store_dword v2, v12, s[14:15]\n"
        "  s_mov_b64 exec, s[32:33]\n"
        "  v_cmp_gt_u32_e32 vcc, s19, v1\n  s_and_saveexec_b64 s[32:33], vcc\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n  global_store_dword v2, v13, s[14:15]\n"
        "  s_mov_b64 exec, s[32:33]\n  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- Module Lookup & Public Entry Points ------------------------------- */

const char *ops_qat_rlvr_kernel_src(enum kiln_ops_kid kid, char **owned_out) {
    *owned_out = NULL;
    switch (kid) {
    case OPS_KID_HADAMARD_FHT:    *owned_out = gen_hadamard_fht(); return *owned_out;
    case OPS_KID_QUEST_GSQ_FWD:   *owned_out = gen_quest_gsq_fwd(); return *owned_out;
    case OPS_KID_QUEST_GSQ_BWD:   return k_quest_gsq_bwd_src;
    case OPS_KID_REPACK_BF16_Q4:  return k_repack_bf16_q4_src;
    case OPS_KID_REPACK_BF16_FP8: return k_repack_bf16_fp8_src;
    case OPS_KID_CISPO_LSE:       *owned_out = gen_cispo_lse(); return *owned_out;
    case OPS_KID_CISPO_DHIDDEN:   *owned_out = gen_cispo_dhidden(); return *owned_out;
    case OPS_KID_DECODE_Q4_GEMV:  *owned_out = gen_decode_q4_gemv(); return *owned_out;
    case OPS_KID_DECODE_FFN_Q4:   *owned_out = gen_decode_ffn_q4(); return *owned_out;
    case OPS_KID_DECODE_GQA_S1:   *owned_out = gen_decode_gqa_s1(); return *owned_out;
    case OPS_KID_DECODE_GQA_S2:   *owned_out = gen_decode_gqa_s2(); return *owned_out;
    default: return NULL;
    }
}

int kiln_ops_hadamard_fht(kiln_ops_ctx *ctx, const kiln_gpu_buffer *x,
                            kiln_gpu_buffer *y, uint32_t rows, uint32_t cols,
                            uint32_t block_size, enum kiln_ops_dtype io_dtype) {
    if (!ctx || !x || !y || !rows || !cols || (block_size != 64u && block_size != 128u) ||
        (cols % block_size) != 0)
        return -EINVAL;
    struct ka_fht ka = {
        .x_va = kiln_gpu_buffer_address(x), .y_va = kiln_gpu_buffer_address(y),
        .rows = rows, .cols = cols, .block_size = block_size,
        .is_bf16 = (io_dtype == KILN_DTYPE_BF16) ? 1u : 0u,
    };
    return ops_launch(ctx, OPS_KID_HADAMARD_FHT, 64u, 1u, 1u,
                      cols / block_size, rows, 1u, &ka, 1);
}

int kiln_ops_quest_gsq_fwd(kiln_ops_ctx *ctx, const kiln_gpu_buffer *x,
                             kiln_gpu_buffer *y_q, kiln_gpu_buffer *out_alpha_f32,
                             uint32_t rows, uint32_t cols, enum kiln_qat_mode mode,
                             float scale_mult, float tau, enum kiln_ops_dtype io_dtype) {
    if (!ctx || !x || !y_q || !out_alpha_f32 || !rows || !cols) return -EINVAL;
    struct ka_quest_gsq ka = {
        .a_va = kiln_gpu_buffer_address(x), .b_va = kiln_gpu_buffer_address(y_q),
        .alpha_va = kiln_gpu_buffer_address(out_alpha_f32), .out_va = 0ULL,
        .rows = rows, .cols = cols, .mode = (uint32_t)mode,
        .is_bf16 = (io_dtype == KILN_DTYPE_BF16) ? 1u : 0u,
        .mult = (scale_mult == 0.0f) ? 1.0f : scale_mult,
        .tau = (tau <= 0.0f) ? 1.0f : tau,
    };
    return ops_launch(ctx, OPS_KID_QUEST_GSQ_FWD, 64u, 1u, 1u, rows, 1u, 1u, &ka, 1);
}

int kiln_ops_quest_gsq_bwd(kiln_ops_ctx *ctx, const kiln_gpu_buffer *dy,
                             const kiln_gpu_buffer *x, const kiln_gpu_buffer *alpha_f32,
                             kiln_gpu_buffer *dx, uint32_t rows, uint32_t cols,
                             enum kiln_qat_mode mode, float clip_mult, float tau,
                             enum kiln_ops_dtype io_dtype) {
    if (!ctx || !dy || !x || !alpha_f32 || !dx || !rows || !cols) return -EINVAL;
    struct ka_quest_gsq ka = {
        .a_va = kiln_gpu_buffer_address(dy), .b_va = kiln_gpu_buffer_address(x),
        .alpha_va = kiln_gpu_buffer_address(alpha_f32),
        .out_va = kiln_gpu_buffer_address(dx),
        .rows = rows, .cols = cols, .mode = (uint32_t)mode,
        .is_bf16 = (io_dtype == KILN_DTYPE_BF16) ? 1u : 0u,
        .mult = (clip_mult == 0.0f) ? 1.0f : clip_mult,
        .tau = (tau <= 0.0f) ? 1.0f : tau,
    };
    return ops_launch(ctx, OPS_KID_QUEST_GSQ_BWD, 256u, 1u, 1u,
                      (cols + 255u) / 256u, rows, 1u, &ka, 1);
}

int kiln_ops_repack_bf16_to_q4(kiln_ops_ctx *ctx, const kiln_gpu_buffer *w_bf16,
                                 kiln_gpu_buffer *out_q4_nibbles,
                                 kiln_gpu_buffer *out_q4_scales_f32,
                                 uint32_t rows, uint32_t cols) {
    if (!ctx || !w_bf16 || !out_q4_nibbles || !out_q4_scales_f32 || !rows || !cols || (cols & 31u))
        return -EINVAL;
    uint32_t total_blocks = rows * (cols / 32u);
    struct ka_repack_q4 ka = {
        .src_va = kiln_gpu_buffer_address(w_bf16),
        .q4_va = kiln_gpu_buffer_address(out_q4_nibbles),
        .scales_va = kiln_gpu_buffer_address(out_q4_scales_f32),
        .total_blocks = total_blocks, .pad = 0,
    };
    return ops_launch(ctx, OPS_KID_REPACK_BF16_Q4, 64u, 1u, 1u,
                      (total_blocks + 1u) / 2u, 1u, 1u, &ka, 1);
}

int kiln_ops_repack_bf16_to_fp8(kiln_ops_ctx *ctx, const kiln_gpu_buffer *w_bf16,
                                  kiln_gpu_buffer *out_fp8, uint64_t count, float inv_scale) {
    if (!ctx || !w_bf16 || !out_fp8 || !count || count > UINT32_MAX) return -EINVAL;
    struct ka_repack_fp8 ka = {
        .src_va = kiln_gpu_buffer_address(w_bf16),
        .dst_va = kiln_gpu_buffer_address(out_fp8),
        .count = (uint32_t)count,
        .inv_scale = (inv_scale == 0.0f) ? 1.0f : inv_scale,
    };
    return ops_launch(ctx, OPS_KID_REPACK_BF16_FP8, 256u, 1u, 1u,
                      ((uint32_t)count + 255u) / 256u, 1u, 1u, &ka, 1);
}

int kiln_ops_cispo_kl_loss(kiln_ops_ctx *ctx, const struct kiln_ops_cispo_desc *d) {
    if (!ctx || !d || !d->hidden || !d->lm_head || !d->targets || !d->old_logp ||
        !d->advantages || !d->out_logp || !d->out_loss || !d->out_lse ||
        !d->num_tokens || !d->hidden_dim || !d->vocab_size)
        return -EINVAL;
    struct ka_cispo ka = {
        .hidden_va = kiln_gpu_buffer_address(d->hidden),
        .lm_head_va = kiln_gpu_buffer_address(d->lm_head),
        .targets_va = kiln_gpu_buffer_address(d->targets),
        .old_logp_va = kiln_gpu_buffer_address(d->old_logp),
        .ref_logp_va = d->ref_logp ? kiln_gpu_buffer_address(d->ref_logp) : 0ULL,
        .adv_va = kiln_gpu_buffer_address(d->advantages),
        .out_logp_va = kiln_gpu_buffer_address(d->out_logp),
        .out_loss_va = kiln_gpu_buffer_address(d->out_loss),
        .out_lse_va = kiln_gpu_buffer_address(d->out_lse),
        .d_hidden_va = d->d_hidden ? kiln_gpu_buffer_address(d->d_hidden) : 0ULL,
        .num_tokens = d->num_tokens, .hidden_dim = d->hidden_dim, .vocab_size = d->vocab_size,
        .flags = (d->dtype == KILN_DTYPE_BF16 ? 1u : 0u) |
                 ((d->ref_logp && d->kl_beta > 0.0f) ? 2u : 0u),
        .eps_low = d->eps_low, .eps_high = d->eps_high,
        .kl_beta = d->kl_beta,
        .inv_scale = (d->inv_scale == 0.0f) ? (1.0f / (float)d->num_tokens) : d->inv_scale,
    };
    int r = ops_launch(ctx, OPS_KID_CISPO_LSE, 64u, 1u, 1u, d->num_tokens, 1u, 1u, &ka, 1);
    if (r != 0) return r;
    if (d->d_hidden) {
        r = ops_launch(ctx, OPS_KID_CISPO_DHIDDEN, 64u, 1u, 1u, d->num_tokens, 1u, 1u, &ka, 1);
    }
    return r;
}

int kiln_ops_decode_q4_gemv(kiln_ops_ctx *ctx, const kiln_gpu_buffer *x_f32,
                              const kiln_gpu_buffer *w_q4_nibbles,
                              const kiln_gpu_buffer *w_q4_scales_f32,
                              kiln_gpu_buffer *y_f32, uint32_t n_out, uint32_t k_in,
                              int residual_add) {
    if (!ctx || !x_f32 || !w_q4_nibbles || !w_q4_scales_f32 || !y_f32 ||
        !n_out || !k_in || (k_in & 31u))
        return -EINVAL;
    struct ka_decode_q4 ka = {
        .x_va = kiln_gpu_buffer_address(x_f32),
        .w_va = kiln_gpu_buffer_address(w_q4_nibbles),
        .s_va = kiln_gpu_buffer_address(w_q4_scales_f32),
        .y_va = kiln_gpu_buffer_address(y_f32),
        .n_out = n_out, .k_in = k_in, .residual_add = residual_add ? 1u : 0u, .pad = 0,
    };
    return ops_launch(ctx, OPS_KID_DECODE_Q4_GEMV, 64u, 1u, 1u, n_out, 1u, 1u, &ka, 1);
}

int kiln_ops_decode_ffn_q4_swiglu(kiln_ops_ctx *ctx, const kiln_gpu_buffer *x_f32,
                                    const kiln_gpu_buffer *w_gate_q4,
                                    const kiln_gpu_buffer *s_gate_f32,
                                    const kiln_gpu_buffer *w_up_q4,
                                    const kiln_gpu_buffer *s_up_f32,
                                    kiln_gpu_buffer *y_f32, uint32_t n_inter, uint32_t k_in) {
    if (!ctx || !x_f32 || !w_gate_q4 || !s_gate_f32 || !w_up_q4 || !s_up_f32 || !y_f32 ||
        !n_inter || !k_in || (k_in & 31u))
        return -EINVAL;
    struct ka_decode_ffn_q4 ka = {
        .x_va = kiln_gpu_buffer_address(x_f32),
        .wg_va = kiln_gpu_buffer_address(w_gate_q4),
        .sg_va = kiln_gpu_buffer_address(s_gate_f32),
        .wu_va = kiln_gpu_buffer_address(w_up_q4),
        .su_va = kiln_gpu_buffer_address(s_up_f32),
        .y_va = kiln_gpu_buffer_address(y_f32),
        .n_inter = n_inter, .k_in = k_in,
    };
    return ops_launch(ctx, OPS_KID_DECODE_FFN_Q4, 64u, 1u, 1u, n_inter, 1u, 1u, &ka, 1);
}

int kiln_ops_decode_gqa_flash(kiln_ops_ctx *ctx, const kiln_gpu_buffer *q_f32,
                                const kiln_gpu_buffer *k_cache_f32,
                                const kiln_gpu_buffer *v_cache_f32,
                                kiln_gpu_buffer *partial_out_f32,
                                kiln_gpu_buffer *partial_lse_f32,
                                kiln_gpu_buffer *out_f32,
                                uint32_t heads_q, uint32_t heads_kv,
                                uint32_t seq_len, uint32_t head_dim, uint32_t split_k) {
    if (!ctx || !q_f32 || !k_cache_f32 || !v_cache_f32 || !partial_out_f32 ||
        !partial_lse_f32 || !out_f32 || !heads_q || !heads_kv || !seq_len ||
        !head_dim || head_dim > 128u || !split_k || (heads_q % heads_kv) != 0)
        return -EINVAL;
    struct ka_decode_gqa ka = {
        .q_va = kiln_gpu_buffer_address(q_f32),
        .k_va = kiln_gpu_buffer_address(k_cache_f32),
        .v_va = kiln_gpu_buffer_address(v_cache_f32),
        .po_va = kiln_gpu_buffer_address(partial_out_f32),
        .plse_va = kiln_gpu_buffer_address(partial_lse_f32),
        .out_va = kiln_gpu_buffer_address(out_f32),
        .heads_q = heads_q, .heads_kv = heads_kv,
        .seq_len = seq_len, .head_dim = head_dim, .split_k = split_k,
        .sm_scale = 1.0f / sqrtf((float)head_dim),
    };
    if (kiln_gpu_vendor(ctx->gpu) == KILN_GPU_VENDOR_NVIDIA && head_dim == 128u) {
        uint32_t g = heads_q / heads_kv;
        uint32_t cpkv = (g + 3u) / 4u;
        int r = ops_launch_nv_fast(ctx, NV_FAST_DECODE_GQA_GRP_S1, 256u, 1u, 1u,
                                   split_k, heads_kv * cpkv, 1u, &ka, 1);
        if (r != 0) return r;
        return ops_launch_nv_fast(ctx, NV_FAST_DECODE_GQA_GRP_S2, 32u, 1u, 1u,
                                  heads_q, 1u, 1u, &ka, 1);
    }
    int r = ops_launch(ctx, OPS_KID_DECODE_GQA_S1, 64u, 1u, 1u, split_k, heads_q, 1u, &ka, 1);
    if (r != 0) return r;
    return ops_launch(ctx, OPS_KID_DECODE_GQA_S2, 64u, 1u, 1u, heads_q, 1u, 1u, &ka, 1);
}

int kiln_ops_decode_gqa_flash_batch(kiln_ops_ctx *ctx,
                                    const kiln_gpu_buffer *q_f32,
                                    const kiln_gpu_buffer *k_cache_f32,
                                    const kiln_gpu_buffer *v_cache_f32,
                                    kiln_gpu_buffer *partial_o_f32,
                                    kiln_gpu_buffer *partial_lse_f32,
                                    kiln_gpu_buffer *out_f32,
                                    uint32_t num_q_tokens,
                                    uint32_t heads_q, uint32_t heads_kv,
                                    uint32_t seq_len, uint32_t head_dim,
                                    uint32_t split_k, int causal) {
    if (!ctx || !q_f32 || !k_cache_f32 || !v_cache_f32 || !partial_o_f32 ||
        !partial_lse_f32 || !out_f32 || !num_q_tokens || !heads_q || !heads_kv ||
        !seq_len || !head_dim || head_dim > 128u || !split_k ||
        (heads_q % heads_kv) != 0)
        return -EINVAL;
    if (causal && seq_len < num_q_tokens) return -EINVAL;

    if (num_q_tokens == 1u) {
        return kiln_ops_decode_gqa_flash(ctx, q_f32, k_cache_f32, v_cache_f32,
                                         partial_o_f32, partial_lse_f32, out_f32,
                                         heads_q, heads_kv, seq_len, head_dim, split_k);
    }

    if (kiln_gpu_vendor(ctx->gpu) == KILN_GPU_VENDOR_NVIDIA &&
        head_dim == 128u && num_q_tokens <= 8u) {
        struct {
            uint64_t q_va, k_va, v_va, po_va, plse_va, out_va;
            uint32_t num_q, heads_q, heads_kv, seq_len, head_dim, split_k, causal;
            float sm_scale;
        } ka = {
            .q_va = kiln_gpu_buffer_address(q_f32),
            .k_va = kiln_gpu_buffer_address(k_cache_f32),
            .v_va = kiln_gpu_buffer_address(v_cache_f32),
            .po_va = kiln_gpu_buffer_address(partial_o_f32),
            .plse_va = kiln_gpu_buffer_address(partial_lse_f32),
            .out_va = kiln_gpu_buffer_address(out_f32),
            .num_q = num_q_tokens,
            .heads_q = heads_q,
            .heads_kv = heads_kv,
            .seq_len = seq_len,
            .head_dim = head_dim,
            .split_k = split_k,
            .causal = causal ? 1u : 0u,
            .sm_scale = 1.0f / sqrtf((float)head_dim),
        };
        int r = ops_launch_nv_fast(ctx, NV_FAST_DECODE_GQA_BATCH_S1, 256u, 1u, 1u,
                                   split_k, heads_q, 1u, &ka, 1);
        if (r != 0) return r;
        return ops_launch_nv_fast(ctx, NV_FAST_DECODE_GQA_BATCH_S2, 32u, 1u, 1u,
                                  heads_q, num_q_tokens, 1u, &ka, 1);
    }

    if (causal) return -ENOTSUP;

    uint64_t q_base    = kiln_gpu_buffer_address(q_f32);
    uint64_t k_base    = kiln_gpu_buffer_address(k_cache_f32);
    uint64_t v_base    = kiln_gpu_buffer_address(v_cache_f32);
    uint64_t po_base   = kiln_gpu_buffer_address(partial_o_f32);
    uint64_t plse_base = kiln_gpu_buffer_address(partial_lse_f32);
    uint64_t out_base  = kiln_gpu_buffer_address(out_f32);
    uint64_t q_stride    = (uint64_t)heads_q * head_dim * 4u;
    uint64_t po_stride   = (uint64_t)heads_q * split_k * head_dim * 4u;
    uint64_t plse_stride = (uint64_t)heads_q * split_k * 4u;
    float sm_scale = 1.0f / sqrtf((float)head_dim);

    for (uint32_t m = 0; m < num_q_tokens; ++m) {
        struct ka_decode_gqa ka = {
            .q_va = q_base + (uint64_t)m * q_stride,
            .k_va = k_base,
            .v_va = v_base,
            .po_va = po_base + (uint64_t)m * po_stride,
            .plse_va = plse_base + (uint64_t)m * plse_stride,
            .out_va = out_base + (uint64_t)m * q_stride,
            .heads_q = heads_q,
            .heads_kv = heads_kv,
            .seq_len = seq_len,
            .head_dim = head_dim,
            .split_k = split_k,
            .sm_scale = sm_scale,
        };
        int r = ops_launch(ctx, OPS_KID_DECODE_GQA_S1, 64u, 1u, 1u,
                           split_k, heads_q, 1u, &ka, 1);
        if (r != 0) return r;
        r = ops_launch(ctx, OPS_KID_DECODE_GQA_S2, 64u, 1u, 1u,
                       heads_q, 1u, 1u, &ka, 1);
        if (r != 0) return r;
    }
    return 0;
}
