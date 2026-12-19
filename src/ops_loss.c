/* SPDX-License-Identifier: MIT */
/* libamdoss_ops Module 2: Cut-Cross-Entropy (zero [T, V] HBM materialization),
 * Top-K JSD / Self-KL distillation, Direct BF16 Cross-Entropy, and Rho-1
 * Selective Token Backprop. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "ops_internal.h"

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Kernarg layout shared by CCE_LSE, CCE_DHIDDEN, CCE_DWEIGHT (112 bytes). */
struct ka_cce {
    uint64_t hidden_va;
    uint64_t lm_head_va;
    uint64_t targets_va;
    uint64_t tok_w_va;
    uint64_t tea_ids_va;
    uint64_t tea_probs_va;
    uint64_t out_loss_va;
    uint64_t out_lse_va;
    uint64_t d_hidden_va;
    uint64_t d_lm_head_va;
    uint32_t num_tokens;
    uint32_t hidden_dim;
    uint32_t vocab_size;
    uint32_t kl_topk;
    float kl_weight;
    float inv_scale;
    uint32_t flags; /* bit0: bf16, bit1: has_tok_w, bit2: zero_dw */
    uint32_t pad;
};

/* Helper: emit a wave-cooperative dot product dot(row_a[0..D-1], row_b[0..D-1])
 * where s[s_a:s_a+1] = row_a base, s[s_b:s_b+1] = row_b base, s_d = D,
 * s_bf16 = (flags & 1). Result is broadcast in v_res across all 64 lanes.
 * Scratch VGPRs: v_i, v_off, v_va, v_vb; Scratch SGPR: s_tmp. */
static void emit_wave_dot(struct ops_sb *s, int s_a, int s_b, int s_d, int s_bf16,
                          int v_res, int v_i, int v_off, int v_va, int v_vb,
                          int s_tmp, const char *lbl) {
    ops_sb_add(s,
        "  v_mov_b32_e32 v%d, 0\n"
        "  v_mov_b32_e32 v%d, v0\n"
        ".L%s_lp:\n"
        "  v_cmp_gt_u32_e32 vcc, s%d, v%d\n"
        "  s_and_saveexec_b64 s[42:43], vcc\n"
        "  s_cbranch_execz .L%s_dn\n"
        "  s_cmp_eq_u32 s%d, 0\n  s_cbranch_scc0 .L%s_16\n"
        "  v_lshlrev_b32_e32 v%d, 2, v%d\n"
        "  global_load_dword v%d, v%d, s[%d:%d]\n"
        "  global_load_dword v%d, v%d, s[%d:%d]\n"
        "  s_waitcnt vmcnt(0)\n  s_branch .L%s_fma\n"
        ".L%s_16:\n"
        "  v_lshlrev_b32_e32 v%d, 1, v%d\n"
        "  global_load_ushort v%d, v%d, s[%d:%d]\n"
        "  global_load_ushort v%d, v%d, s[%d:%d]\n"
        "  s_waitcnt vmcnt(0)\n"
        "  v_lshlrev_b32_e32 v%d, 16, v%d\n"
        "  v_lshlrev_b32_e32 v%d, 16, v%d\n"
        ".L%s_fma:\n"
        "  v_fma_f32 v%d, v%d, v%d, v%d\n"
        "  s_mov_b64 exec, s[42:43]\n"
        "  v_add_u32_e32 v%d, 64, v%d\n"
        "  s_branch .L%s_lp\n"
        ".L%s_dn:\n"
        "  s_mov_b64 exec, s[42:43]\n",
        v_res, v_i, lbl, s_d, v_i, lbl, s_bf16, lbl,
        v_off, v_i, v_va, v_off, s_a, s_a + 1, v_vb, v_off, s_b, s_b + 1, lbl,
        lbl, v_off, v_i, v_va, v_off, s_a, s_a + 1, v_vb, v_off, s_b, s_b + 1,
        v_va, v_va, v_vb, v_vb,
        lbl, v_res, v_va, v_vb, v_res, v_i, v_i, lbl, lbl);
    ops_emit_wave64_sum_f32(s, v_res, s_tmp);
}

/* ---- 1. CCE Pass 1: Online LSE + Per-Token CE + Optional Top-K KL ------ */
static char *gen_cce_lse(void) {
    /* Grid = {T, 1, 1}, WG = {64, 1, 1}. Zero [T, V] logits materialized! */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_cce_lse\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 24\n  .sgprs 52\n  .kernarg_size 112\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* hidden=s[4:5], lm_head=s[6:7] */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* targets=s[8:9], tok_w=s[10:11] */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* tea_ids=s[12:13], tea_probs=s[14:15] */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x30\n" /* out_loss=s[16:17], out_lse=s[18:19] */
        "  s_load_dwordx4 s[20:23], s[0:1], 0x50\n" /* T=s20, D=s21, V=s22, kl_topk=s23 */
        "  s_load_dwordx4 s[24:27], s[0:1], 0x60\n" /* kl_w=s24, inv_scale=s25, flags=s26 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; s2 = token t; load target = targets[t]\n"
        "  s_lshl_b32 s28, s2, 2\n"
        "  s_load_dword s29, s[8:9], s28\n  s_waitcnt lgkmcnt(0)\n"
        "  ; If target < 0 (e.g. -100), write loss=0, lse=0 and exit\n"
        "  s_cmp_lt_i32 s29, 0\n  s_cbranch_scc0 .Lactive\n"
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n  s_and_saveexec_b64 s[42:43], vcc\n"
        "  v_mov_b32_e32 v1, s28\n  v_mov_b32_e32 v2, 0\n"
        "  global_store_dword v1, v2, s[16:17]\n"
        "  global_store_dword v1, v2, s[18:19]\n"
        "  s_waitcnt vmcnt(0)\n  s_endpgm\n"
        ".Lactive:\n"
        "  s_and_b32 s30, s26, 1\n" /* is_bf16 */
        "  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc0 .Lstr16\n"
        "  s_lshl_b32 s31, s21, 2\n  s_branch .Lstr_ok\n"
        ".Lstr16:\n  s_lshl_b32 s31, s21, 1\n" /* row_bytes = D * elem_size */
        ".Lstr_ok:\n"
        "  ; Advance hidden to hidden[t, 0]\n"
        "  s_mul_i32 s32, s2, s31\n  s_mul_hi_u32 s33, s2, s31\n"
        "  s_add_u32 s4, s4, s32\n  s_addc_u32 s5, s5, s33\n"
        "  ; Online LSE across v = 0..V-1 using wave-cooperative dot products\n"
        "  v_mov_b32_e32 v10, 0xff7fffff\n" /* m = -FLT_MAX */
        "  v_mov_b32_e32 v11, 0\n"          /* sum_exp = 0.0f */
        "  v_mov_b32_e32 v12, 0\n"          /* z_target */
        "  s_mov_b32 s34, s6\n  s_mov_b32 s35, s7\n" /* cur lm_head row ptr */
        "  s_mov_b32 s36, 0\n" /* v = 0 */
        ".Lvloop:\n"
        "  s_cmp_lt_u32 s36, s22\n  s_cbranch_scc0 .Lvdone\n");
    emit_wave_dot(&s, 4, 34, 21, 30, 1, 2, 3, 4, 5, 38, "lse");
    ops_sb_add(&s,
        "  ; Online LSE update: new_m = max(m, z); sum_exp = sum_exp * exp2((m-new_m)*log2e) + exp2((z-new_m)*log2e)\n"
        "  v_max_f32_e32 v13, v10, v1\n"
        "  v_sub_f32_e32 v14, v10, v13\n"
        "  v_mul_f32_e32 v14, 0x3fb8aa3b, v14\n" /* * log2(e) */
        "  v_exp_f32_e32 v14, v14\n  s_nop 0\n"
        "  v_sub_f32_e32 v15, v1, v13\n"
        "  v_mul_f32_e32 v15, 0x3fb8aa3b, v15\n"
        "  v_exp_f32_e32 v15, v15\n  s_nop 0\n"
        "  v_fma_f32 v11, v11, v14, v15\n"
        "  v_mov_b32_e32 v10, v13\n"
        "  s_cmp_eq_u32 s36, s29\n  s_cbranch_scc0 .Lnot_tgt\n"
        "  v_mov_b32_e32 v12, v1\n"
        ".Lnot_tgt:\n"
        "  s_add_u32 s34, s34, s31\n  s_addc_u32 s35, s35, 0\n"
        "  s_add_u32 s36, s36, 1\n  s_branch .Lvloop\n"
        ".Lvdone:\n"
        "  ; lse = m + log2(sum_exp) * ln(2) (0x3f317218)\n"
        "  v_log_f32_e32 v14, v11\n  s_nop 0\n"
        "  v_mov_b32_e32 v19, 0x3f317218\n"
        "  v_fma_f32 v10, v14, v19, v10\n" /* v10 = lse */
        "  v_sub_f32_e32 v16, v10, v12\n"         /* v16 = ce_loss = lse - z_target */
        "  ; Optional Top-K teacher KL blending: loss = (1 - kl_w)*ce + kl_w*sum_k p_tea*(lse - z_k)\n"
        "  s_cmp_eq_u32 s23, 0\n  s_cbranch_scc1 .Lstore_res\n"
        "  v_mov_b32_e32 v17, 0\n" /* kl_sum */
        "  s_mul_i32 s36, s2, s23\n  s_lshl_b32 s36, s36, 2\n" /* base byte off into tea arrays */
        "  s_mov_b32 s37, 0\n"
        ".Lklloop:\n"
        "  s_cmp_lt_u32 s37, s23\n  s_cbranch_scc0 .Lkldone\n"
        "  s_load_dword s39, s[12:13], s36\n" /* tid */
        "  s_load_dword s40, s[14:15], s36\n" /* p_tea */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_mul_i32 s32, s39, s31\n  s_mul_hi_u32 s33, s39, s31\n"
        "  s_add_u32 s34, s6, s32\n   s_addc_u32 s35, s7, s33\n");
    emit_wave_dot(&s, 4, 34, 21, 30, 1, 2, 3, 4, 5, 38, "lsekl");
    ops_sb_add(&s,
        "  v_sub_f32_e32 v18, v10, v1\n"  /* lse - z_k */
        "  v_mul_f32_e32 v18, s40, v18\n" /* p_tea * (lse - z_k) */
        "  v_add_f32_e32 v17, v17, v18\n"
        "  s_add_u32 s36, s36, 4\n  s_add_u32 s37, s37, 1\n  s_branch .Lklloop\n"
        ".Lkldone:\n"
        "  v_mov_b32_e32 v18, 1.0\n  v_subrev_f32_e32 v18, s24, v18\n" /* 1 - kl_w */
        "  v_mul_f32_e32 v16, v16, v18\n"
        "  v_mul_f32_e32 v17, s24, v17\n"
        "  v_add_f32_e32 v16, v16, v17\n"
        ".Lstore_res:\n"
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n  s_and_saveexec_b64 s[42:43], vcc\n"
        "  v_mov_b32_e32 v1, s28\n"
        "  global_store_dword v1, v16, s[16:17]\n"
        "  global_store_dword v1, v10, s[18:19]\n"
        "  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 2. CCE Pass 2: dHidden without [T, V] HBM Logits (Rho-1 Aware!) --- */
static char *gen_cce_dhidden(void) {
    /* Grid = {T, 1, 1}, WG = {64, 1, 1}. Skips masked Rho-1 tokens immediately! */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_cce_dhidden\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 24\n  .sgprs 52\n  .kernarg_size 112\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* hidden=s[4:5], lm_head=s[6:7] */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* targets=s[8:9], tok_w=s[10:11] */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* tea_ids=s[12:13], tea_probs=s[14:15] */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x30\n" /* out_loss, out_lse=s[18:19] */
        "  s_load_dwordx2 s[44:45], s[0:1], 0x40\n" /* d_hidden=s[44:45] */
        "  s_load_dwordx4 s[20:23], s[0:1], 0x50\n" /* T=s20, D=s21, V=s22, kl_topk=s23 */
        "  s_load_dwordx4 s[24:27], s[0:1], 0x60\n" /* kl_w=s24, inv_scale=s25, flags=s26 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshl_b32 s28, s2, 2\n"
        "  s_load_dword s29, s[8:9], s28\n"   /* target */
        "  s_load_dword s46, s[18:19], s28\n" /* lse */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; Determine w_t (tok_w[t] if flags&2 else inv_scale)\n"
        "  s_mov_b32 s47, s25\n"
        "  s_and_b32 s30, s26, 2\n  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc1 .Lw_ok\n"
        "  s_load_dword s47, s[10:11], s28\n  s_waitcnt lgkmcnt(0)\n"
        ".Lw_ok:\n"
        "  ; Advance d_hidden to d_hidden[t, 0] (always F32: stride = D * 4)\n"
        "  s_lshl_b32 s48, s21, 2\n"
        "  s_mul_i32 s32, s2, s48\n  s_mul_hi_u32 s33, s2, s48\n"
        "  s_add_u32 s44, s44, s32\n  s_addc_u32 s45, s45, s33\n"
        "  ; Zero d_hidden[t, 0..D-1]\n"
        "  v_mov_b32_e32 v2, v0\n  v_mov_b32_e32 v3, 0\n"
        ".Lzlp:\n"
        "  v_cmp_gt_u32_e32 vcc, s21, v2\n  s_and_saveexec_b64 s[42:43], vcc\n"
        "  s_cbranch_execz .Lzdn\n"
        "  v_lshlrev_b32_e32 v4, 2, v2\n  global_store_dword v4, v3, s[44:45]\n"
        "  s_mov_b64 exec, s[42:43]\n  v_add_u32_e32 v2, 64, v2\n  s_branch .Lzlp\n"
        ".Lzdn:\n  s_mov_b64 exec, s[42:43]\n  s_waitcnt vmcnt(0)\n"
        "  ; Early-out if target < 0 or w_t == 0.0f (Rho-1 skip!)\n"
        "  s_cmp_lt_i32 s29, 0\n  s_cbranch_scc1 .Ldone\n"
        "  s_cmp_eq_u32 s47, 0\n  s_cbranch_scc1 .Ldone\n"
        "  s_and_b32 s30, s26, 1\n" /* is_bf16 */
        "  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc0 .Lstr16\n"
        "  s_lshl_b32 s31, s21, 2\n  s_branch .Lstr_ok\n"
        ".Lstr16:\n  s_lshl_b32 s31, s21, 1\n"
        ".Lstr_ok:\n"
        "  s_mul_i32 s32, s2, s31\n  s_mul_hi_u32 s33, s2, s31\n"
        "  s_add_u32 s4, s4, s32\n  s_addc_u32 s5, s5, s33\n"
        "  ; Loop v = 0..V-1: d_hidden[t, :] += (p_v * w_t) * lm_head[v, :]\n"
        "  s_mov_b32 s34, s6\n  s_mov_b32 s35, s7\n  s_mov_b32 s36, 0\n"
        ".Lvloop:\n"
        "  s_cmp_lt_u32 s36, s22\n  s_cbranch_scc0 .Lvdone\n");
    emit_wave_dot(&s, 4, 34, 21, 30, 1, 2, 3, 4, 5, 38, "dh");
    ops_sb_add(&s,
        "  ; dp = exp2((z - lse) * log2e) * w_t\n"
        "  v_subrev_f32_e32 v10, s46, v1\n" /* v1 - s46 */
        "  v_mul_f32_e32 v10, 0x3fb8aa3b, v10\n"
        "  v_exp_f32_e32 v10, v10\n  s_nop 0\n"
        "  v_mul_f32_e32 v10, s47, v10\n"
        "  ; d_hidden[t, d] += dp * lm_head[v, d]\n"
        "  v_mov_b32_e32 v2, v0\n"
        ".Ldacc:\n"
        "  v_cmp_gt_u32_e32 vcc, s21, v2\n  s_and_saveexec_b64 s[42:43], vcc\n"
        "  s_cbranch_execz .Ldacc_dn\n"
        "  v_lshlrev_b32_e32 v3, 2, v2\n  global_load_dword v4, v3, s[44:45]\n"
        "  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc0 .Lda16\n"
        "  global_load_dword v5, v3, s[34:35]\n  s_waitcnt vmcnt(0)\n  s_branch .Lda_fma\n"
        ".Lda16:\n"
        "  v_lshlrev_b32_e32 v6, 1, v2\n  global_load_ushort v5, v6, s[34:35]\n"
        "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v5, 16, v5\n"
        ".Lda_fma:\n"
        "  v_fma_f32 v4, v10, v5, v4\n  global_store_dword v3, v4, s[44:45]\n"
        "  s_waitcnt vmcnt(0)\n  s_mov_b64 exec, s[42:43]\n"
        "  v_add_u32_e32 v2, 64, v2\n  s_branch .Ldacc\n"
        ".Ldacc_dn:\n  s_mov_b64 exec, s[42:43]\n"
        "  s_add_u32 s34, s34, s31\n  s_addc_u32 s35, s35, 0\n"
        "  s_add_u32 s36, s36, 1\n  s_branch .Lvloop\n"
        ".Lvdone:\n"
        "  ; Subtract target gradient: coeff = -(1 - kl_w_eff) * w_t\n"
        "  v_mov_b32_e32 v10, 1.0\n"
        "  s_cmp_eq_u32 s23, 0\n  s_cbranch_scc1 .Lno_kl_sub\n"
        "  v_subrev_f32_e32 v10, s24, v10\n"
        ".Lno_kl_sub:\n"
        "  v_mul_f32_e32 v10, s47, v10\n  v_xor_b32_e32 v10, 0x80000000, v10\n"
        "  s_mul_i32 s32, s29, s31\n  s_mul_hi_u32 s33, s29, s31\n"
        "  s_add_u32 s34, s6, s32\n   s_addc_u32 s35, s7, s33\n"
        "  v_mov_b32_e32 v2, v0\n"
        ".Ltgt_acc:\n"
        "  v_cmp_gt_u32_e32 vcc, s21, v2\n  s_and_saveexec_b64 s[42:43], vcc\n"
        "  s_cbranch_execz .Ltgt_dn\n"
        "  v_lshlrev_b32_e32 v3, 2, v2\n  global_load_dword v4, v3, s[44:45]\n"
        "  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc0 .Lta16\n"
        "  global_load_dword v5, v3, s[34:35]\n  s_waitcnt vmcnt(0)\n  s_branch .Lta_fma\n"
        ".Lta16:\n"
        "  v_lshlrev_b32_e32 v6, 1, v2\n  global_load_ushort v5, v6, s[34:35]\n"
        "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v5, 16, v5\n"
        ".Lta_fma:\n"
        "  v_fma_f32 v4, v10, v5, v4\n  global_store_dword v3, v4, s[44:45]\n"
        "  s_waitcnt vmcnt(0)\n  s_mov_b64 exec, s[42:43]\n"
        "  v_add_u32_e32 v2, 64, v2\n  s_branch .Ltgt_acc\n"
        ".Ltgt_dn:\n  s_mov_b64 exec, s[42:43]\n"
        "  ; Optional Top-K teacher subtraction: -kl_w * p_tea[k] * w_t * lm_head[tid[k], :]\n"
        "  s_cmp_eq_u32 s23, 0\n  s_cbranch_scc1 .Ldone\n"
        "  s_mul_i32 s36, s2, s23\n  s_lshl_b32 s36, s36, 2\n  s_mov_b32 s37, 0\n"
        ".Lkl_bwd:\n"
        "  s_cmp_lt_u32 s37, s23\n  s_cbranch_scc0 .Ldone\n"
        "  s_load_dword s39, s[12:13], s36\n  s_load_dword s40, s[14:15], s36\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  v_mov_b32_e32 v10, s40\n  v_mul_f32_e32 v10, s24, v10\n"
        "  v_mul_f32_e32 v10, s47, v10\n  v_xor_b32_e32 v10, 0x80000000, v10\n"
        "  s_mul_i32 s32, s39, s31\n  s_mul_hi_u32 s33, s39, s31\n"
        "  s_add_u32 s34, s6, s32\n   s_addc_u32 s35, s7, s33\n"
        "  v_mov_b32_e32 v2, v0\n"
        ".Lkl_acc:\n"
        "  v_cmp_gt_u32_e32 vcc, s21, v2\n  s_and_saveexec_b64 s[42:43], vcc\n"
        "  s_cbranch_execz .Lkl_adn\n"
        "  v_lshlrev_b32_e32 v3, 2, v2\n  global_load_dword v4, v3, s[44:45]\n"
        "  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc0 .Lka16\n"
        "  global_load_dword v5, v3, s[34:35]\n  s_waitcnt vmcnt(0)\n  s_branch .Lka_fma\n"
        ".Lka16:\n"
        "  v_lshlrev_b32_e32 v6, 1, v2\n  global_load_ushort v5, v6, s[34:35]\n"
        "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v5, 16, v5\n"
        ".Lka_fma:\n"
        "  v_fma_f32 v4, v10, v5, v4\n  global_store_dword v3, v4, s[44:45]\n"
        "  s_waitcnt vmcnt(0)\n  s_mov_b64 exec, s[42:43]\n"
        "  v_add_u32_e32 v2, 64, v2\n  s_branch .Lkl_acc\n"
        ".Lkl_adn:\n  s_mov_b64 exec, s[42:43]\n"
        "  s_add_u32 s36, s36, 4\n  s_add_u32 s37, s37, 1\n  s_branch .Lkl_bwd\n"
        ".Ldone:\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 3. CCE Pass 3: dLmHead without [T, V] HBM Logits (Rho-1 Aware!) --- */
static char *gen_cce_dweight(void) {
    /* Grid = {V, 1, 1}, WG = {64, 1, 1}. Each WG owns vocab row v = s2!
     * Skips every Rho-1 masked token immediately (saving 60-70% of lm_head bwd FLOPs!). */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_cce_dweight\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 24\n  .sgprs 52\n  .kernarg_size 112\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* hidden=s[4:5], lm_head=s[6:7] */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* targets=s[8:9], tok_w=s[10:11] */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* tea_ids=s[12:13], tea_probs=s[14:15] */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x30\n" /* out_loss, out_lse=s[18:19] */
        "  s_load_dwordx2 s[44:45], s[0:1], 0x48\n" /* d_lm_head=s[44:45] */
        "  s_load_dwordx4 s[20:23], s[0:1], 0x50\n" /* T=s20, D=s21, V=s22, kl_topk=s23 */
        "  s_load_dwordx4 s[24:27], s[0:1], 0x60\n" /* kl_w=s24, inv_scale=s25, flags=s26 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_and_b32 s30, s26, 1\n"
        "  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc0 .Lstr16\n"
        "  s_lshl_b32 s31, s21, 2\n  s_branch .Lstr_ok\n"
        ".Lstr16:\n  s_lshl_b32 s31, s21, 1\n"
        ".Lstr_ok:\n"
        "  ; Advance lm_head to lm_head[v, 0] and d_lm_head to d_lm_head[v, 0] (F32)\n"
        "  s_mul_i32 s32, s2, s31\n  s_mul_hi_u32 s33, s2, s31\n"
        "  s_add_u32 s6, s6, s32\n   s_addc_u32 s7, s7, s33\n"
        "  s_lshl_b32 s48, s21, 2\n"
        "  s_mul_i32 s32, s2, s48\n  s_mul_hi_u32 s33, s2, s48\n"
        "  s_add_u32 s44, s44, s32\n  s_addc_u32 s45, s45, s33\n"
        "  ; Optionally zero d_lm_head[v, 0..D-1] if flags & 4\n"
        "  s_and_b32 s28, s26, 4\n  s_cmp_eq_u32 s28, 0\n  s_cbranch_scc1 .Lno_zero\n"
        "  v_mov_b32_e32 v2, v0\n  v_mov_b32_e32 v3, 0\n"
        ".Lzlp:\n"
        "  v_cmp_gt_u32_e32 vcc, s21, v2\n  s_and_saveexec_b64 s[42:43], vcc\n"
        "  s_cbranch_execz .Lzdn\n"
        "  v_lshlrev_b32_e32 v4, 2, v2\n  global_store_dword v4, v3, s[44:45]\n"
        "  s_mov_b64 exec, s[42:43]\n  v_add_u32_e32 v2, 64, v2\n  s_branch .Lzlp\n"
        ".Lzdn:\n  s_mov_b64 exec, s[42:43]\n  s_waitcnt vmcnt(0)\n"
        ".Lno_zero:\n"
        "  s_mov_b32 s34, s4\n  s_mov_b32 s35, s5\n" /* cur hidden[t, 0] */
        "  s_mov_b32 s36, 0\n" /* t = 0 */
        ".Ltloop:\n"
        "  s_cmp_lt_u32 s36, s20\n  s_cbranch_scc0 .Ldone\n"
        "  s_lshl_b32 s28, s36, 2\n"
        "  s_load_dword s29, s[8:9], s28\n"   /* target[t] */
        "  s_load_dword s46, s[18:19], s28\n" /* lse[t] */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_cmp_lt_i32 s29, 0\n  s_cbranch_scc1 .Ltnext\n"
        "  s_mov_b32 s47, s25\n"
        "  s_and_b32 s37, s26, 2\n  s_cmp_eq_u32 s37, 0\n  s_cbranch_scc1 .Ltw_ok\n"
        "  s_load_dword s47, s[10:11], s28\n  s_waitcnt lgkmcnt(0)\n"
        ".Ltw_ok:\n"
        "  s_and_b32 s37, s47, 0x7fffffff\n"
        "  s_cmp_eq_u32 s37, 0\n  s_cbranch_scc1 .Ltnext\n");
    emit_wave_dot(&s, 34, 6, 21, 30, 1, 2, 3, 4, 5, 38, "dw");
    ops_sb_add(&s,
        "  ; p = exp2((z - lse[t]) * log2e)\n"
        "  v_subrev_f32_e32 v10, s46, v1\n"
        "  v_mul_f32_e32 v10, 0x3fb8aa3b, v10\n"
        "  v_exp_f32_e32 v10, v10\n  s_nop 0\n"
        "  ; If v == target[t], subtract (1 - kl_w_eff)\n"
        "  s_cmp_eq_u32 s2, s29\n  s_cbranch_scc0 .Lnot_tgt\n"
        "  v_mov_b32_e32 v11, 1.0\n"
        "  s_cmp_eq_u32 s23, 0\n  s_cbranch_scc1 .Lsub_one\n"
        "  v_subrev_f32_e32 v11, s24, v11\n"
        ".Lsub_one:\n  v_sub_f32_e32 v10, v10, v11\n"
        ".Lnot_tgt:\n"
        "  ; Optional Top-K teacher match check\n"
        "  s_cmp_eq_u32 s23, 0\n  s_cbranch_scc1 .Lscale_dp\n"
        "  s_mul_i32 s37, s36, s23\n  s_lshl_b32 s37, s37, 2\n  s_mov_b32 s39, 0\n"
        ".Lkl_chk:\n"
        "  s_cmp_lt_u32 s39, s23\n  s_cbranch_scc0 .Lscale_dp\n"
        "  s_load_dword s40, s[12:13], s37\n  s_waitcnt lgkmcnt(0)\n"
        "  s_cmp_eq_u32 s40, s2\n  s_cbranch_scc0 .Lkl_nxt\n"
        "  s_load_dword s41, s[14:15], s37\n  s_waitcnt lgkmcnt(0)\n"
        "  v_mov_b32_e32 v11, s41\n  v_mul_f32_e32 v11, s24, v11\n"
        "  v_sub_f32_e32 v10, v10, v11\n"
        ".Lkl_nxt:\n  s_add_u32 s37, s37, 4\n  s_add_u32 s39, s39, 1\n  s_branch .Lkl_chk\n"
        ".Lscale_dp:\n"
        "  v_mul_f32_e32 v10, s47, v10\n"
        "  v_mov_b32_e32 v2, v0\n"
        ".Lwacc:\n"
        "  v_cmp_gt_u32_e32 vcc, s21, v2\n  s_and_saveexec_b64 s[42:43], vcc\n"
        "  s_cbranch_execz .Lwacc_dn\n"
        "  v_lshlrev_b32_e32 v3, 2, v2\n  global_load_dword v4, v3, s[44:45]\n"
        "  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc0 .Lwa16\n"
        "  global_load_dword v5, v3, s[34:35]\n  s_waitcnt vmcnt(0)\n  s_branch .Lwa_fma\n"
        ".Lwa16:\n"
        "  v_lshlrev_b32_e32 v6, 1, v2\n  global_load_ushort v5, v6, s[34:35]\n"
        "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v5, 16, v5\n"
        ".Lwa_fma:\n"
        "  v_fma_f32 v4, v10, v5, v4\n  global_store_dword v3, v4, s[44:45]\n"
        "  s_waitcnt vmcnt(0)\n  s_mov_b64 exec, s[42:43]\n"
        "  v_add_u32_e32 v2, 64, v2\n  s_branch .Lwacc\n"
        ".Lwacc_dn:\n  s_mov_b64 exec, s[42:43]\n"
        ".Ltnext:\n"
        "  s_add_u32 s34, s34, s31\n  s_addc_u32 s35, s35, 0\n"
        "  s_add_u32 s36, s36, 1\n  s_branch .Ltloop\n"
        ".Ldone:\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 4. Direct Fused BF16 Cross-Entropy Fwd + Bwd (arbitrary V) -------- */
struct ka_ce_bf16 {
    uint64_t logits_va;
    uint64_t targets_va;
    uint64_t tok_w_va;
    uint64_t out_loss_va;
    uint64_t d_logits_va;
    uint32_t num_tokens;
    uint32_t vocab_size;
    float inv_scale;
    uint32_t has_tok_w;
    uint32_t pad[2];
};

static char *gen_ce_bf16_fb(void) {
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_ce_bf16_fb\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 20\n  .sgprs 36\n  .kernarg_size 64\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* logits=s[4:5], targets=s[6:7] */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* tok_w=s[8:9], out_loss=s[10:11] */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* d_logits=s[12:13], T=s14, V=s15 */
        "  s_load_dwordx2 s[16:17], s[0:1], 0x30\n" /* inv_scale=s16, has_tok_w=s17 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; Row s2 (token t): row_bytes = V * 2\n"
        "  s_lshl_b32 s18, s15, 1\n"
        "  s_mul_i32 s20, s2, s18\n  s_mul_hi_u32 s21, s2, s18\n"
        "  s_add_u32 s4, s4, s20\n   s_addc_u32 s5, s5, s21\n"
        "  s_add_u32 s12, s12, s20\n s_addc_u32 s13, s13, s21\n"
        "  s_lshl_b32 s22, s2, 2\n"
        "  s_load_dword s23, s[6:7], s22\n  s_waitcnt lgkmcnt(0)\n" /* target */
        "  s_mov_b32 s24, s16\n"
        "  s_cmp_eq_u32 s17, 0\n  s_cbranch_scc1 .Lw_ok\n"
        "  s_load_dword s24, s[8:9], s22\n  s_waitcnt lgkmcnt(0)\n"
        ".Lw_ok:\n"
        "  ; Pass 1: find row max (v1) and z_target (v12)\n"
        "  v_mov_b32_e32 v1, 0xff7fffff\n  v_mov_b32_e32 v2, v0\n"
        ".Lmax_lp:\n"
        "  v_cmp_gt_u32_e32 vcc, s15, v2\n  s_and_saveexec_b64 s[28:29], vcc\n"
        "  s_cbranch_execz .Lmax_dn\n"
        "  v_lshlrev_b32_e32 v3, 1, v2\n  global_load_ushort v4, v3, s[4:5]\n"
        "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v4, 16, v4\n"
        "  v_max_f32_e32 v1, v1, v4\n"
        "  s_mov_b64 exec, s[28:29]\n  v_add_u32_e32 v2, 64, v2\n  s_branch .Lmax_lp\n"
        ".Lmax_dn:\n  s_mov_b64 exec, s[28:29]\n");
    ops_emit_wave64_max_f32(&s, 1, 25);
    ops_sb_add(&s,
        "  ; Pass 2: sum_exp\n"
        "  v_mov_b32_e32 v5, 0\n  v_mov_b32_e32 v2, v0\n"
        ".Lsum_lp:\n"
        "  v_cmp_gt_u32_e32 vcc, s15, v2\n  s_and_saveexec_b64 s[28:29], vcc\n"
        "  s_cbranch_execz .Lsum_dn\n"
        "  v_lshlrev_b32_e32 v3, 1, v2\n  global_load_ushort v4, v3, s[4:5]\n"
        "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v4, 16, v4\n"
        "  v_sub_f32_e32 v4, v4, v1\n  v_mul_f32_e32 v4, 0x3fb8aa3b, v4\n"
        "  v_exp_f32_e32 v4, v4\n  s_nop 0\n  v_add_f32_e32 v5, v5, v4\n"
        "  s_mov_b64 exec, s[28:29]\n  v_add_u32_e32 v2, 64, v2\n  s_branch .Lsum_lp\n"
        ".Lsum_dn:\n  s_mov_b64 exec, s[28:29]\n");
    ops_emit_wave64_sum_f32(&s, 5, 25);
    ops_sb_add(&s,
        "  ; inv_sum = rcp(sum_exp); lse = max + log2(sum_exp)*ln(2)\n"
        "  v_rcp_f32_e32 v6, v5\n  v_log_f32_e32 v7, v5\n  s_nop 0\n"
        "  v_mov_b32_e32 v14, 0x3f317218\n"
        "  v_fma_f32 v7, v7, v14, v1\n"
        "  ; Lane 0 writes out_loss[t]\n"
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n  s_and_saveexec_b64 s[28:29], vcc\n"
        "  v_mov_b32_e32 v8, 0\n"
        "  s_cmp_lt_i32 s23, 0\n  s_cbranch_scc1 .Lwr_loss\n"
        "  v_mov_b32_e32 v9, s23\n  v_lshlrev_b32_e32 v9, 1, v9\n"
        "  global_load_ushort v10, v9, s[4:5]\n  s_waitcnt vmcnt(0)\n"
        "  v_lshlrev_b32_e32 v10, 16, v10\n  v_sub_f32_e32 v8, v7, v10\n"
        ".Lwr_loss:\n"
        "  v_mov_b32_e32 v9, s22\n  global_store_dword v9, v8, s[10:11]\n"
        "  s_waitcnt vmcnt(0)\n  s_mov_b64 exec, s[28:29]\n"
        "  ; Pass 3: write d_logits[t, v] = (target<0) ? 0 : (p_v - 1_{v==target}) * w_t\n"
        "  v_mov_b32_e32 v11, s24\n"
        "  s_cmp_lt_i32 s23, 0\n  s_cbranch_scc0 .Lbwd_lp_init\n"
        "  v_mov_b32_e32 v11, 0\n"
        ".Lbwd_lp_init:\n  v_mov_b32_e32 v2, v0\n"
        ".Lbwd_lp:\n"
        "  v_cmp_gt_u32_e32 vcc, s15, v2\n  s_and_saveexec_b64 s[28:29], vcc\n"
        "  s_cbranch_execz .Ldone\n"
        "  v_lshlrev_b32_e32 v3, 1, v2\n  global_load_ushort v4, v3, s[4:5]\n"
        "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v4, 16, v4\n"
        "  v_sub_f32_e32 v4, v4, v1\n  v_mul_f32_e32 v4, 0x3fb8aa3b, v4\n"
        "  v_exp_f32_e32 v4, v4\n  s_nop 0\n  v_mul_f32_e32 v4, v4, v6\n"
        "  v_cmp_eq_u32_e32 vcc, s23, v2\n"
        "  v_subrev_f32_e32 v12, 1.0, v4\n"
        "  v_cndmask_b32_e32 v4, v4, v12, vcc\n"
        "  v_mul_f32_e32 v4, v4, v11\n"
        "  v_lshrrev_b32_e32 v13, 16, v4\n  v_and_b32_e32 v13, 1, v13\n"
        "  v_add_u32_e32 v13, 0x7fff, v13\n  v_add_u32_e32 v4, v4, v13\n"
        "  v_lshrrev_b32_e32 v4, 16, v4\n"
        "  global_store_short v3, v4, s[12:13]\n"
        "  s_mov_b64 exec, s[28:29]\n  v_add_u32_e32 v2, 64, v2\n  s_branch .Lbwd_lp\n"
        ".Ldone:\n  s_mov_b64 exec, s[28:29]\n  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 5. Rho-1 Selective Token Gradient Mask ---------------------------- */
struct ka_rho1 {
    uint64_t loss_va;
    uint64_t ref_loss_va;
    uint64_t out_w_va;
    uint32_t num_tokens;
    float threshold;
    float kept_scale;
    uint32_t pad;
};

static const char k_rho1_mask_src[] =
    ".target gfx942\n.kernel ops_rho1_mask\n"
    "  .wave64\n  .workgroup_id x\n"
    "  .vgprs 8\n  .sgprs 20\n  .kernarg_size 40\n  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* loss=s[4:5], ref=s[6:7] */
    "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* out_w=s[8:9], T=s10, thresh=s11 */
    "  s_load_dword s12, s[0:1], 0x20\n"        /* kept_scale=s12 */
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s13, s2, 8\n  v_add_u32_e32 v1, s13, v0\n"
    "  v_cmp_gt_u32_e32 vcc, s10, v1\n  s_and_saveexec_b64 s[14:15], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  v_lshlrev_b32_e32 v2, 2, v1\n"
    "  global_load_dword v3, v2, s[4:5]\n"
    "  global_load_dword v4, v2, s[6:7]\n"
    "  s_waitcnt vmcnt(0)\n"
    "  v_sub_f32_e32 v3, v3, v4\n" /* excess = loss - ref_loss */
    "  v_cmp_le_f32_e32 vcc, s11, v3\n" /* thresh <= excess */
    "  v_mov_b32_e32 v5, 0\n  v_mov_b32_e32 v6, s12\n"
    "  v_cndmask_b32_e32 v5, v5, v6, vcc\n"
    "  global_store_dword v2, v5, s[8:9]\n"
    "  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

/* ---- Module Lookup & Public Entry Points ------------------------------- */

const char *ops_loss_kernel_src(enum amdoss_ops_kid kid, char **owned_out) {
    *owned_out = NULL;
    switch (kid) {
    case OPS_KID_CCE_LSE:      *owned_out = gen_cce_lse(); return *owned_out;
    case OPS_KID_CCE_DHIDDEN:  *owned_out = gen_cce_dhidden(); return *owned_out;
    case OPS_KID_CCE_DWEIGHT:  *owned_out = gen_cce_dweight(); return *owned_out;
    case OPS_KID_CE_BF16_FB:   *owned_out = gen_ce_bf16_fb(); return *owned_out;
    case OPS_KID_RHO1_MASK:    return k_rho1_mask_src;
    default: return NULL;
    }
}

int amdoss_ops_cut_cross_entropy_fb(amdoss_ops_ctx *ctx,
                                    const struct amdoss_ops_cce_desc *d) {
    if (!ctx || !d || !d->hidden || !d->lm_head || !d->targets ||
        !d->out_loss || !d->out_lse || !d->num_tokens || !d->hidden_dim || !d->vocab_size)
        return -EINVAL;
    if (d->dtype != AMDOSS_DTYPE_F32 && d->dtype != AMDOSS_DTYPE_BF16) return -EINVAL;
    if (d->kl_topk > 0 && (!d->teacher_topk_ids || !d->teacher_topk_probs)) return -EINVAL;

    struct ka_cce ka;
    memset(&ka, 0, sizeof(ka));
    ka.hidden_va = amdoss_gpu_buffer_address(d->hidden);
    ka.lm_head_va = amdoss_gpu_buffer_address(d->lm_head);
    ka.targets_va = amdoss_gpu_buffer_address(d->targets);
    ka.tok_w_va = d->token_weights ? amdoss_gpu_buffer_address(d->token_weights) : 0ULL;
    ka.tea_ids_va = d->teacher_topk_ids ? amdoss_gpu_buffer_address(d->teacher_topk_ids) : 0ULL;
    ka.tea_probs_va = d->teacher_topk_probs ? amdoss_gpu_buffer_address(d->teacher_topk_probs) : 0ULL;
    ka.out_loss_va = amdoss_gpu_buffer_address(d->out_loss);
    ka.out_lse_va = amdoss_gpu_buffer_address(d->out_lse);
    ka.d_hidden_va = d->d_hidden ? amdoss_gpu_buffer_address(d->d_hidden) : 0ULL;
    ka.d_lm_head_va = d->d_lm_head ? amdoss_gpu_buffer_address(d->d_lm_head) : 0ULL;
    ka.num_tokens = d->num_tokens;
    ka.hidden_dim = d->hidden_dim;
    ka.vocab_size = d->vocab_size;
    ka.kl_topk = d->kl_topk;
    ka.kl_weight = (d->kl_topk > 0) ? d->kl_weight : 0.0f;
    ka.inv_scale = (d->inv_scale == 0.0f) ? (1.0f / (float)d->num_tokens) : d->inv_scale;
    ka.flags = (d->dtype == AMDOSS_DTYPE_BF16 ? 1u : 0u) |
               (d->token_weights ? 2u : 0u) |
               (d->zero_d_lm_head ? 4u : 0u);

    int r = ops_launch(ctx, OPS_KID_CCE_LSE, 64u, 1u, 1u, d->num_tokens, 1u, 1u, &ka, 1);
    if (r != 0) return r;
    if (d->d_hidden) {
        r = ops_launch(ctx, OPS_KID_CCE_DHIDDEN, 64u, 1u, 1u, d->num_tokens, 1u, 1u, &ka, 1);
        if (r != 0) return r;
    }
    if (d->d_lm_head) {
        r = ops_launch(ctx, OPS_KID_CCE_DWEIGHT, 64u, 1u, 1u, d->vocab_size, 1u, 1u, &ka, 1);
        if (r != 0) return r;
    }
    return 0;
}

int amdoss_ops_cross_entropy_bf16_fb(amdoss_ops_ctx *ctx,
                                     const amdoss_gpu_buffer *logits_bf16,
                                     const amdoss_gpu_buffer *targets_i32,
                                     const amdoss_gpu_buffer *token_weights_f32,
                                     amdoss_gpu_buffer *out_loss_f32,
                                     amdoss_gpu_buffer *d_logits_bf16,
                                     uint32_t num_tokens, uint32_t vocab_size,
                                     float inv_scale) {
    if (!ctx || !logits_bf16 || !targets_i32 || !out_loss_f32 || !d_logits_bf16 ||
        !num_tokens || !vocab_size)
        return -EINVAL;
    struct ka_ce_bf16 ka;
    memset(&ka, 0, sizeof(ka));
    ka.logits_va = amdoss_gpu_buffer_address(logits_bf16);
    ka.targets_va = amdoss_gpu_buffer_address(targets_i32);
    ka.tok_w_va = token_weights_f32 ? amdoss_gpu_buffer_address(token_weights_f32) : 0ULL;
    ka.out_loss_va = amdoss_gpu_buffer_address(out_loss_f32);
    ka.d_logits_va = amdoss_gpu_buffer_address(d_logits_bf16);
    ka.num_tokens = num_tokens;
    ka.vocab_size = vocab_size;
    ka.inv_scale = (inv_scale == 0.0f) ? (1.0f / (float)num_tokens) : inv_scale;
    ka.has_tok_w = token_weights_f32 ? 1u : 0u;
    return ops_launch(ctx, OPS_KID_CE_BF16_FB, 64u, 1u, 1u, num_tokens, 1u, 1u, &ka, 1);
}

int amdoss_ops_rho1_mask(amdoss_ops_ctx *ctx,
                         const amdoss_gpu_buffer *loss_f32,
                         const amdoss_gpu_buffer *ref_loss_f32,
                         amdoss_gpu_buffer *out_weights_f32,
                         uint32_t num_tokens, float excess_threshold,
                         float kept_scale) {
    if (!ctx || !loss_f32 || !ref_loss_f32 || !out_weights_f32 || !num_tokens)
        return -EINVAL;
    struct ka_rho1 ka;
    memset(&ka, 0, sizeof(ka));
    ka.loss_va = amdoss_gpu_buffer_address(loss_f32);
    ka.ref_loss_va = amdoss_gpu_buffer_address(ref_loss_f32);
    ka.out_w_va = amdoss_gpu_buffer_address(out_weights_f32);
    ka.num_tokens = num_tokens;
    ka.threshold = excess_threshold;
    ka.kept_scale = kept_scale;
    return ops_launch(ctx, OPS_KID_RHO1_MASK, 256u, 1u, 1u,
                      (num_tokens + 255u) / 256u, 1u, 1u, &ka, 1);
}
