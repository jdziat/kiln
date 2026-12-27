/* SPDX-License-Identifier: MIT */
/* libkiln_ops Module 6: Phase 3 Advanced MoE RLVR, Codebook GSQ, & Native MXFP4
 *   1. Sequence-level GSPO / Token-level CISPO + Selective Reward-Aligned K3-KL (OPDVR)
 *   2. Fused Tiled Vocab-Linear Backward (zero [T, V] logit materialization)
 *   3. Batched Per-Expert Hessian Accumulation (H_e = X_e^T X_e + damp * I)
 *   4. Native Stock-GGUF Codebook GSQ (IQ2_XXS / IQ1_M / IQ2_S) Fwd + Bwd
 *   5. Zero-Copy BF16/F32 -> OCP MXFP4 (E2M1 + UE8M0) Repack & Fused MXFP4 Grouped-MoE GEMM */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "ops_internal.h"

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ---- 1. Sequence-Level GSPO / CISPO + Selective OPDVR K3-KL ------------ */

struct ka_v3_gspo {
    uint64_t log_pi_va;
    uint64_t old_logp_va;
    uint64_t ref_logp_va;
    uint64_t adv_va;
    uint64_t kl_w_va;
    uint64_t targets_va;
    uint64_t seq_off_va;
    uint64_t out_loss_va;
    uint64_t out_dlogp_va;
    uint64_t out_seq_ratio_va;
    uint32_t num_seqs;
    uint32_t num_tokens;
    uint32_t mode;         /* 0=GSPO, 1=CISPO */
    uint32_t flags;        /* bit0: has_ref, bit1: has_kl_weights */
    float eps_low;
    float eps_high;
    float default_kl_beta;
    float inv_scale;
};

static char *gen_v3_gspo_seq_loss(void) {
    /* Grid = {num_seqs, 1, 1}, WG = {64, 1, 1}. One wave64 per sequence.
     * Pass A: reduce sum(log_pi - old_logp) and valid_count over [seq_off[s], seq_off[s+1]).
     * Pass B: compute clipped IS weight (sequence-level for GSPO, token-level for CISPO),
     *         selective OPDVR K3-KL, out_loss[t], and out_dlogp[t]. */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_v3_gspo_seq_loss\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 32\n  .sgprs 64\n  .kernarg_size 112\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7],   s[0:1], 0x00\n" /* log_pi, old_logp */
        "  s_load_dwordx4 s[8:11],  s[0:1], 0x10\n" /* ref_logp, adv */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* kl_w, targets */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x30\n" /* seq_off, out_loss */
        "  s_load_dwordx4 s[20:23], s[0:1], 0x40\n" /* out_dlogp, out_seq_ratio */
        "  s_load_dwordx4 s[24:27], s[0:1], 0x50\n" /* num_seqs, num_tokens, mode, flags */
        "  s_load_dwordx4 s[28:31], s[0:1], 0x60\n" /* eps_lo, eps_hi, def_kl, inv_scale */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; Load t0 = seq_off[s2], t1 = seq_off[s2+1]\n"
        "  s_lshl_b32 s32, s2, 2\n"
        "  s_load_dword s33, s[16:17], s32\n"
        "  s_add_u32 s34, s32, 4\n"
        "  s_load_dword s35, s[16:17], s34\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; Pass A: lane-strided sum of (log_pi - old_logp) and valid count\n"
        "  v_mov_b32_e32 v10, 0\n" /* partial sum_lr */
        "  v_mov_b32_e32 v11, 0\n" /* partial valid_cnt (f32) */
        "  v_add_u32_e32 v1, s33, v0\n"
        ".Lpa:\n"
        "  v_cmp_gt_u32_e32 vcc, s35, v1\n"
        "  s_and_saveexec_b64 s[40:41], vcc\n"
        "  s_cbranch_execz .Lpad\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  global_load_dword v3, v2, s[14:15]\n" /* target */
        "  global_load_dword v4, v2, s[4:5]\n"   /* log_pi */
        "  global_load_dword v5, v2, s[6:7]\n"   /* old_logp */
        "  s_waitcnt vmcnt(0)\n"
        "  v_cmp_le_i32_e32 vcc, 0, v3\n"
        "  v_sub_f32_e32 v6, v4, v5\n"
        "  v_mov_b32_e32 v7, 0\n"
        "  v_cndmask_b32_e32 v6, v7, v6, vcc\n"
        "  v_mov_b32_e32 v8, 1.0\n"
        "  v_cndmask_b32_e32 v8, v7, v8, vcc\n"
        "  v_add_f32_e32 v10, v10, v6\n"
        "  v_add_f32_e32 v11, v11, v8\n"
        "  s_mov_b64 exec, s[40:41]\n"
        "  v_add_u32_e32 v1, 64, v1\n"
        "  s_branch .Lpa\n"
        ".Lpad:\n"
        "  s_mov_b64 exec, s[40:41]\n");
    ops_emit_wave64_sum_f32(&s, 10, 42);
    ops_emit_wave64_sum_f32(&s, 11, 43);
    ops_sb_add(&s,
        "  ; mean_lr = sum_lr / max(valid_cnt, 1.0); seq_ratio = exp(clamp(mean_lr, -20, 20))\n"
        "  v_max_f32_e32 v11, 1.0, v11\n"
        "  v_rcp_f32_e32 v12, v11\n  s_nop 0\n"
        "  v_mul_f32_e32 v13, v10, v12\n"
        "  v_max_f32_e32 v13, 0xc1a00000, v13\n"
        "  v_min_f32_e32 v13, 0x41a00000, v13\n"
        "  v_mul_f32_e32 v13, 0x3fb8aa3b, v13\n"
        "  v_exp_f32_e32 v13, v13\n  s_nop 0\n"
        "  ; Store diagnostic out_seq_ratios[s2] from lane 0\n"
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n"
        "  s_and_saveexec_b64 s[40:41], vcc\n"
        "  v_mov_b32_e32 v2, s32\n"
        "  global_store_dword v2, v13, s[22:23]\n"
        "  s_mov_b64 exec, s[40:41]\n"
        "  ; Precompute clip bounds: v14 = 1 - eps_low, v15 = 1 + eps_high\n"
        "  v_mov_b32_e32 v14, 1.0\n  v_subrev_f32_e32 v14, s28, v14\n"
        "  v_mov_b32_e32 v15, 1.0\n  v_add_f32_e32 v15, s29, v15\n"
        "  ; v16 = clamped seq_ratio for GSPO\n"
        "  v_max_f32_e32 v16, v14, v13\n"
        "  v_min_f32_e32 v16, v15, v16\n"
        "  ; Pass B: write out_loss[t] and out_dlogp[t]\n"
        "  v_add_u32_e32 v1, s33, v0\n"
        ".Lpb:\n"
        "  v_cmp_gt_u32_e32 vcc, s35, v1\n"
        "  s_and_saveexec_b64 s[40:41], vcc\n"
        "  s_cbranch_execz .Lpbd\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  global_load_dword v3, v2, s[14:15]\n" /* target */
        "  global_load_dword v4, v2, s[4:5]\n"   /* log_pi */
        "  global_load_dword v5, v2, s[6:7]\n"   /* old_logp */
        "  global_load_dword v6, v2, s[10:11]\n" /* adv */
        "  s_waitcnt vmcnt(0)\n"
        "  ; Choose ratio: mode==0 -> v16 (GSPO seq); mode==1 -> token-level CISPO\n"
        "  v_mov_b32_e32 v17, v16\n"
        "  s_cmp_eq_u32 s26, 0\n  s_cbranch_scc1 .Lgok\n"
        "  v_sub_f32_e32 v17, v4, v5\n"
        "  v_max_f32_e32 v17, 0xc1a00000, v17\n"
        "  v_min_f32_e32 v17, 0x41a00000, v17\n"
        "  v_mul_f32_e32 v17, 0x3fb8aa3b, v17\n"
        "  v_exp_f32_e32 v17, v17\n  s_nop 0\n"
        "  v_max_f32_e32 v17, v14, v17\n"
        "  v_min_f32_e32 v17, v15, v17\n"
        ".Lgok:\n"
        "  ; policy loss = -w_is * adv * log_pi, policy dlogp = -w_is * adv\n"
        "  v_mul_f32_e32 v18, v17, v6\n"
        "  v_xor_b32_e32 v18, 0x80000000, v18\n" /* -w_is * adv */
        "  v_mul_f32_e32 v19, v18, v4\n"         /* loss_pg */
        "  ; Optional selective OPDVR K3-KL when flags & 1\n"
        "  s_and_b32 s44, s27, 1\n  s_cmp_eq_u32 s44, 0\n  s_cbranch_scc1 .Lnk\n"
        "  global_load_dword v20, v2, s[8:9]\n"  /* ref_logp */
        "  v_mov_b32_e32 v21, s30\n"             /* default_kl_beta */
        "  s_and_b32 s45, s27, 2\n  s_cmp_eq_u32 s45, 0\n  s_cbranch_scc1 .Lkw\n"
        "  global_load_dword v21, v2, s[12:13]\n"/* per-token kl_weight */
        ".Lkw:\n"
        "  s_waitcnt vmcnt(0)\n"
        "  v_sub_f32_e32 v22, v20, v4\n"         /* delta = ref - log_pi */
        "  v_max_f32_e32 v22, 0xc1a00000, v22\n"
        "  v_min_f32_e32 v22, 0x41a00000, v22\n"
        "  v_mul_f32_e32 v23, 0x3fb8aa3b, v22\n"
        "  v_exp_f32_e32 v23, v23\n  s_nop 0\n"   /* exp(delta) */
        "  v_sub_f32_e32 v24, v23, v22\n"
        "  v_subrev_f32_e32 v24, 1.0, v24\n"     /* K3 = exp(d) - d - 1 */
        "  v_fma_f32 v19, v21, v24, v19\n"       /* loss += kl_w * K3 */
        "  v_sub_f32_e32 v25, 1.0, v23\n"        /* dK3/dlog_pi = 1 - exp(d) */
        "  v_fma_f32 v18, v21, v25, v18\n"       /* dlogp += kl_w * (1 - exp(d)) */
        ".Lnk:\n"
        "  v_mul_f32_e32 v18, s31, v18\n"        /* scale by inv_scale */
        "  ; Mask out target < 0\n"
        "  v_cmp_le_i32_e32 vcc, 0, v3\n"
        "  v_mov_b32_e32 v7, 0\n"
        "  v_cndmask_b32_e32 v19, v7, v19, vcc\n"
        "  v_cndmask_b32_e32 v18, v7, v18, vcc\n"
        "  global_store_dword v2, v19, s[18:19]\n"
        "  global_store_dword v2, v18, s[20:21]\n"
        "  s_mov_b64 exec, s[40:41]\n"
        "  v_add_u32_e32 v1, 64, v1\n"
        "  s_branch .Lpb\n"
        ".Lpbd:\n"
        "  s_mov_b64 exec, s[40:41]\n"
        "  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 2. Fused Tiled Vocab-Linear Backward (Liger-style, zero [T,V]) ---- */

struct ka_v3_tiled_bwd {
    uint64_t hidden_va;
    uint64_t lm_head_va;
    uint64_t targets_va;
    uint64_t lse_va;
    uint64_t dlogp_va;
    uint64_t dhidden_va;
    uint32_t num_tokens;
    uint32_t hidden_dim;
    uint32_t vocab_size;
    uint32_t is_bf16;
};

static void emit_v3_wave_dot(struct ops_sb *s, int s_a, int s_b, int s_dim, int s_bf16,
                             int v_res, int v_k, int v_a, int v_b, int v_off, int s_tmp,
                             const char *tag) {
    ops_sb_add(s,
        "  v_mov_b32_e32 v%d, 0\n  v_mov_b32_e32 v%d, v0\n"
        ".L%s_lp:\n  v_cmp_gt_u32_e32 vcc, s%d, v%d\n"
        "  s_and_saveexec_b64 s[%d:%d], vcc\n  s_cbranch_execz .L%s_dn\n"
        "  s_cmp_eq_u32 s%d, 0\n  s_cbranch_scc0 .L%s_16\n"
        "  v_lshlrev_b32_e32 v%d, 2, v%d\n"
        "  global_load_dword v%d, v%d, s[%d:%d]\n"
        "  global_load_dword v%d, v%d, s[%d:%d]\n"
        "  s_waitcnt vmcnt(0)\n  s_branch .L%s_fm\n"
        ".L%s_16:\n  v_lshlrev_b32_e32 v%d, 1, v%d\n"
        "  global_load_ushort v%d, v%d, s[%d:%d]\n"
        "  global_load_ushort v%d, v%d, s[%d:%d]\n"
        "  s_waitcnt vmcnt(0)\n"
        "  v_lshlrev_b32_e32 v%d, 16, v%d\n  v_lshlrev_b32_e32 v%d, 16, v%d\n"
        ".L%s_fm:\n  v_fma_f32 v%d, v%d, v%d, v%d\n"
        "  s_mov_b64 exec, s[%d:%d]\n  v_add_u32_e32 v%d, 64, v%d\n"
        "  s_branch .L%s_lp\n.L%s_dn:\n  s_mov_b64 exec, s[%d:%d]\n",
        v_res, v_k, tag, s_dim, v_k, s_tmp, s_tmp + 1, tag, s_bf16, tag,
        v_off, v_k, v_a, v_off, s_a, s_a + 1, v_b, v_off, s_b, s_b + 1, tag,
        tag, v_off, v_k, v_a, v_off, s_a, s_a + 1, v_b, v_off, s_b, s_b + 1,
        v_a, v_a, v_b, v_b, tag, v_res, v_a, v_b, v_res,
        s_tmp, s_tmp + 1, v_k, v_k, tag, tag, s_tmp, s_tmp + 1);
    ops_emit_wave64_sum_f32(s, v_res, s_tmp);
}

static char *gen_v3_tiled_vocab_bwd(void) {
    /* Grid = {T, 1, 1}, WG = {64, 1, 1}. Zero materialized [T, V] logits! */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_v3_tiled_vocab_bwd\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 24\n  .sgprs 60\n  .kernarg_size 64\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7],   s[0:1], 0x00\n" /* hidden, lm_head */
        "  s_load_dwordx4 s[8:11],  s[0:1], 0x10\n" /* targets, lse */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* dlogp, dhidden */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x30\n" /* T, D, V, is_bf16 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; Advance dhidden to dhidden[t, 0] and zero it\n"
        "  s_lshl_b32 s20, s17, 2\n"
        "  s_mul_i32 s21, s2, s20\n  s_mul_hi_u32 s22, s2, s20\n"
        "  s_add_u32 s14, s14, s21\n  s_addc_u32 s15, s15, s22\n"
        "  v_mov_b32_e32 v2, v0\n  v_mov_b32_e32 v3, 0\n"
        ".Lzl:\n  v_cmp_gt_u32_e32 vcc, s17, v2\n"
        "  s_and_saveexec_b64 s[50:51], vcc\n  s_cbranch_execz .Lzd\n"
        "  v_lshlrev_b32_e32 v4, 2, v2\n"
        "  global_store_dword v4, v3, s[14:15]\n"
        "  s_mov_b64 exec, s[50:51]\n  v_add_u32_e32 v2, 64, v2\n  s_branch .Lzl\n"
        ".Lzd:\n  s_mov_b64 exec, s[50:51]\n  s_waitcnt vmcnt(0)\n"
        "  s_lshl_b32 s24, s2, 2\n"
        "  s_load_dword s25, s[8:9], s24\n"   /* target */
        "  s_load_dword s26, s[10:11], s24\n" /* lse */
        "  s_load_dword s27, s[12:13], s24\n" /* d_logp */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_cmp_lt_i32 s25, 0\n  s_cbranch_scc1 .Lend\n"
        "  s_cmp_ge_u32 s25, s18\n  s_cbranch_scc1 .Lend\n"
        "  ; Row stride in bytes for hidden/lm_head -> s28\n"
        "  s_cmp_eq_u32 s19, 0\n  s_cbranch_scc0 .Lrs16\n"
        "  s_lshl_b32 s28, s17, 2\n  s_branch .Lrsok\n"
        ".Lrs16:\n  s_lshl_b32 s28, s17, 1\n"
        ".Lrsok:\n"
        "  s_mul_i32 s21, s2, s28\n  s_mul_hi_u32 s22, s2, s28\n"
        "  s_add_u32 s4, s4, s21\n  s_addc_u32 s5, s5, s22\n"
        "  ; First write +d_logp * lm_head[target, :] into dhidden[t, :]\n"
        "  s_mul_i32 s21, s25, s28\n  s_mul_hi_u32 s22, s25, s28\n"
        "  s_add_u32 s30, s6, s21\n  s_addc_u32 s31, s7, s22\n"
        "  v_mov_b32_e32 v2, v0\n"
        ".Lta:\n  v_cmp_gt_u32_e32 vcc, s17, v2\n"
        "  s_and_saveexec_b64 s[50:51], vcc\n  s_cbranch_execz .Ltad\n"
        "  s_cmp_eq_u32 s19, 0\n  s_cbranch_scc0 .Lta16\n"
        "  v_lshlrev_b32_e32 v4, 2, v2\n"
        "  global_load_dword v5, v4, s[30:31]\n  s_waitcnt vmcnt(0)\n  s_branch .Ltam\n"
        ".Lta16:\n  v_lshlrev_b32_e32 v4, 1, v2\n"
        "  global_load_ushort v5, v4, s[30:31]\n  s_waitcnt vmcnt(0)\n"
        "  v_lshlrev_b32_e32 v5, 16, v5\n"
        ".Ltam:\n  v_mul_f32_e32 v5, s27, v5\n"
        "  v_lshlrev_b32_e32 v4, 2, v2\n"
        "  global_store_dword v4, v5, s[14:15]\n"
        "  s_mov_b64 exec, s[50:51]\n  v_add_u32_e32 v2, 64, v2\n  s_branch .Lta\n"
        ".Ltad:\n  s_mov_b64 exec, s[50:51]\n  s_waitcnt vmcnt(0)\n"
        "  ; Loop over vocab v=0..V-1: dhidden -= (d_logp * exp(z_v - lse)) * lm_head[v, :]\n"
        "  s_mov_b32 s30, s6\n  s_mov_b32 s31, s7\n  s_mov_b32 s32, 0\n"
        ".Lvl:\n  s_cmp_lt_u32 s32, s18\n  s_cbranch_scc0 .Lend\n");
    emit_v3_wave_dot(&s, 4, 30, 17, 19, 1, 2, 3, 4, 5, 36, "tvb");
    ops_sb_add(&s,
        "  v_subrev_f32_e32 v6, s26, v1\n" /* z_v - lse */
        "  v_max_f32_e32 v6, 0xc1a00000, v6\n  v_min_f32_e32 v6, 0x41a00000, v6\n"
        "  v_mul_f32_e32 v6, 0x3fb8aa3b, v6\n  v_exp_f32_e32 v6, v6\n  s_nop 0\n"
        "  v_mul_f32_e32 v6, s27, v6\n"
        "  v_xor_b32_e32 v6, 0x80000000, v6\n" /* -d_logp * p_v */
        "  v_mov_b32_e32 v2, v0\n"
        ".Lac:\n  v_cmp_gt_u32_e32 vcc, s17, v2\n"
        "  s_and_saveexec_b64 s[50:51], vcc\n  s_cbranch_execz .Lacd\n"
        "  v_lshlrev_b32_e32 v4, 2, v2\n"
        "  global_load_dword v7, v4, s[14:15]\n"
        "  s_cmp_eq_u32 s19, 0\n  s_cbranch_scc0 .Lac16\n"
        "  global_load_dword v8, v4, s[30:31]\n  s_waitcnt vmcnt(0)\n  s_branch .Lacm\n"
        ".Lac16:\n  v_lshlrev_b32_e32 v5, 1, v2\n"
        "  global_load_ushort v8, v5, s[30:31]\n  s_waitcnt vmcnt(0)\n"
        "  v_lshlrev_b32_e32 v8, 16, v8\n"
        ".Lacm:\n  v_fma_f32 v7, v6, v8, v7\n"
        "  global_store_dword v4, v7, s[14:15]\n"
        "  s_mov_b64 exec, s[50:51]\n  v_add_u32_e32 v2, 64, v2\n  s_branch .Lac\n"
        ".Lacd:\n  s_mov_b64 exec, s[50:51]\n  s_waitcnt vmcnt(0)\n"
        "  s_add_u32 s30, s30, s28\n  s_addc_u32 s31, s31, 0\n"
        "  s_add_u32 s32, s32, 1\n  s_branch .Lvl\n"
        ".Lend:\n  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 3. Batched Per-Expert Hessian Accumulation ------------------------ */

struct ka_v3_hessian {
    uint64_t x_va;
    uint64_t off_va;
    uint64_t out_h_va;
    uint32_t num_experts;
    uint32_t dim;
    float damp;
    uint32_t pad;
};

static char *gen_v3_hessian_accum(void) {
    /* Grid = {ceil(D/64), D, E}, WG = {64, 1, 1}.
     * s2 = col_tile, s3 = row_i, s4 = expert_e.
     * Lane l computes H[e, row_i, col_j] where col_j = col_tile*64 + l. */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_v3_hessian_accum\n"
        "  .wave64\n  .workgroup_id x y z\n"
        "  .vgprs 16\n  .sgprs 40\n  .kernarg_size 40\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[8:11],  s[0:1], 0x00\n" /* x_va=s[8:9], off_va=s[10:11] */
        "  s_load_dwordx2 s[12:13], s[0:1], 0x10\n" /* out_h_va=s[12:13] */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x18\n" /* E=s16, D=s17, damp=s18 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; Load t0 = off[e], t1 = off[e+1]\n"
        "  s_lshl_b32 s20, s4, 2\n"
        "  s_load_dword s21, s[10:11], s20\n"
        "  s_add_u32 s22, s20, 4\n"
        "  s_load_dword s23, s[10:11], s22\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; col_j = s2 * 64 + v0\n"
        "  s_lshl_b32 s24, s2, 6\n"
        "  v_add_u32_e32 v1, s24, v0\n"
        "  v_cmp_gt_u32_e32 vcc, s17, v1\n"
        "  s_and_saveexec_b64 s[34:35], vcc\n"
        "  s_cbranch_execz .Ldone\n"
        "  v_mov_b32_e32 v2, 0\n" /* acc */
        "  ; Row stride of X in bytes = D * 4 -> s25\n"
        "  s_lshl_b32 s25, s17, 2\n"
        "  ; Advance x_va to X[t0, 0]\n"
        "  s_mul_i32 s26, s21, s25\n  s_mul_hi_u32 s27, s21, s25\n"
        "  s_add_u32 s8, s8, s26\n  s_addc_u32 s9, s9, s27\n"
        "  s_lshl_b32 s28, s3, 2\n" /* row_i * 4 */
        "  v_lshlrev_b32_e32 v3, 2, v1\n" /* col_j * 4 */
        "  s_mov_b32 s29, s21\n"
        ".Ltl:\n"
        "  s_cmp_lt_u32 s29, s23\n  s_cbranch_scc0 .Ltd\n"
        "  s_load_dword s30, s[8:9], s28\n" /* X[t, row_i] */
        "  global_load_dword v4, v3, s[8:9]\n" /* X[t, col_j] */
        "  s_waitcnt lgkmcnt(0) vmcnt(0)\n"
        "  v_fma_f32 v2, s30, v4, v2\n"
        "  s_add_u32 s8, s8, s25\n  s_addc_u32 s9, s9, 0\n"
        "  s_add_u32 s29, s29, 1\n  s_branch .Ltl\n"
        ".Ltd:\n"
        "  ; Add damp when col_j == row_i\n"
        "  v_cmp_eq_u32_e32 vcc, s3, v1\n"
        "  v_add_f32_e32 v5, s18, v2\n"
        "  v_cndmask_b32_e32 v2, v2, v5, vcc\n"
        "  ; Store H[e, row_i, col_j]: base = (e * D + row_i) * D * 4\n"
        "  s_mul_i32 s31, s4, s17\n  s_add_u32 s31, s31, s3\n"
        "  s_mul_i32 s32, s31, s25\n  s_mul_hi_u32 s33, s31, s25\n"
        "  s_add_u32 s12, s12, s32\n  s_addc_u32 s13, s13, s33\n"
        "  global_store_dword v3, v2, s[12:13]\n"
        ".Ldone:\n"
        "  s_mov_b64 exec, s[34:35]\n"
        "  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 4. Native Stock-GGUF Codebook GSQ Forward & Backward -------------- */

struct ka_v3_gsq_cb {
    uint64_t a_va;         /* fwd: logits, bwd: dw */
    uint64_t b_va;         /* fwd: cand_vals, bwd: probs */
    uint64_t c_va;         /* fwd: scales, bwd: cand_vals */
    uint64_t d_va;         /* fwd: out_probs, bwd: scales */
    uint64_t e_va;         /* fwd: out_wq, bwd: out_dlogits */
    uint64_t f_va;         /* fwd: unused, bwd: out_dscale_grp */
    uint32_t n_groups;
    uint32_t top_k;
    uint32_t vec_dim;
    uint32_t groups_per_sb;
    float inv_tau;
    float noise_scale;
    uint32_t k_lo;         /* pre-mixed SplitMix64 seed lo */
    uint32_t k_hi;         /* pre-mixed SplitMix64 seed hi */
};

static char *gen_v3_gsq_codebook_fwd(void) {
    /* Grid = {ceil(n_groups / 64), 1, 1}, WG = {64, 1, 1}. One lane per group g! */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_v3_gsq_codebook_fwd\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 32\n  .sgprs 48\n  .kernarg_size 80\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7],   s[0:1], 0x00\n" /* logits=s[4:5], cand=s[6:7] */
        "  s_load_dwordx4 s[8:11],  s[0:1], 0x10\n" /* scales=s[8:9], out_probs=s[10:11] */
        "  s_load_dwordx2 s[12:13], s[0:1], 0x20\n" /* out_wq=s[12:13] */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x30\n" /* G=s16, K=s17, Vd=s18, gpsb=s19 */
        "  s_load_dwordx4 s[20:23], s[0:1], 0x40\n" /* inv_tau=s20, nscale=s21, k_lo=s22, k_hi=s23 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshl_b32 s24, s2, 6\n"
        "  v_add_u32_e32 v1, s24, v0\n" /* g = wgid_x * 64 + lane */
        "  v_cmp_gt_u32_e32 vcc, s16, v1\n"
        "  s_and_saveexec_b64 s[40:41], vcc\n"
        "  s_cbranch_execz .Ldone\n"
        "  ; Load subblock scale = scales[g / gpsb] via scalar-safe division approx or exact loop? Use exact u32 div via rcp+adjust\n"
        "  v_cvt_f32_u32_e32 v2, v1\n"
        "  v_mov_b32_e32 v3, s19\n  v_cvt_f32_u32_e32 v3, v3\n"
        "  v_rcp_f32_e32 v3, v3\n  s_nop 0\n"
        "  v_mul_f32_e32 v2, v2, v3\n  v_cvt_u32_f32_e32 v2, v2\n"
        "  ; Adjust quotient q so q*gpsb <= g < (q+1)*gpsb\n"
        "  v_mul_lo_u32 v3, v2, s19\n"
        "  v_cmp_gt_u32_e32 vcc, v3, v1\n"
        "  v_add_u32_e32 v4, 0xffffffff, v2\n"
        "  v_cndmask_b32_e32 v2, v2, v4, vcc\n"
        "  v_add_u32_e32 v4, 1, v2\n  v_mul_lo_u32 v3, v4, s19\n"
        "  v_cmp_le_u32_e32 vcc, v3, v1\n"
        "  v_cndmask_b32_e32 v2, v2, v4, vcc\n"
        "  v_lshlrev_b32_e32 v2, 2, v2\n"
        "  global_load_dword v10, v2, s[8:9]\n" /* v10 = scale */
        "  s_waitcnt vmcnt(0)\n"
        "  ; Base offset for logits[g, 0] = g * K * 4 -> v11\n"
        "  v_mul_lo_u32 v11, v1, s17\n"
        "  ; Pass 1: find max_k (logits[g,k] + gumbel) * inv_tau\n"
        "  v_mov_b32_e32 v12, 0xff7fffff\n" /* max_z */
        "  s_mov_b32 s25, 0\n"
        ".Lm1:\n  s_cmp_lt_u32 s25, s17\n  s_cbranch_scc0 .Lm1d\n"
        "  v_add_u32_e32 v13, s25, v11\n" /* idx = g*K + k */
        "  v_lshlrev_b32_e32 v14, 2, v13\n"
        "  global_load_dword v15, v14, s[4:5]\n  s_waitcnt vmcnt(0)\n"
        "  ; Optional Gumbel noise when noise_scale > 0\n"
        "  s_cmp_eq_u32 s21, 0\n  s_cbranch_scc1 .Lng1\n"
        "  v_mov_b32_e32 v16, 0\n");
    ops_emit_splitmix64_u32(&s, 22, 23, 13, 16, 17, 18, 19, 20, 21, 22, 23);
    ops_sb_add(&s,
        "  ; u = (rnd >> 8) * 2^-24 clamped to [1e-6, 1 - 1e-6]; gumbel = -ln(-ln(u))\n"
        "  v_lshrrev_b32_e32 v17, 8, v17\n  v_cvt_f32_u32_e32 v17, v17\n"
        "  v_mul_f32_e32 v17, 0x33800000, v17\n"
        "  v_max_f32_e32 v17, 0x358637bd, v17\n  v_min_f32_e32 v17, 0x3f7fffee, v17\n"
        "  v_log_f32_e32 v17, v17\n  s_nop 0\n"
        "  v_mul_f32_e32 v17, 0xbf317218, v17\n" /* -ln(u) = -log2(u)*ln(2) */
        "  v_max_f32_e32 v17, 0x358637bd, v17\n"
        "  v_log_f32_e32 v17, v17\n  s_nop 0\n"
        "  v_mul_f32_e32 v17, 0xbf317218, v17\n" /* -ln(-ln(u)) */
        "  v_fma_f32 v15, s21, v17, v15\n"
        ".Lng1:\n"
        "  v_mul_f32_e32 v15, s20, v15\n"
        "  ; Stash scaled z temporarily into out_probs[g, k]!\n"
        "  global_store_dword v14, v15, s[10:11]\n"
        "  v_max_f32_e32 v12, v12, v15\n"
        "  s_add_u32 s25, s25, 1\n  s_branch .Lm1\n"
        ".Lm1d:\n  s_waitcnt vmcnt(0)\n"
        "  ; Pass 2: sum_exp and write exp(z - max_z) into out_probs\n"
        "  v_mov_b32_e32 v24, 0\n" /* sum_exp */
        "  s_mov_b32 s25, 0\n"
        ".Lm2:\n  s_cmp_lt_u32 s25, s17\n  s_cbranch_scc0 .Lm2d\n"
        "  v_add_u32_e32 v13, s25, v11\n  v_lshlrev_b32_e32 v14, 2, v13\n"
        "  global_load_dword v15, v14, s[10:11]\n  s_waitcnt vmcnt(0)\n"
        "  v_sub_f32_e32 v15, v15, v12\n"
        "  v_mul_f32_e32 v15, 0x3fb8aa3b, v15\n  v_exp_f32_e32 v15, v15\n  s_nop 0\n"
        "  global_store_dword v14, v15, s[10:11]\n"
        "  v_add_f32_e32 v24, v24, v15\n"
        "  s_add_u32 s25, s25, 1\n  s_branch .Lm2\n"
        ".Lm2d:\n  s_waitcnt vmcnt(0)\n"
        "  v_max_f32_e32 v24, 0x0d800000, v24\n  v_rcp_f32_e32 v24, v24\n  s_nop 0\n"
        "  ; Pass 3: normalize out_probs[g, k]\n"
        "  s_mov_b32 s25, 0\n"
        ".Lm3:\n  s_cmp_lt_u32 s25, s17\n  s_cbranch_scc0 .Lm3d\n"
        "  v_add_u32_e32 v13, s25, v11\n  v_lshlrev_b32_e32 v14, 2, v13\n"
        "  global_load_dword v15, v14, s[10:11]\n  s_waitcnt vmcnt(0)\n"
        "  v_mul_f32_e32 v15, v15, v24\n"
        "  global_store_dword v14, v15, s[10:11]\n"
        "  s_add_u32 s25, s25, 1\n  s_branch .Lm3\n"
        ".Lm3d:\n  s_waitcnt vmcnt(0)\n"
        "  ; Pass 4: for each d=0..Vd-1 compute out_wq[g, d] = scale * sum_k probs[g,k] * cand[g,k,d]\n"
        "  v_mul_lo_u32 v25, v1, s18\n" /* g * Vd */
        "  s_mov_b32 s26, 0\n"
        ".Ld:\n  s_cmp_lt_u32 s26, s18\n  s_cbranch_scc0 .Ldone\n"
        "  v_mov_b32_e32 v26, 0\n"
        "  s_mov_b32 s25, 0\n"
        ".Lk:\n  s_cmp_lt_u32 s25, s17\n  s_cbranch_scc0 .Lkd\n"
        "  v_add_u32_e32 v13, s25, v11\n  v_lshlrev_b32_e32 v14, 2, v13\n"
        "  global_load_dword v15, v14, s[10:11]\n" /* prob */
        "  v_mul_lo_u32 v27, v13, s18\n  v_add_u32_e32 v27, s26, v27\n"
        "  v_lshlrev_b32_e32 v27, 2, v27\n"
        "  global_load_dword v28, v27, s[6:7]\n" /* cand[g, k, d] */
        "  s_waitcnt vmcnt(0)\n"
        "  v_fma_f32 v26, v15, v28, v26\n"
        "  s_add_u32 s25, s25, 1\n  s_branch .Lk\n"
        ".Lkd:\n"
        "  v_mul_f32_e32 v26, v26, v10\n" /* * scale */
        "  v_add_u32_e32 v29, s26, v25\n  v_lshlrev_b32_e32 v29, 2, v29\n"
        "  global_store_dword v29, v26, s[12:13]\n"
        "  s_add_u32 s26, s26, 1\n  s_branch .Ld\n"
        ".Ldone:\n  s_mov_b64 exec, s[40:41]\n  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

static char *gen_v3_gsq_codebook_bwd(void) {
    /* Grid = {ceil(n_groups / 64), 1, 1}, WG = {64, 1, 1}. One lane per group g!
     * Computes exact d_scale_grp[g] = sum_k probs[g,k] * (sum_d dw[g,d] * cand[g,k,d])
     * and d_logits[g, k] = (probs[g,k] * scale * inv_tau) * (dot_k - mean_dot). */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_v3_gsq_codebook_bwd\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 28\n  .sgprs 48\n  .kernarg_size 80\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7],   s[0:1], 0x00\n" /* dw=s[4:5], probs=s[6:7] */
        "  s_load_dwordx4 s[8:11],  s[0:1], 0x10\n" /* cand=s[8:9], scales=s[10:11] */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* out_dlogits=s[12:13], out_dscale=s[14:15] */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x30\n" /* G=s16, K=s17, Vd=s18, gpsb=s19 */
        "  s_load_dword   s20,      s[0:1], 0x40\n" /* inv_tau=s20 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshl_b32 s24, s2, 6\n  v_add_u32_e32 v1, s24, v0\n"
        "  v_cmp_gt_u32_e32 vcc, s16, v1\n"
        "  s_and_saveexec_b64 s[40:41], vcc\n  s_cbranch_execz .Ldone\n"
        "  ; Load scale = scales[g / gpsb]\n"
        "  v_cvt_f32_u32_e32 v2, v1\n  v_mov_b32_e32 v3, s19\n  v_cvt_f32_u32_e32 v3, v3\n"
        "  v_rcp_f32_e32 v3, v3\n  s_nop 0\n  v_mul_f32_e32 v2, v2, v3\n  v_cvt_u32_f32_e32 v2, v2\n"
        "  v_mul_lo_u32 v3, v2, s19\n  v_cmp_gt_u32_e32 vcc, v3, v1\n"
        "  v_add_u32_e32 v4, 0xffffffff, v2\n  v_cndmask_b32_e32 v2, v2, v4, vcc\n"
        "  v_add_u32_e32 v4, 1, v2\n  v_mul_lo_u32 v3, v4, s19\n"
        "  v_cmp_le_u32_e32 vcc, v3, v1\n  v_cndmask_b32_e32 v2, v2, v4, vcc\n"
        "  v_lshlrev_b32_e32 v2, 2, v2\n  global_load_dword v10, v2, s[10:11]\n  s_waitcnt vmcnt(0)\n"
        "  v_mul_lo_u32 v11, v1, s17\n" /* g * K */
        "  v_mul_lo_u32 v12, v1, s18\n" /* g * Vd */
        "  ; Pass 1: compute dot_k = sum_d dw[g,d] * cand[g,k,d], stash in out_dlogits[g,k], accumulate mean_dot = sum_k p_k * dot_k\n"
        "  v_mov_b32_e32 v13, 0\n" /* mean_dot (which is ALSO exact d_scale_grp[g]!) */
        "  s_mov_b32 s25, 0\n"
        ".Lb1:\n  s_cmp_lt_u32 s25, s17\n  s_cbranch_scc0 .Lb1d\n"
        "  v_add_u32_e32 v14, s25, v11\n" /* gk = g*K + k */
        "  v_mul_lo_u32 v15, v14, s18\n"  /* gk * Vd */
        "  v_mov_b32_e32 v16, 0\n"        /* dot_k */
        "  s_mov_b32 s26, 0\n"
        ".Lbd:\n  s_cmp_lt_u32 s26, s18\n  s_cbranch_scc0 .Lbdd\n"
        "  v_add_u32_e32 v17, s26, v12\n  v_lshlrev_b32_e32 v17, 2, v17\n"
        "  global_load_dword v18, v17, s[4:5]\n" /* dw[g, d] */
        "  v_add_u32_e32 v19, s26, v15\n  v_lshlrev_b32_e32 v19, 2, v19\n"
        "  global_load_dword v20, v19, s[8:9]\n" /* cand[g, k, d] */
        "  s_waitcnt vmcnt(0)\n"
        "  v_fma_f32 v16, v18, v20, v16\n"
        "  s_add_u32 s26, s26, 1\n  s_branch .Lbd\n"
        ".Lbdd:\n"
        "  v_lshlrev_b32_e32 v21, 2, v14\n"
        "  global_load_dword v22, v21, s[6:7]\n  s_waitcnt vmcnt(0)\n" /* prob */
        "  global_store_dword v21, v16, s[12:13]\n" /* stash dot_k */
        "  v_fma_f32 v13, v22, v16, v13\n"
        "  s_add_u32 s25, s25, 1\n  s_branch .Lb1\n"
        ".Lb1d:\n  s_waitcnt vmcnt(0)\n"
        "  ; Store exact d_scale_grp[g] = mean_dot\n"
        "  v_lshlrev_b32_e32 v23, 2, v1\n"
        "  global_store_dword v23, v13, s[14:15]\n"
        "  ; Pass 2: d_logits[g,k] = (scale * inv_tau) * prob * (dot_k - mean_dot)\n"
        "  v_mul_f32_e32 v24, s20, v10\n" /* scale * inv_tau */
        "  s_mov_b32 s25, 0\n"
        ".Lb2:\n  s_cmp_lt_u32 s25, s17\n  s_cbranch_scc0 .Ldone\n"
        "  v_add_u32_e32 v14, s25, v11\n  v_lshlrev_b32_e32 v21, 2, v14\n"
        "  global_load_dword v16, v21, s[12:13]\n" /* dot_k */
        "  global_load_dword v22, v21, s[6:7]\n"   /* prob */
        "  s_waitcnt vmcnt(0)\n"
        "  v_sub_f32_e32 v16, v16, v13\n"
        "  v_mul_f32_e32 v16, v16, v22\n"
        "  v_mul_f32_e32 v16, v16, v24\n"
        "  global_store_dword v21, v16, s[12:13]\n"
        "  s_add_u32 s25, s25, 1\n  s_branch .Lb2\n"
        ".Ldone:\n  s_mov_b64 exec, s[40:41]\n  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 5. Native OCP MXFP4 (E2M1 + UE8M0) Repack & Grouped-MoE GEMM ------ */

struct ka_v3_repack_mxfp4 {
    uint64_t src_va;
    uint64_t q_va;
    uint64_t s_va;
    uint32_t total_blocks; /* rows * (cols / 32) */
    uint32_t is_bf16;
};

static void emit_e2m1_encode(struct ops_sb *s, int v_val, int v_out, int v_t0, int v_t1) {
    /* Encode normalized float v_val (already divided by block scale) into 4-bit OCP E2M1 nibble:
     * sign bit (bit3) = (v_val < 0); mag thresholds = {0.25, 0.75, 1.25, 1.75, 2.5, 3.5, 5.0} -> 0..7 */
    ops_sb_add(s,
        "  v_and_b32_e32 v%d, 0x80000000, v%d\n"
        "  v_lshrrev_b32_e32 v%d, 28, v%d\n"      /* sign bit in bit3 */
        "  v_and_b32_e32 v%d, 0x7fffffff, v%d\n"  /* |x| */
        "  v_mov_b32_e32 v%d, 0\n"
        "  v_cmp_le_f32_e32 vcc, 0x3e800000, v%d\n  v_add_u32_e32 v%d, 1, v%d\n  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n" /* 0.25 */
        "  v_cmp_le_f32_e32 vcc, 0x3f400000, v%d\n  v_add_u32_e32 v%d, 1, v%d\n  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n" /* 0.75 */
        "  v_cmp_le_f32_e32 vcc, 0x3fa00000, v%d\n  v_add_u32_e32 v%d, 1, v%d\n  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n" /* 1.25 */
        "  v_cmp_le_f32_e32 vcc, 0x3fe00000, v%d\n  v_add_u32_e32 v%d, 1, v%d\n  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n" /* 1.75 */
        "  v_cmp_le_f32_e32 vcc, 0x40200000, v%d\n  v_add_u32_e32 v%d, 1, v%d\n  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n" /* 2.50 */
        "  v_cmp_le_f32_e32 vcc, 0x40600000, v%d\n  v_add_u32_e32 v%d, 1, v%d\n  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n" /* 3.50 */
        "  v_cmp_le_f32_e32 vcc, 0x40a00000, v%d\n  v_add_u32_e32 v%d, 1, v%d\n  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n" /* 5.00 */
        "  v_or_b32_e32 v%d, v%d, v%d\n",
        v_t0, v_val, v_t0, v_t0, v_t1, v_val, v_out,
        v_t1, v_val, v_out, v_out, v_out, v_val,
        v_t1, v_val, v_out, v_out, v_out, v_val,
        v_t1, v_val, v_out, v_out, v_out, v_val,
        v_t1, v_val, v_out, v_out, v_out, v_val,
        v_t1, v_val, v_out, v_out, v_out, v_val,
        v_t1, v_val, v_out, v_out, v_out, v_val,
        v_t1, v_val, v_out, v_out, v_out, v_val,
        v_out, v_out, v_t0);
}

static void emit_e2m1_decode(struct ops_sb *s, int v_nib, int v_out, int v_t0, int v_t1) {
    /* Decode 4-bit OCP E2M1 nibble [0..15] -> float32 in v_out without memory table lookups.
     * mag = nib & 7: 0->0.0, 1->0.5, 2->1.0, 3->1.5, 4->2.0, 5->3.0, 6->4.0, 7->6.0 */
    ops_sb_add(s,
        "  v_and_b32_e32 v%d, 7, v%d\n"
        "  v_mov_b32_e32 v%d, 0\n"
        "  v_cmp_eq_u32_e32 vcc, 1, v%d\n  v_mov_b32_e32 v%d, 0x3f000000\n  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n"
        "  v_cmp_eq_u32_e32 vcc, 2, v%d\n  v_mov_b32_e32 v%d, 0x3f800000\n  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n"
        "  v_cmp_eq_u32_e32 vcc, 3, v%d\n  v_mov_b32_e32 v%d, 0x3fc00000\n  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n"
        "  v_cmp_eq_u32_e32 vcc, 4, v%d\n  v_mov_b32_e32 v%d, 0x40000000\n  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n"
        "  v_cmp_eq_u32_e32 vcc, 5, v%d\n  v_mov_b32_e32 v%d, 0x40400000\n  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n"
        "  v_cmp_eq_u32_e32 vcc, 6, v%d\n  v_mov_b32_e32 v%d, 0x40800000\n  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n"
        "  v_cmp_eq_u32_e32 vcc, 7, v%d\n  v_mov_b32_e32 v%d, 0x40c00000\n  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n"
        "  v_and_b32_e32 v%d, 8, v%d\n  v_lshlrev_b32_e32 v%d, 28, v%d\n"
        "  v_or_b32_e32 v%d, v%d, v%d\n",
        v_t0, v_nib, v_out,
        v_t0, v_t1, v_out, v_out, v_t1,
        v_t0, v_t1, v_out, v_out, v_t1,
        v_t0, v_t1, v_out, v_out, v_t1,
        v_t0, v_t1, v_out, v_out, v_t1,
        v_t0, v_t1, v_out, v_out, v_t1,
        v_t0, v_t1, v_out, v_out, v_t1,
        v_t0, v_t1, v_out, v_out, v_t1,
        v_t0, v_nib, v_t0, v_t0, v_out, v_out, v_t0);
}

static char *gen_v3_repack_mxfp4(void) {
    /* Grid = {ceil(total_blocks / 64), 1, 1}, WG = {64, 1, 1}. One lane per 32-element block!
     * Simple, 100% deterministic, zero LDS, handles both F32 and BF16 inputs. */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_v3_repack_mxfp4\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 24\n  .sgprs 32\n  .kernarg_size 32\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7],   s[0:1], 0x00\n" /* src_va=s[4:5], q_va=s[6:7] */
        "  s_load_dwordx4 s[8:11],  s[0:1], 0x10\n" /* s_va=s[8:9], total_blocks=s10, is_bf16=s11 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshl_b32 s12, s2, 6\n  v_add_u32_e32 v1, s12, v0\n" /* blk = wgid_x * 64 + lane */
        "  v_cmp_gt_u32_e32 vcc, s10, v1\n"
        "  s_and_saveexec_b64 s[24:25], vcc\n  s_cbranch_execz .Ldone\n"
        "  ; Pass 1: find absmax across 32 elements -> v2\n"
        "  v_lshlrev_b32_e32 v3, 5, v1\n" /* elem_base = blk * 32 */
        "  v_mov_b32_e32 v2, 0\n"
        "  s_mov_b32 s13, 0\n"
        ".Lm:\n  s_cmp_lt_u32 s13, 32\n  s_cbranch_scc0 .Lmd\n"
        "  v_add_u32_e32 v4, s13, v3\n"
        "  s_cmp_eq_u32 s11, 0\n  s_cbranch_scc0 .Lm16\n"
        "  v_lshlrev_b32_e32 v5, 2, v4\n  global_load_dword v6, v5, s[4:5]\n  s_waitcnt vmcnt(0)\n  s_branch .Lma\n"
        ".Lm16:\n  v_lshlrev_b32_e32 v5, 1, v4\n  global_load_ushort v6, v5, s[4:5]\n  s_waitcnt vmcnt(0)\n"
        "  v_lshlrev_b32_e32 v6, 16, v6\n"
        ".Lma:\n  v_and_b32_e32 v6, 0x7fffffff, v6\n  v_max_f32_e32 v2, v2, v6\n"
        "  s_add_u32 s13, s13, 1\n  s_branch .Lm\n"
        ".Lmd:\n"
        "  ; Compute UE8M0 exponent: scale = 2^(e - 127) >= absmax / 6.0\n"
        "  ; q_s = absmax / 6.0; e = ((bits(q_s) + 0x007fffff) >> 23) clamped to [1, 254], 0 if absmax == 0\n"
        "  v_mul_f32_e32 v7, 0x3e2aaaab, v2\n" /* absmax * (1/6) */
        "  v_add_u32_e32 v8, 0x007fffff, v7\n"
        "  v_lshrrev_b32_e32 v8, 23, v8\n"
        "  v_max_u32_e32 v8, 1, v8\n  v_min_u32_e32 v8, 254, v8\n"
        "  v_cmp_eq_f32_e32 vcc, 0, v2\n  v_mov_b32_e32 v9, 0\n"
        "  v_cndmask_b32_e32 v8, v8, v9, vcc\n"
        "  global_store_byte v1, v8, s[8:9]\n" /* store UE8M0 scale byte */
        "  ; inv_scale = 2^(127 - e) = ((254 - e) << 23) as float (0 when e == 0)\n"
        "  v_sub_u32_e32 v10, 254, v8\n  v_lshlrev_b32_e32 v10, 23, v10\n"
        "  v_cndmask_b32_e32 v10, v10, v9, vcc\n"
        "  ; Pass 2: pack 16 byte pairs (lo=elem 2*p, hi=elem 2*p+1) into out_q_u8[blk*16 + p]\n"
        "  v_lshlrev_b32_e32 v11, 4, v1\n" /* blk * 16 */
        "  s_mov_b32 s13, 0\n"
        ".Lp:\n  s_cmp_lt_u32 s13, 16\n  s_cbranch_scc0 .Ldone\n"
        "  s_lshl_b32 s14, s13, 1\n"
        "  v_add_u32_e32 v4, s14, v3\n"
        "  s_cmp_eq_u32 s11, 0\n  s_cbranch_scc0 .Lp16\n"
        "  v_lshlrev_b32_e32 v5, 2, v4\n  global_load_dword v12, v5, s[4:5]\n"
        "  v_add_u32_e32 v5, 4, v5\n  global_load_dword v13, v5, s[4:5]\n"
        "  s_waitcnt vmcnt(0)\n  s_branch .Lpq\n"
        ".Lp16:\n  v_lshlrev_b32_e32 v5, 1, v4\n  global_load_ushort v12, v5, s[4:5]\n"
        "  v_add_u32_e32 v5, 2, v5\n  global_load_ushort v13, v5, s[4:5]\n"
        "  s_waitcnt vmcnt(0)\n"
        "  v_lshlrev_b32_e32 v12, 16, v12\n  v_lshlrev_b32_e32 v13, 16, v13\n"
        ".Lpq:\n"
        "  v_mul_f32_e32 v12, v12, v10\n"
        "  v_mul_f32_e32 v13, v13, v10\n");
    emit_e2m1_encode(&s, 12, 14, 16, 17);
    emit_e2m1_encode(&s, 13, 15, 16, 17);
    ops_sb_add(&s,
        "  v_lshlrev_b32_e32 v15, 4, v15\n"
        "  v_or_b32_e32 v14, v14, v15\n"
        "  v_add_u32_e32 v18, s13, v11\n"
        "  global_store_byte v18, v14, s[6:7]\n"
        "  s_add_u32 s13, s13, 1\n  s_branch .Lp\n"
        ".Ldone:\n  s_mov_b64 exec, s[24:25]\n  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

struct ka_v3_mxfp4_moe {
    uint64_t x_va;
    uint64_t wq_va;
    uint64_t ws_va;
    uint64_t off_va;
    uint64_t y_va;
    uint32_t num_experts;
    uint32_t n_out;
    uint32_t k_in;
    uint32_t pad;
};

static char *gen_v3_mxfp4_moe_gemm(void) {
    /* Grid = {ceil(N/64), E, 1}, WG = {64, 1, 1}.
     * s2 = n_tile, s3 = expert_e. Lane l owns output row n = n_tile*64 + l.
     * Loops over tokens t in [off[e], off[e+1]) and MXFP4 blocks b in [0, K/32):
     * dequantizes E2M1 nibbles + UE8M0 scale on-the-fly in VGPRs -> ZERO BF16 expert HBM! */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_v3_mxfp4_moe_gemm\n"
        "  .wave64\n  .workgroup_id x y\n"
        "  .vgprs 28\n  .sgprs 48\n  .kernarg_size 56\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7],   s[0:1], 0x00\n" /* x=s[4:5], wq=s[6:7] */
        "  s_load_dwordx4 s[8:11],  s[0:1], 0x10\n" /* ws=s[8:9], off=s[10:11] */
        "  s_load_dwordx2 s[12:13], s[0:1], 0x20\n" /* y=s[12:13] */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x28\n" /* E=s16, N=s17, K=s18 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshl_b32 s20, s3, 2\n"
        "  s_load_dword s21, s[10:11], s20\n"  /* t0 */
        "  s_add_u32 s22, s20, 4\n"
        "  s_load_dword s23, s[10:11], s22\n"  /* t1 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_cmp_lt_u32 s21, s23\n  s_cbranch_scc0 .Lret\n"
        "  s_lshl_b32 s24, s2, 6\n  v_add_u32_e32 v1, s24, v0\n" /* n = n_tile*64 + lane */
        "  v_cmp_gt_u32_e32 vcc, s17, v1\n"
        "  s_and_saveexec_b64 s[40:41], vcc\n  s_cbranch_execz .Ldone\n"
        "  ; Global expert row index g_row = e * N + n -> v2\n"
        "  s_mul_i32 s25, s3, s17\n  v_add_u32_e32 v2, s25, v1\n"
        "  s_lshr_b32 s26, s18, 5\n" /* n_blks = K / 32 */
        "  s_lshr_b32 s27, s18, 1\n" /* row_q_bytes = K / 2 */
        "  v_mul_lo_u32 v3, v2, s27\n" /* wq row byte offset */
        "  v_mul_lo_u32 v4, v2, s26\n" /* ws row byte offset */
        "  s_lshl_b32 s28, s18, 2\n" /* X row stride = K * 4 */
        "  s_lshl_b32 s29, s17, 2\n" /* Y row stride = N * 4 */
        "  ; Advance x_va and y_va to token t0\n"
        "  s_mul_i32 s30, s21, s28\n  s_mul_hi_u32 s31, s21, s28\n"
        "  s_add_u32 s4, s4, s30\n  s_addc_u32 s5, s5, s31\n"
        "  s_mul_i32 s30, s21, s29\n  s_mul_hi_u32 s31, s21, s29\n"
        "  s_add_u32 s12, s12, s30\n  s_addc_u32 s13, s13, s31\n"
        "  v_lshlrev_b32_e32 v5, 2, v1\n" /* n * 4 */
        "  s_mov_b32 s32, s21\n"
        ".Lt:\n  s_cmp_lt_u32 s32, s23\n  s_cbranch_scc0 .Ldone\n"
        "  v_mov_b32_e32 v6, 0\n" /* acc */
        "  s_mov_b32 s33, 0\n"    /* b = 0..n_blks-1 */
        ".Lb:\n  s_cmp_lt_u32 s33, s26\n  s_cbranch_scc0 .Lbd\n"
        "  v_add_u32_e32 v7, s33, v4\n"
        "  global_load_ubyte v8, v7, s[8:9]\n  s_waitcnt vmcnt(0)\n"
        "  ; Decode UE8M0 scale: e==0 -> 0.0f else (e << 23) as float\n"
        "  v_cmp_eq_u32_e32 vcc, 0, v8\n  v_lshlrev_b32_e32 v9, 23, v8\n"
        "  v_mov_b32_e32 v10, 0\n  v_cndmask_b32_e32 v9, v9, v10, vcc\n" /* v9 = scale */
        "  v_mov_b32_e32 v11, 0\n" /* block_acc */
        "  s_lshl_b32 s34, s33, 4\n" /* b * 16 */
        "  s_lshl_b32 s35, s33, 7\n" /* b * 32 * 4 (byte offset in X) */
        "  s_mov_b32 s36, 0\n"       /* p = 0..15 */
        ".Lp:\n  s_cmp_lt_u32 s36, 16\n  s_cbranch_scc0 .Lpd\n"
        "  s_add_u32 s37, s34, s36\n  v_add_u32_e32 v12, s37, v3\n"
        "  global_load_ubyte v13, v12, s[6:7]\n" /* packed byte (lo, hi) */
        "  s_lshl_b32 s38, s36, 3\n  s_add_u32 s38, s35, s38\n"
        "  s_load_dword s39, s[4:5], s38\n"       /* X[t, 32*b + 2*p] */
        "  s_add_u32 s38, s38, 4\n"
        "  s_load_dword s42, s[4:5], s38\n"       /* X[t, 32*b + 2*p + 1] */
        "  s_waitcnt lgkmcnt(0) vmcnt(0)\n"
        "  v_and_b32_e32 v14, 15, v13\n"
        "  v_lshrrev_b32_e32 v15, 4, v13\n");
    emit_e2m1_decode(&s, 14, 16, 18, 19);
    emit_e2m1_decode(&s, 15, 17, 18, 19);
    ops_sb_add(&s,
        "  v_fma_f32 v11, s39, v16, v11\n"
        "  v_fma_f32 v11, s42, v17, v11\n"
        "  s_add_u32 s36, s36, 1\n  s_branch .Lp\n"
        ".Lpd:\n"
        "  v_fma_f32 v6, v11, v9, v6\n"
        "  s_add_u32 s33, s33, 1\n  s_branch .Lb\n"
        ".Lbd:\n"
        "  global_store_dword v5, v6, s[12:13]\n"
        "  s_add_u32 s4, s4, s28\n  s_addc_u32 s5, s5, 0\n"
        "  s_add_u32 s12, s12, s29\n  s_addc_u32 s13, s13, 0\n"
        "  s_add_u32 s32, s32, 1\n  s_branch .Lt\n"
        ".Ldone:\n  s_mov_b64 exec, s[40:41]\n"
        ".Lret:\n  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 6. Bundle 2 Frontier Extensions (Items 11, 12, 14, 16) ------------ */

struct ka_v3_smooth {
    uint64_t w_up_va;
    uint64_t w_down_va;
    uint64_t smooth_va;
    uint32_t hidden_dim;
    uint32_t inter_dim;
};

static char *gen_v3_smooth_up_down(void) {
    /* Grid = {ceil(hidden_dim / 64), inter_dim, 1}, WG = {64, 1, 1}.
     * wgid_y = j in [0, inter_dim), h = wgid_x * 64 + lane in [0, hidden_dim).
     * W_up[j, h] *= s[j]; W_down[h, j] /= s[j]. Zero-cost exact SwiGLU transform. */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_v3_smooth_up_down\n"
        "  .wave64\n  .workgroup_id x y\n"
        "  .vgprs 16\n  .sgprs 24\n  .kernarg_size 32\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7],  s[0:1], 0x00\n" /* w_up=s[4:5], w_down=s[6:7] */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n" /* smooth=s[8:9], hidden=s10, inter=s11 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshl_b32 s12, s2, 6\n"
        "  v_add_u32_e32 v1, s12, v0\n" /* h */
        "  v_cmp_gt_u32_e32 vcc, s10, v1\n"
        "  s_and_saveexec_b64 s[16:17], vcc\n"
        "  s_cbranch_execz .Ldone\n"
        "  s_lshl_b32 s13, s3, 2\n"
        "  s_load_dword s14, s[8:9], s13\n" /* s[j] */
        "  s_waitcnt lgkmcnt(0)\n"
        "  v_mov_b32_e32 v2, s14\n"
        "  v_rcp_f32_e32 v3, v2\n  s_nop 0\n" /* inv_s = 1 / s[j] */
        "  ; W_up[j, h] at offset (j * hidden + h) * 4\n"
        "  s_mul_i32 s15, s3, s10\n"
        "  v_add_u32_e32 v4, s15, v1\n"
        "  v_lshlrev_b32_e32 v4, 2, v4\n"
        "  global_load_dword v5, v4, s[4:5]\n"
        "  ; W_down[h, j] at offset (h * inter + j) * 4\n"
        "  v_mul_lo_u32 v6, v1, s11\n"
        "  v_add_u32_e32 v6, s3, v6\n"
        "  v_lshlrev_b32_e32 v6, 2, v6\n"
        "  global_load_dword v7, v6, s[6:7]\n"
        "  s_waitcnt vmcnt(0)\n"
        "  v_mul_f32_e32 v5, v5, v2\n"
        "  v_mul_f32_e32 v7, v7, v3\n"
        "  global_store_dword v4, v5, s[4:5]\n"
        "  global_store_dword v6, v7, s[6:7]\n"
        ".Ldone:\n  s_mov_b64 exec, s[16:17]\n"
        "  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

struct ka_v3_ldlq {
    uint64_t w_va;
    uint64_t err_va;
    uint64_t linv_va;
    uint32_t rows;
    uint32_t cols;
    uint32_t col_j;
    uint32_t pad;
};

static char *gen_v3_ldlq_col_update(void) {
    /* Grid = {ceil(trailing_cols / 64), rows, 1}, WG = {64, 1, 1}.
     * r = wgid_y, c = col_j + 1 + wgid_x * 64 + lane < cols.
     * W[r, c] -= err[r] * l_inv[c]. */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_v3_ldlq_col_update\n"
        "  .wave64\n  .workgroup_id x y\n"
        "  .vgprs 16\n  .sgprs 24\n  .kernarg_size 40\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7],   s[0:1], 0x00\n" /* w=s[4:5], err=s[6:7] */
        "  s_load_dwordx4 s[8:11],  s[0:1], 0x10\n" /* linv=s[8:9], rows=s10, cols=s11 */
        "  s_load_dword   s12,     s[0:1], 0x20\n" /* col_j=s12 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshl_b32 s13, s2, 6\n"
        "  s_add_u32 s13, s13, s12\n"
        "  s_add_u32 s13, s13, 1\n"
        "  v_add_u32_e32 v1, s13, v0\n" /* c = col_j + 1 + wgid_x*64 + lane */
        "  v_cmp_gt_u32_e32 vcc, s11, v1\n"
        "  s_and_saveexec_b64 s[16:17], vcc\n"
        "  s_cbranch_execz .Ldone\n"
        "  s_lshl_b32 s14, s3, 2\n"
        "  s_load_dword s15, s[6:7], s14\n" /* err[r] */
        "  s_waitcnt lgkmcnt(0)\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  global_load_dword v3, v2, s[8:9]\n" /* l_inv[c] */
        "  s_mul_i32 s18, s3, s11\n"
        "  v_add_u32_e32 v4, s18, v1\n"
        "  v_lshlrev_b32_e32 v4, 2, v4\n"
        "  global_load_dword v5, v4, s[4:5]\n" /* W[r, c] */
        "  s_waitcnt vmcnt(0)\n"
        "  v_mul_f32_e32 v6, s15, v3\n"
        "  v_sub_f32_e32 v5, v5, v6\n"
        "  global_store_dword v4, v5, s[4:5]\n"
        ".Ldone:\n  s_mov_b64 exec, s[16:17]\n"
        "  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

struct ka_v3_rspo_icepop {
    uint64_t log_pi_va;
    uint64_t old_lp_va;
    uint64_t rs_ratio_va;
    uint64_t out_w_va;
    uint64_t out_keep_va;
    uint32_t num_tokens;
    float icepop_lo;
    float icepop_hi;
    float kpop_kl_max;
    float rspo_floor;
    float clip_lo;
    float clip_hi;
    uint32_t pad;
};

static char *gen_v3_rspo_icepop_mask(void) {
    /* Grid = {ceil(num_tokens / 64), 1, 1}, WG = {64, 1, 1}.
     * Computes IcePop ratio bounds + KPop binary-KL gate + RSPO soft-rescaled clipped weight. */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_v3_rspo_icepop_mask\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 20\n  .sgprs 32\n  .kernarg_size 72\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7],   s[0:1], 0x00\n" /* log_pi=s[4:5], old_lp=s[6:7] */
        "  s_load_dwordx4 s[8:11],  s[0:1], 0x10\n" /* rs_ratio=s[8:9], out_w=s[10:11] */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* out_keep=s[12:13], T=s14, ice_lo=s15 */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x30\n" /* ice_hi=s16, kpop_max=s17, rspo_fl=s18, clip_lo=s19 */
        "  s_load_dword   s20,      s[0:1], 0x40\n" /* clip_hi=s20 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshl_b32 s21, s2, 6\n"
        "  v_add_u32_e32 v1, s21, v0\n"
        "  v_cmp_gt_u32_e32 vcc, s14, v1\n"
        "  s_and_saveexec_b64 s[24:25], vcc\n"
        "  s_cbranch_execz .Ldone\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  global_load_dword v3, v2, s[4:5]\n"  /* log_pi */
        "  global_load_dword v4, v2, s[6:7]\n"  /* old_lp */
        "  global_load_dword v5, v2, s[8:9]\n"  /* rs_ratio */
        "  s_waitcnt vmcnt(0)\n"
        "  ; d = clamp(log_pi - old_lp, -10, 10), r = exp(d)\n"
        "  v_sub_f32_e32 v6, v3, v4\n"
        "  v_max_f32_e32 v6, 0xc1200000, v6\n"
        "  v_min_f32_e32 v6, 0x41200000, v6\n"
        "  v_mul_f32_e32 v7, 0x3fb8aa3b, v6\n"
        "  v_exp_f32_e32 v7, v7\n  s_nop 0\n" /* v7 = ratio_ti */
        "  ; kl_ti = ratio_ti - 1.0 - d\n"
        "  v_mov_b32_e32 v8, 1.0\n"
        "  v_sub_f32_e32 v8, v7, v8\n"
        "  v_sub_f32_e32 v8, v8, v6\n"
        "  v_max_f32_e32 v8, 0, v8\n" /* v8 = kl_ti >= 0 */
        "  ; keep = (r >= ice_lo) && (r <= ice_hi) && (kl_ti <= kpop_max)\n"
        "  v_mov_b32_e32 v9, 1\n"
        "  v_mov_b32_e32 v10, 0\n"
        "  v_cmp_le_f32_e32 vcc, s15, v7\n"     /* s15 <= v7 */
        "  v_cndmask_b32_e32 v9, v10, v9, vcc\n"
        "  v_cmp_ge_f32_e32 vcc, s16, v7\n"     /* s16 >= v7 */
        "  v_cndmask_b32_e32 v9, v10, v9, vcc\n"
        "  v_cmp_ge_f32_e32 vcc, s17, v8\n"     /* s17 >= v8 */
        "  v_cndmask_b32_e32 v9, v10, v9, vcc\n"
        "  ; RSPO soft rescaling: w = clamp(ratio_ti * max(rspo_floor, rs_ratio), clip_lo, clip_hi)\n"
        "  v_max_f32_e32 v11, s18, v5\n"
        "  v_mul_f32_e32 v12, v7, v11\n"
        "  v_max_f32_e32 v12, s19, v12\n"
        "  v_min_f32_e32 v12, s20, v12\n"
        "  v_cmp_eq_u32_e32 vcc, 1, v9\n"
        "  v_cndmask_b32_e32 v12, v10, v12, vcc\n"
        "  global_store_dword v2, v12, s[10:11]\n"
        "  global_store_dword v2, v9,  s[12:13]\n"
        ".Ldone:\n  s_mov_b64 exec, s[24:25]\n"
        "  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

struct ka_v3_simko {
    uint64_t probs_va;
    uint64_t ent_va;
    uint64_t adv_va;
    uint64_t out_g_va;
    uint32_t num_tokens;
    uint32_t top_k;
    float ent_thr;
    float neg_top1_mult;
    float scale;
    uint32_t pad;
};

static char *gen_v3_simko_topk_grad(void) {
    /* Grid = {ceil(num_tokens / 64), 1, 1}, WG = {64, 1, 1}. One lane per token.
     * Computes SimKO asymmetric top-K logit gradient:
     *   - If adv > 0 and ent >= ent_thr: sum_p = sum_{k<K} p_k; g_k = -scale * adv * (p_k / sum_p)
     *   - Else if adv > 0: g_0 = -scale * adv, g_{k>0} = 0
     *   - Else (adv < 0): g_0 = -scale * adv * neg_top1_mult (positive push down on top-1), g_{k>0} = 0 */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_v3_simko_topk_grad\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 20\n  .sgprs 28\n  .kernarg_size 56\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7],   s[0:1], 0x00\n" /* probs=s[4:5], ent=s[6:7] */
        "  s_load_dwordx4 s[8:11],  s[0:1], 0x10\n" /* adv=s[8:9], out_g=s[10:11] */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* T=s12, K=s13, ent_thr=s14, neg_m=s15 */
        "  s_load_dword   s16,      s[0:1], 0x30\n" /* scale=s16 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshl_b32 s17, s2, 6\n"
        "  v_add_u32_e32 v1, s17, v0\n" /* tok */
        "  v_cmp_gt_u32_e32 vcc, s12, v1\n"
        "  s_and_saveexec_b64 s[20:21], vcc\n"
        "  s_cbranch_execz .Ldone\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n"
        "  global_load_dword v3, v2, s[6:7]\n" /* ent */
        "  global_load_dword v4, v2, s[8:9]\n" /* adv */
        "  s_waitcnt vmcnt(0)\n"
        "  ; Pass 1: sum_p over k in [0, K)\n"
        "  v_mul_lo_u32 v5, v1, s13\n" /* base_idx = tok * K */
        "  v_mov_b32_e32 v6, 0x322bcc77\n" /* 1e-8 */
        "  s_mov_b32 s18, 0\n"
        ".Ls1:\n  s_cmp_lt_u32 s18, s13\n  s_cbranch_scc0 .Ls1d\n"
        "  v_add_u32_e32 v7, s18, v5\n"
        "  v_lshlrev_b32_e32 v7, 2, v7\n"
        "  global_load_dword v8, v7, s[4:5]\n"
        "  s_waitcnt vmcnt(0)\n"
        "  v_add_f32_e32 v6, v6, v8\n"
        "  s_add_u32 s18, s18, 1\n  s_branch .Ls1\n"
        ".Ls1d:\n"
        "  v_rcp_f32_e32 v9, v6\n  s_nop 0\n" /* inv_sum_p */
        "  ; Determine mode: is_pos = (0 < adv), is_hi_ent = (ent_thr <= ent)\n"
        "  v_mov_b32_e32 v10, 0\n"
        "  v_mov_b32_e32 v11, 1\n"
        "  v_cmp_lt_f32_e32 vcc, 0, v4\n"     /* 0 < adv */
        "  v_cndmask_b32_e32 v12, v10, v11, vcc\n" /* v12 = is_pos */
        "  v_cmp_le_f32_e32 vcc, s14, v3\n"   /* ent_thr <= ent */
        "  v_cndmask_b32_e32 v13, v10, v12, vcc\n" /* v13 = use_topk_pos (is_pos && is_hi_ent) */
        "  ; neg_scale_adv = -scale * adv\n"
        "  v_mul_f32_e32 v14, s16, v4\n"
        "  v_xor_b32_e32 v14, 0x80000000, v14\n"
        "  ; Pass 2: store out_g[tok*K + k]\n"
        "  s_mov_b32 s18, 0\n"
        ".Ls2:\n  s_cmp_lt_u32 s18, s13\n  s_cbranch_scc0 .Ldone\n"
        "  v_add_u32_e32 v7, s18, v5\n"
        "  v_lshlrev_b32_e32 v7, 2, v7\n"
        "  global_load_dword v8, v7, s[4:5]\n" /* p_k */
        "  s_waitcnt vmcnt(0)\n"
        "  ; topk_val = (-scale * adv) * (p_k * inv_sum_p)\n"
        "  v_mul_f32_e32 v15, v8, v9\n"
        "  v_mul_f32_e32 v15, v14, v15\n"
        "  ; fallback_val for k==0: is_pos ? (-scale*adv) : (-scale*adv*neg_m); for k>0: 0\n"
        "  v_mul_f32_e32 v16, s15, v14\n"
        "  v_cmp_eq_u32_e32 vcc, 1, v12\n"
        "  v_cndmask_b32_e32 v16, v16, v14, vcc\n"
        "  s_cmp_eq_u32 s18, 0\n"
        "  s_cbranch_scc1 .Lk0\n"
        "  v_mov_b32_e32 v16, 0\n"
        ".Lk0:\n"
        "  v_cmp_eq_u32_e32 vcc, 1, v13\n"
        "  v_cndmask_b32_e32 v17, v16, v15, vcc\n"
        "  global_store_dword v7, v17, s[10:11]\n"
        "  s_add_u32 s18, s18, 1\n  s_branch .Ls2\n"
        ".Ldone:\n  s_mov_b64 exec, s[20:21]\n"
        "  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 12. Fused Rectangular Householder-r GDN Fwd + Bwd (NemoChonk) ----- */

struct ka_v3_gdn_hh_fwd {
    uint64_t q_va;
    uint64_t k_va;
    uint64_t v_va;
    uint64_t g_va;
    uint64_t beta_va;
    uint64_t init_va;
    uint64_t out_va;
    uint64_t final_va;
    uint64_t shist_va;
    uint32_t seq_len;
    uint32_t r;
    uint32_t d_k;
    uint32_t d_v;
    uint32_t flags; /* bit0=has_init, bit1=has_final, bit2=has_shist */
    uint32_t pad;
};

static void emit_add64_u32_mul(struct ops_sb *s, int s_ptr_lo, int s_a, int s_b, int s_tlo) {
    ops_sb_add(s,
        "  s_mul_i32 s%d, s%d, s%d\n"
        "  s_mul_hi_u32 s%d, s%d, s%d\n"
        "  s_add_u32 s%d, s%d, s%d\n"
        "  s_addc_u32 s%d, s%d, s%d\n",
        s_tlo, s_a, s_b,
        s_tlo + 1, s_a, s_b,
        s_ptr_lo, s_ptr_lo, s_tlo,
        s_ptr_lo + 1, s_ptr_lo + 1, s_tlo + 1);
}

static void emit_add64_u64_u32_mul(struct ops_sb *s, int s_ptr_lo, int s_xlo, int s_b, int s_tlo) {
    /* ptr += ((uint64_t)s[xlo:xlo+1]) * (uint64_t)s[b] */
    ops_sb_add(s,
        "  s_mul_i32 s%d, s%d, s%d\n"
        "  s_mul_hi_u32 s%d, s%d, s%d\n"
        "  s_mul_i32 s%d, s%d, s%d\n"
        "  s_add_u32 s%d, s%d, s%d\n"
        "  s_add_u32 s%d, s%d, s%d\n"
        "  s_addc_u32 s%d, s%d, s%d\n",
        s_tlo, s_xlo, s_b,
        s_tlo + 1, s_xlo, s_b,
        s_tlo + 2, s_xlo + 1, s_b,
        s_tlo + 1, s_tlo + 1, s_tlo + 2,
        s_ptr_lo, s_ptr_lo, s_tlo,
        s_ptr_lo + 1, s_ptr_lo + 1, s_tlo + 1);
}

static void emit_add64_bh_t_stride(struct ops_sb *s, int s_ptr_lo,
                                   int s_T, int s_stride, int s_bh,
                                   int s_xlo, int s_tlo) {
    /* ptr += (uint64_t)bh * ((uint64_t)T * (uint64_t)stride) */
    ops_sb_add(s,
        "  s_mul_i32 s%d, s%d, s%d\n"
        "  s_mul_hi_u32 s%d, s%d, s%d\n",
        s_xlo, s_T, s_stride,
        s_xlo + 1, s_T, s_stride);
    emit_add64_u64_u32_mul(s, s_ptr_lo, s_xlo, s_bh, s_tlo);
}

static char *gen_v3_gdn_hh_fwd(void) {
    /* Grid = {B*H, 1, 1}, WG = {64, 1, 1}, LDS = 32768B (S[d_k][64]).
     * Lane l in [0, d_v) owns column l of S[0..d_k-1, l]; zero cross-lane syncs! */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_v3_gdn_hh_fwd\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 20\n  .sgprs 72\n  .lds 32768\n  .kernarg_size 96\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7],   s[0:1], 0x00\n" /* q, k */
        "  s_load_dwordx4 s[8:11],  s[0:1], 0x10\n" /* v, g */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* beta, init */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x30\n" /* out, final */
        "  s_load_dwordx2 s[20:21], s[0:1], 0x40\n" /* shist */
        "  s_load_dwordx4 s[24:27], s[0:1], 0x48\n" /* T, r, d_k, d_v */
        "  s_load_dwordx2 s[28:29], s[0:1], 0x58\n" /* flags, pad */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; Strides: s30=dk*4, s31=dv*4, s32=r*dk*4, s33=r*dv*4, s34=dk*dv*4, s35=r*4, s36=4\n"
        "  s_lshl_b32 s30, s26, 2\n"
        "  s_lshl_b32 s31, s27, 2\n"
        "  s_mul_i32 s32, s25, s30\n"
        "  s_mul_i32 s33, s25, s31\n"
        "  s_mul_i32 s34, s26, s31\n"
        "  s_lshl_b32 s35, s25, 2\n"
        "  s_mov_b32 s36, 4\n");
    /* Advance all BH pointers by 64-bit bh * T * stride (or bh * dk*dv*4) */
    emit_add64_bh_t_stride(&s, 4,  24, 30, 2, 42, 44); /* q */
    emit_add64_bh_t_stride(&s, 6,  24, 32, 2, 42, 44); /* k */
    emit_add64_bh_t_stride(&s, 8,  24, 33, 2, 42, 44); /* v */
    emit_add64_bh_t_stride(&s, 10, 24, 36, 2, 42, 44); /* g */
    emit_add64_bh_t_stride(&s, 12, 24, 35, 2, 42, 44); /* beta */
    emit_add64_u32_mul(&s, 14, 2, 34, 44);             /* init */
    emit_add64_bh_t_stride(&s, 16, 24, 31, 2, 42, 44); /* out */
    emit_add64_u32_mul(&s, 18, 2, 34, 44);             /* final */
    emit_add64_bh_t_stride(&s, 20, 24, 34, 2, 42, 44); /* shist */
    ops_sb_add(&s,
        "  ; Save lane < d_v mask in s[50:51]; v1 = lane * 4\n"
        "  v_cmp_gt_u32_e32 vcc, s27, v0\n"
        "  s_mov_b64 s[50:51], vcc\n"
        "  v_lshlrev_b32_e32 v1, 2, v0\n"
        "  ; Initialize S[0..d_k-1, lane] in LDS (row i at (i<<8) + lane*4)\n"
        "  s_mov_b32 s52, 0\n" /* i = 0 */
        "  s_and_b32 s53, s28, 1\n"
        ".Lin_lp:\n  s_cmp_lt_u32 s52, s26\n  s_cbranch_scc0 .Lin_dn\n"
        "  s_lshl_b32 s54, s52, 8\n"
        "  v_add_u32_e32 v2, s54, v1\n"
        "  v_mov_b32_e32 v3, 0\n"
        "  s_cmp_eq_u32 s53, 0\n  s_cbranch_scc1 .Lin_st\n"
        "  s_and_saveexec_b64 s[56:57], s[50:51]\n"
        "  global_load_dword v3, v1, s[14:15]\n"
        "  s_waitcnt vmcnt(0)\n"
        "  s_mov_b64 exec, s[56:57]\n"
        "  s_add_u32 s14, s14, s31\n  s_addc_u32 s15, s15, 0\n"
        ".Lin_st:\n  ds_write_b32 v2, v3\n"
        "  s_add_u32 s52, s52, 1\n  s_branch .Lin_lp\n"
        ".Lin_dn:\n  s_waitcnt lgkmcnt(0)\n"
        "  ; Main timestep loop t = 0..T-1 (s58)\n"
        "  s_mov_b32 s58, 0\n"
        ".Lt_lp:\n  s_cmp_lt_u32 s58, s24\n  s_cbranch_scc0 .Lt_dn\n"
        "  ; 1. Load g[t], compute decay = exp(clamp(g, -80, 0))\n"
        "  s_load_dword s59, s[10:11], 0\n  s_waitcnt lgkmcnt(0)\n"
        "  s_add_u32 s10, s10, 4\n  s_addc_u32 s11, s11, 0\n"
        "  v_mov_b32_e32 v4, s59\n"
        "  v_max_f32_e32 v4, 0xc2a00000, v4\n" /* -80.0 */
        "  v_min_f32_e32 v4, 0, v4\n"          /* 0.0 */
        "  v_mul_f32_e32 v4, 0x3fb8aa3b, v4\n"
        "  v_exp_f32_e32 v4, v4\n  s_nop 0\n"
        "  ; Decay S in LDS & optionally save post-decay S to s_hist[t]\n"
        "  s_mov_b32 s52, 0\n"
        "  s_and_b32 s53, s28, 4\n"
        ".Ld_lp:\n  s_cmp_lt_u32 s52, s26\n  s_cbranch_scc0 .Ld_dn\n"
        "  s_lshl_b32 s54, s52, 8\n"
        "  v_add_u32_e32 v2, s54, v1\n"
        "  ds_read_b32 v3, v2\n  s_waitcnt lgkmcnt(0)\n"
        "  v_mul_f32_e32 v3, v3, v4\n"
        "  ds_write_b32 v2, v3\n"
        "  s_cmp_eq_u32 s53, 0\n  s_cbranch_scc1 .Ld_nx\n"
        "  s_and_saveexec_b64 s[56:57], s[50:51]\n"
        "  global_store_dword v1, v3, s[20:21]\n"
        "  s_mov_b64 exec, s[56:57]\n"
        "  s_add_u32 s20, s20, s31\n  s_addc_u32 s21, s21, 0\n"
        ".Ld_nx:\n  s_add_u32 s52, s52, 1\n  s_branch .Ld_lp\n"
        ".Ld_dn:\n  s_waitcnt lgkmcnt(0) vmcnt(0)\n");
    ops_sb_add(&s,
        "  ; 2. Householder loop u = 0..r-1 (s60)\n"
        "  s_mov_b32 s60, 0\n"
        ".Lu_lp:\n  s_cmp_lt_u32 s60, s25\n  s_cbranch_scc0 .Lu_dn\n"
        "  v_mov_b32_e32 v5, 0\n" /* pred */
        "  s_mov_b32 s52, 0\n"
        ".Lp_lp:\n  s_cmp_lt_u32 s52, s26\n  s_cbranch_scc0 .Lp_dn\n"
        "  s_lshl_b32 s54, s52, 2\n"
        "  s_load_dword s61, s[6:7], s54\n"
        "  s_lshl_b32 s55, s52, 8\n"
        "  v_add_u32_e32 v2, s55, v1\n"
        "  ds_read_b32 v3, v2\n  s_waitcnt lgkmcnt(0)\n"
        "  v_fma_f32 v5, s61, v3, v5\n"
        "  s_add_u32 s52, s52, 1\n  s_branch .Lp_lp\n"
        ".Lp_dn:\n"
        "  ; delta = beta_u * (v_u - pred)\n"
        "  s_load_dword s62, s[12:13], 0\n"
        "  v_mov_b32_e32 v6, 0\n"
        "  s_and_saveexec_b64 s[56:57], s[50:51]\n"
        "  global_load_dword v6, v1, s[8:9]\n"
        "  s_waitcnt vmcnt(0) lgkmcnt(0)\n"
        "  s_mov_b64 exec, s[56:57]\n"
        "  v_sub_f32_e32 v6, v6, v5\n"
        "  v_mul_f32_e32 v6, s62, v6\n"
        "  ; Rank-1 update S[i, lane] += k_u[i] * delta[lane]\n"
        "  s_mov_b32 s52, 0\n"
        ".Lr_lp:\n  s_cmp_lt_u32 s52, s26\n  s_cbranch_scc0 .Lr_dn\n"
        "  s_lshl_b32 s54, s52, 2\n"
        "  s_load_dword s61, s[6:7], s54\n"
        "  s_lshl_b32 s55, s52, 8\n"
        "  v_add_u32_e32 v2, s55, v1\n"
        "  ds_read_b32 v3, v2\n  s_waitcnt lgkmcnt(0)\n"
        "  v_fma_f32 v3, s61, v6, v3\n"
        "  ds_write_b32 v2, v3\n  s_waitcnt lgkmcnt(0)\n"
        "  s_add_u32 s52, s52, 1\n  s_branch .Lr_lp\n"
        ".Lr_dn:\n"
        "  s_add_u32 s6, s6, s30\n  s_addc_u32 s7, s7, 0\n"
        "  s_add_u32 s8, s8, s31\n  s_addc_u32 s9, s9, 0\n"
        "  s_add_u32 s12, s12, 4\n  s_addc_u32 s13, s13, 0\n"
        "  s_add_u32 s60, s60, 1\n  s_branch .Lu_lp\n"
        ".Lu_dn:\n"
        "  ; 3. Output read out[t, lane] = sum_i S[i, lane] * q[t, i]\n"
        "  v_mov_b32_e32 v5, 0\n"
        "  s_mov_b32 s52, 0\n"
        ".Lo_lp:\n  s_cmp_lt_u32 s52, s26\n  s_cbranch_scc0 .Lo_dn\n"
        "  s_lshl_b32 s54, s52, 2\n"
        "  s_load_dword s61, s[4:5], s54\n"
        "  s_lshl_b32 s55, s52, 8\n"
        "  v_add_u32_e32 v2, s55, v1\n"
        "  ds_read_b32 v3, v2\n  s_waitcnt lgkmcnt(0)\n"
        "  v_fma_f32 v5, s61, v3, v5\n"
        "  s_add_u32 s52, s52, 1\n  s_branch .Lo_lp\n"
        ".Lo_dn:\n"
        "  s_and_saveexec_b64 s[56:57], s[50:51]\n"
        "  global_store_dword v1, v5, s[16:17]\n"
        "  s_mov_b64 exec, s[56:57]\n  s_waitcnt vmcnt(0)\n"
        "  s_add_u32 s4, s4, s30\n  s_addc_u32 s5, s5, 0\n"
        "  s_add_u32 s16, s16, s31\n  s_addc_u32 s17, s17, 0\n"
        "  s_add_u32 s58, s58, 1\n  s_branch .Lt_lp\n"
        ".Lt_dn:\n"
        "  ; Optionally write final_state[0..d_k-1, lane]\n"
        "  s_and_b32 s53, s28, 2\n  s_cmp_eq_u32 s53, 0\n  s_cbranch_scc1 .Lf_end\n"
        "  s_mov_b32 s52, 0\n"
        ".Lf_lp:\n  s_cmp_lt_u32 s52, s26\n  s_cbranch_scc0 .Lf_end\n"
        "  s_lshl_b32 s54, s52, 8\n"
        "  v_add_u32_e32 v2, s54, v1\n"
        "  ds_read_b32 v3, v2\n  s_waitcnt lgkmcnt(0)\n"
        "  s_and_saveexec_b64 s[56:57], s[50:51]\n"
        "  global_store_dword v1, v3, s[18:19]\n"
        "  s_mov_b64 exec, s[56:57]\n"
        "  s_add_u32 s18, s18, s31\n  s_addc_u32 s19, s19, 0\n"
        "  s_add_u32 s52, s52, 1\n  s_branch .Lf_lp\n"
        ".Lf_end:\n  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

struct ka_v3_gdn_hh_bwd {
    uint64_t q_va;        /* 0x00 */
    uint64_t k_va;        /* 0x08 */
    uint64_t v_va;        /* 0x10 */
    uint64_t g_va;        /* 0x18 */
    uint64_t beta_va;     /* 0x20 */
    uint64_t shist_va;    /* 0x28 */
    uint64_t dout_va;     /* 0x30 */
    uint64_t dfinal_va;   /* 0x38 */
    uint64_t dq_va;       /* 0x40 */
    uint64_t dk_va;       /* 0x48 */
    uint64_t dv_va;       /* 0x50 */
    uint64_t dg_va;       /* 0x58 */
    uint64_t dbeta_va;    /* 0x60 */
    uint64_t dinit_va;    /* 0x68 */
    uint32_t seq_len;     /* 0x70 */
    uint32_t r;           /* 0x74 */
    uint32_t d_k;         /* 0x78 */
    uint32_t d_v;         /* 0x7c */
    uint32_t flags;       /* 0x80: bit0=has_dfinal, bit1=has_dinit */
    uint32_t pad;         /* 0x84 */
};

static char *gen_v3_gdn_hh_bwd(void) {
    /* Grid = {B*H, 1, 1}, WG = {64, 1, 1}, LDS = 65536B:
     *   S  in LDS [0 .. 32768), dS in LDS [32768 .. 65536).
     *   v24..v27 store err_u[lane] = v_u - pred_u for u=0..3 (r <= 4). */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_v3_gdn_hh_bwd\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 32\n  .sgprs 96\n  .lds 65536\n  .kernarg_size 136\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7],   s[0:1], 0x00\n" /* q, k */
        "  s_load_dwordx4 s[8:11],  s[0:1], 0x10\n" /* v, g */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* beta, shist */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x30\n" /* dout, dfinal */
        "  s_load_dwordx4 s[20:23], s[0:1], 0x40\n" /* dq, dk */
        "  s_load_dwordx4 s[24:27], s[0:1], 0x50\n" /* dv, dg */
        "  s_load_dwordx4 s[28:31], s[0:1], 0x60\n" /* dbeta, dinit */
        "  s_load_dwordx4 s[32:35], s[0:1], 0x70\n" /* T, r, d_k, d_v */
        "  s_load_dwordx2 s[36:37], s[0:1], 0x80\n" /* flags, pad */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; Strides: s40=dk*4, s41=dv*4, s42=r*dk*4, s43=r*dv*4, s44=dk*dv*4, s45=r*4, s46=4\n"
        "  s_lshl_b32 s40, s34, 2\n"
        "  s_lshl_b32 s41, s35, 2\n"
        "  s_mul_i32 s42, s33, s40\n"
        "  s_mul_i32 s43, s33, s41\n"
        "  s_mul_i32 s44, s34, s41\n"
        "  s_lshl_b32 s45, s33, 2\n"
        "  s_mov_b32 s46, 4\n");
    /* Advance all BH pointers by 64-bit bh * T * stride (or bh * dk*dv*4) */
    emit_add64_bh_t_stride(&s, 4,  32, 40, 2, 52, 54); /* q */
    emit_add64_bh_t_stride(&s, 6,  32, 42, 2, 52, 54); /* k */
    emit_add64_bh_t_stride(&s, 8,  32, 43, 2, 52, 54); /* v */
    emit_add64_bh_t_stride(&s, 10, 32, 46, 2, 52, 54); /* g */
    emit_add64_bh_t_stride(&s, 12, 32, 45, 2, 52, 54); /* beta */
    emit_add64_bh_t_stride(&s, 14, 32, 44, 2, 52, 54); /* shist */
    emit_add64_bh_t_stride(&s, 16, 32, 41, 2, 52, 54); /* dout */
    emit_add64_u32_mul(&s, 18, 2, 44, 54);             /* dfinal */
    emit_add64_bh_t_stride(&s, 20, 32, 40, 2, 52, 54); /* dq */
    emit_add64_bh_t_stride(&s, 22, 32, 42, 2, 52, 54); /* dk */
    emit_add64_bh_t_stride(&s, 24, 32, 43, 2, 52, 54); /* dv */
    emit_add64_bh_t_stride(&s, 26, 32, 46, 2, 52, 54); /* dg */
    emit_add64_bh_t_stride(&s, 28, 32, 45, 2, 52, 54); /* dbeta */
    emit_add64_u32_mul(&s, 30, 2, 44, 54);             /* dinit */
    ops_sb_add(&s,
        "  ; Save lane < d_v mask in s[58:59]; lane==0 mask in s[60:61]; v1 = lane*4\n"
        "  v_cmp_gt_u32_e32 vcc, s35, v0\n  s_mov_b64 s[58:59], vcc\n"
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n    s_mov_b64 s[60:61], vcc\n"
        "  v_lshlrev_b32_e32 v1, 2, v0\n"
        "  ; Init dS in LDS [32768..65536) from d_final_state or 0\n"
        "  s_mov_b32 s62, 0\n  s_and_b32 s63, s36, 1\n"
        ".Lbi_lp:\n  s_cmp_lt_u32 s62, s34\n  s_cbranch_scc0 .Lbi_dn\n"
        "  s_lshl_b32 s64, s62, 8\n  s_add_u32 s64, s64, 32768\n"
        "  v_add_u32_e32 v2, s64, v1\n  v_mov_b32_e32 v3, 0\n"
        "  s_cmp_eq_u32 s63, 0\n  s_cbranch_scc1 .Lbi_st\n"
        "  s_and_saveexec_b64 s[66:67], s[58:59]\n"
        "  global_load_dword v3, v1, s[18:19]\n  s_waitcnt vmcnt(0)\n"
        "  s_mov_b64 exec, s[66:67]\n"
        "  s_add_u32 s18, s18, s41\n  s_addc_u32 s19, s19, 0\n"
        ".Lbi_st:\n  ds_write_b32 v2, v3\n"
        "  s_add_u32 s62, s62, 1\n  s_branch .Lbi_lp\n"
        ".Lbi_dn:\n  s_waitcnt lgkmcnt(0)\n"
        "  ; Reverse timestep loop t = T-1 down to 0 (s68)\n"
        "  s_sub_u32 s68, s32, 1\n"
        ".Lbt_lp:\n  s_cmp_ge_i32 s68, 0\n  s_cbranch_scc0 .Lbt_dn\n"
        "  ; Compute per-t base pointers in s[70:71]=shist_t, s[72:73]=k_t, s[74:75]=v_t, s[76:77]=beta_t\n"
        "  s_mov_b32 s70, s14\n  s_mov_b32 s71, s15\n");
    emit_add64_u32_mul(&s, 70, 68, 44, 54); /* shist_t */
    ops_sb_add(&s,
        "  ; Load S_after_decay[t] into LDS [0..32768)\n"
        "  s_mov_b32 s62, 0\n"
        ".Lls_lp:\n  s_cmp_lt_u32 s62, s34\n  s_cbranch_scc0 .Lls_dn\n"
        "  s_lshl_b32 s64, s62, 8\n  v_add_u32_e32 v2, s64, v1\n"
        "  v_mov_b32_e32 v3, 0\n"
        "  s_and_saveexec_b64 s[66:67], s[58:59]\n"
        "  global_load_dword v3, v1, s[70:71]\n  s_waitcnt vmcnt(0)\n"
        "  s_mov_b64 exec, s[66:67]\n"
        "  ds_write_b32 v2, v3\n"
        "  s_add_u32 s70, s70, s41\n  s_addc_u32 s71, s71, 0\n"
        "  s_add_u32 s62, s62, 1\n  s_branch .Lls_lp\n"
        ".Lls_dn:\n  s_waitcnt lgkmcnt(0)\n"
        "  ; Mini forward replay u = 0..r-1 -> S_after[t] in LDS & err_u in v24..v27\n"
        "  s_mov_b32 s72, s6\n   s_mov_b32 s73, s7\n"
        "  s_mov_b32 s74, s8\n   s_mov_b32 s75, s9\n"
        "  s_mov_b32 s76, s12\n  s_mov_b32 s77, s13\n");
    emit_add64_u32_mul(&s, 72, 68, 42, 54); /* k_t */
    emit_add64_u32_mul(&s, 74, 68, 43, 54); /* v_t */
    emit_add64_u32_mul(&s, 76, 68, 45, 54); /* beta_t */
    ops_sb_add(&s,
        "  s_mov_b32 s69, 0\n" /* u = 0 */
        ".Lrf_lp:\n  s_cmp_lt_u32 s69, s33\n  s_cbranch_scc0 .Lrf_dn\n"
        "  v_mov_b32_e32 v5, 0\n  s_mov_b32 s62, 0\n"
        ".Lrp_lp:\n  s_cmp_lt_u32 s62, s34\n  s_cbranch_scc0 .Lrp_dn\n"
        "  s_lshl_b32 s64, s62, 2\n  s_load_dword s78, s[72:73], s64\n"
        "  s_lshl_b32 s65, s62, 8\n  v_add_u32_e32 v2, s65, v1\n"
        "  ds_read_b32 v3, v2\n  s_waitcnt lgkmcnt(0)\n"
        "  v_fma_f32 v5, s78, v3, v5\n"
        "  s_add_u32 s62, s62, 1\n  s_branch .Lrp_lp\n"
        ".Lrp_dn:\n"
        "  s_load_dword s79, s[76:77], 0\n  v_mov_b32_e32 v6, 0\n"
        "  s_and_saveexec_b64 s[66:67], s[58:59]\n"
        "  global_load_dword v6, v1, s[74:75]\n  s_waitcnt vmcnt(0) lgkmcnt(0)\n"
        "  s_mov_b64 exec, s[66:67]\n"
        "  v_sub_f32_e32 v7, v6, v5\n" /* err_u = v_u - pred_u (zero for lane >= d_v) */
        "  v_mov_b32_e32 v8, 0\n"
        "  s_mov_b64 vcc, s[58:59]\n"
        "  v_cndmask_b32_e32 v7, v8, v7, vcc\n"
        "  ; Save err_u into v24..v27 based on u (s69)\n"
        "  s_cmp_eq_u32 s69, 0\n  s_cbranch_scc0 .Le1\n  v_mov_b32_e32 v24, v7\n  s_branch .Le_ok\n"
        ".Le1:\n  s_cmp_eq_u32 s69, 1\n  s_cbranch_scc0 .Le2\n  v_mov_b32_e32 v25, v7\n  s_branch .Le_ok\n"
        ".Le2:\n  s_cmp_eq_u32 s69, 2\n  s_cbranch_scc0 .Le3\n  v_mov_b32_e32 v26, v7\n  s_branch .Le_ok\n"
        ".Le3:\n  v_mov_b32_e32 v27, v7\n"
        ".Le_ok:\n"
        "  v_mul_f32_e32 v6, s79, v7\n" /* delta_u */
        "  s_mov_b32 s62, 0\n"
        ".Lru_lp:\n  s_cmp_lt_u32 s62, s34\n  s_cbranch_scc0 .Lru_dn\n"
        "  s_lshl_b32 s64, s62, 2\n  s_load_dword s78, s[72:73], s64\n"
        "  s_lshl_b32 s65, s62, 8\n  v_add_u32_e32 v2, s65, v1\n"
        "  ds_read_b32 v3, v2\n  s_waitcnt lgkmcnt(0)\n"
        "  v_fma_f32 v3, s78, v6, v3\n"
        "  ds_write_b32 v2, v3\n  s_waitcnt lgkmcnt(0)\n"
        "  s_add_u32 s62, s62, 1\n  s_branch .Lru_lp\n"
        ".Lru_dn:\n"
        "  s_add_u32 s72, s72, s40\n  s_addc_u32 s73, s73, 0\n"
        "  s_add_u32 s74, s74, s41\n  s_addc_u32 s75, s75, 0\n"
        "  s_add_u32 s76, s76, 4\n    s_addc_u32 s77, s77, 0\n"
        "  s_add_u32 s69, s69, 1\n    s_branch .Lrf_lp\n"
        ".Lrf_dn:\n"
        "  ; 1. Adjoint of out[t] = S_after^T @ q[t]\n"
        "  ; Load dout[t, lane] into v9 (0 if lane >= d_v)\n"
        "  s_mov_b32 s70, s16\n  s_mov_b32 s71, s17\n");
    emit_add64_u32_mul(&s, 70, 68, 41, 54); /* dout_t */
    ops_sb_add(&s,
        "  v_mov_b32_e32 v9, 0\n"
        "  s_and_saveexec_b64 s[66:67], s[58:59]\n"
        "  global_load_dword v9, v1, s[70:71]\n  s_waitcnt vmcnt(0)\n"
        "  s_mov_b64 exec, s[66:67]\n"
        "  s_mov_b32 s70, s4\n   s_mov_b32 s71, s5\n"
        "  s_mov_b32 s80, s20\n  s_mov_b32 s81, s21\n");
    emit_add64_u32_mul(&s, 70, 68, 40, 54); /* q_t */
    emit_add64_u32_mul(&s, 80, 68, 40, 54); /* dq_t */
    ops_sb_add(&s,
        "  s_mov_b32 s62, 0\n"
        ".Ldq_lp:\n  s_cmp_lt_u32 s62, s34\n  s_cbranch_scc0 .Ldq_dn\n"
        "  s_lshl_b32 s64, s62, 2\n  s_load_dword s78, s[70:71], s64\n"
        "  s_lshl_b32 s65, s62, 8\n  v_add_u32_e32 v2, s65, v1\n"
        "  s_add_u32 s82, s65, 32768\n  v_add_u32_e32 v10, s82, v1\n"
        "  ds_read_b32 v3, v2\n"   /* S_after[i, lane] */
        "  ds_read_b32 v4, v10\n"  /* dS[i, lane] */
        "  s_waitcnt lgkmcnt(0)\n"
        "  v_mul_f32_e32 v11, v3, v9\n"); /* S * dout */
    ops_emit_wave64_sum_f32(&s, 11, 83);
    ops_sb_add(&s,
        "  v_mov_b32_e32 v12, s64\n"
        "  s_and_saveexec_b64 s[66:67], s[60:61]\n"
        "  global_store_dword v12, v11, s[80:81]\n" /* dq[t, i] */
        "  s_mov_b64 exec, s[66:67]\n"
        "  v_fma_f32 v4, s78, v9, v4\n" /* dS += q[t,i] * dout */
        "  ds_write_b32 v10, v4\n  s_waitcnt lgkmcnt(0)\n"
        "  s_add_u32 s62, s62, 1\n  s_branch .Ldq_lp\n"
        ".Ldq_dn:\n  s_waitcnt vmcnt(0)\n"
        "  ; 2. Reverse Householder loop u = r-1 down to 0 (s69)\n"
        "  ; Note: s[72:73], s[74:75], s[76:77] point one past end of t's r steps!\n"
        "  ; Set output dk_t_end, dv_t_end, dbeta_t_end similarly.\n"
        "  s_mov_b32 s80, s22\n  s_mov_b32 s81, s23\n"
        "  s_mov_b32 s84, s24\n  s_mov_b32 s85, s25\n"
        "  s_mov_b32 s86, s28\n  s_mov_b32 s87, s29\n"
        "  s_add_u32 s88, s68, 1\n");
    emit_add64_u32_mul(&s, 80, 88, 42, 54); /* dk[(t+1)*r] */
    emit_add64_u32_mul(&s, 84, 88, 43, 54); /* dv[(t+1)*r] */
    emit_add64_u32_mul(&s, 86, 88, 45, 54); /* dbeta[(t+1)*r] */
    ops_sb_add(&s,
        "  s_sub_u32 s69, s33, 1\n"
        ".Lbu_lp:\n  s_cmp_ge_i32 s69, 0\n  s_cbranch_scc0 .Lbu_dn\n"
        "  ; Step pointers back by 1 Householder slot\n"
        "  s_sub_u32 s72, s72, s40\n  s_subb_u32 s73, s73, 0\n"
        "  s_sub_u32 s74, s74, s41\n  s_subb_u32 s75, s75, 0\n"
        "  s_sub_u32 s76, s76, 4\n    s_subb_u32 s77, s77, 0\n"
        "  s_sub_u32 s80, s80, s40\n  s_subb_u32 s81, s81, 0\n"
        "  s_sub_u32 s84, s84, s41\n  s_subb_u32 s85, s85, 0\n"
        "  s_sub_u32 s86, s86, 4\n    s_subb_u32 s87, s87, 0\n"
        "  ; Recover err_u into v7 from v24..v27\n"
        "  s_cmp_eq_u32 s69, 0\n  s_cbranch_scc0 .Lge1\n  v_mov_b32_e32 v7, v24\n  s_branch .Lge_ok\n"
        ".Lge1:\n  s_cmp_eq_u32 s69, 1\n  s_cbranch_scc0 .Lge2\n  v_mov_b32_e32 v7, v25\n  s_branch .Lge_ok\n"
        ".Lge2:\n  s_cmp_eq_u32 s69, 2\n  s_cbranch_scc0 .Lge3\n  v_mov_b32_e32 v7, v26\n  s_branch .Lge_ok\n"
        ".Lge3:\n  v_mov_b32_e32 v7, v27\n"
        ".Lge_ok:\n"
        "  s_load_dword s79, s[76:77], 0\n  s_waitcnt lgkmcnt(0)\n" /* beta_u */
        "  v_mul_f32_e32 v6, s79, v7\n" /* delta_u = beta_u * err_u */
        "  ; d_delta[lane] = sum_i dS[i, lane] * k_u[i]\n"
        "  v_mov_b32_e32 v13, 0\n  s_mov_b32 s62, 0\n"
        ".Ldd_lp:\n  s_cmp_lt_u32 s62, s34\n  s_cbranch_scc0 .Ldd_dn\n"
        "  s_lshl_b32 s64, s62, 2\n  s_load_dword s78, s[72:73], s64\n"
        "  s_lshl_b32 s65, s62, 8\n  s_add_u32 s82, s65, 32768\n"
        "  v_add_u32_e32 v10, s82, v1\n"
        "  ds_read_b32 v4, v10\n  s_waitcnt lgkmcnt(0)\n"
        "  v_fma_f32 v13, s78, v4, v13\n"
        "  s_add_u32 s62, s62, 1\n  s_branch .Ldd_lp\n"
        ".Ldd_dn:\n"
        "  v_mov_b32_e32 v8, 0\n"
        "  s_mov_b64 vcc, s[58:59]\n"
        "  v_cndmask_b32_e32 v13, v8, v13, vcc\n"
        "  ; dv[t, u, lane] = beta_u * d_delta[lane]\n"
        "  v_mul_f32_e32 v14, s79, v13\n"
        "  s_and_saveexec_b64 s[66:67], s[58:59]\n"
        "  global_store_dword v1, v14, s[84:85]\n"
        "  s_mov_b64 exec, s[66:67]\n"
        "  ; dbeta[t, u] = sum_{lane} d_delta * err_u\n"
        "  v_mul_f32_e32 v15, v13, v7\n");
    ops_emit_wave64_sum_f32(&s, 15, 83);
    ops_sb_add(&s,
        "  v_mov_b32_e32 v12, 0\n"
        "  s_and_saveexec_b64 s[66:67], s[60:61]\n"
        "  global_store_dword v12, v15, s[86:87]\n"
        "  s_mov_b64 exec, s[66:67]\n"
        "  ; d_pred = -beta_u * d_delta = -dv\n"
        "  v_xor_b32_e32 v16, 0x80000000, v14\n"
        "  ; Unapply S_before = S - k_u * delta_u, compute dk_u[i], update dS += k_u * d_pred\n"
        "  s_mov_b32 s62, 0\n"
        ".Ldk_lp:\n  s_cmp_lt_u32 s62, s34\n  s_cbranch_scc0 .Ldk_dn\n"
        "  s_lshl_b32 s64, s62, 2\n  s_load_dword s78, s[72:73], s64\n"
        "  s_lshl_b32 s65, s62, 8\n  v_add_u32_e32 v2, s65, v1\n"
        "  s_add_u32 s82, s65, 32768\n  v_add_u32_e32 v10, s82, v1\n"
        "  ds_read_b32 v3, v2\n"   /* S_after_u */
        "  ds_read_b32 v4, v10\n"  /* dS_after_u */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; S_before = S_after_u - k_u[i] * delta_u\n"
        "  v_mov_b32_e32 v17, s78\n"
        "  v_xor_b32_e32 v18, 0x80000000, v17\n" /* -k_u[i] */
        "  v_fma_f32 v3, v18, v6, v3\n"
        "  ds_write_b32 v2, v3\n"
        "  ; dk_u[i] = sum_lane(dS * delta_u + S_before * d_pred)\n"
        "  v_mul_f32_e32 v11, v4, v6\n"
        "  v_fma_f32 v11, v3, v16, v11\n");
    ops_emit_wave64_sum_f32(&s, 11, 83);
    ops_sb_add(&s,
        "  v_mov_b32_e32 v12, s64\n"
        "  s_and_saveexec_b64 s[66:67], s[60:61]\n"
        "  global_store_dword v12, v11, s[80:81]\n"
        "  s_mov_b64 exec, s[66:67]\n"
        "  ; dS_before = dS_after + k_u[i] * d_pred\n"
        "  v_fma_f32 v4, v17, v16, v4\n"
        "  ds_write_b32 v10, v4\n  s_waitcnt lgkmcnt(0)\n"
        "  s_add_u32 s62, s62, 1\n  s_branch .Ldk_lp\n"
        ".Ldk_dn:\n  s_waitcnt vmcnt(0)\n"
        "  s_sub_u32 s69, s69, 1\n  s_branch .Lbu_lp\n"
        ".Lbu_dn:\n"
        "  ; 3. Adjoint of S_after_decay = exp(g[t]) * S_pre\n"
        "  ; Load g[t] -> decay in v19; dg[t] = sum_{i,lane} dS[i,lane] * S_after_decay[i,lane]\n"
        "  s_lshl_b32 s64, s68, 2\n"
        "  s_load_dword s78, s[10:11], s64\n  s_waitcnt lgkmcnt(0)\n"
        "  v_mov_b32_e32 v19, s78\n"
        "  v_max_f32_e32 v19, 0xc2a00000, v19\n"
        "  v_min_f32_e32 v19, 0, v19\n"
        "  v_mul_f32_e32 v19, 0x3fb8aa3b, v19\n"
        "  v_exp_f32_e32 v19, v19\n  s_nop 0\n"
        "  v_mov_b32_e32 v20, 0\n  s_mov_b32 s62, 0\n"
        ".Ldg_lp:\n  s_cmp_lt_u32 s62, s34\n  s_cbranch_scc0 .Ldg_dn\n"
        "  s_lshl_b32 s65, s62, 8\n  v_add_u32_e32 v2, s65, v1\n"
        "  s_add_u32 s82, s65, 32768\n  v_add_u32_e32 v10, s82, v1\n"
        "  ds_read_b32 v3, v2\n"   /* S_after_decay[i, lane] */
        "  ds_read_b32 v4, v10\n"  /* dS[i, lane] */
        "  s_waitcnt lgkmcnt(0)\n"
        "  v_fma_f32 v20, v4, v3, v20\n"
        "  v_mul_f32_e32 v4, v4, v19\n" /* dS *= exp(g[t]) */
        "  ds_write_b32 v10, v4\n  s_waitcnt lgkmcnt(0)\n"
        "  s_add_u32 s62, s62, 1\n  s_branch .Ldg_lp\n"
        ".Ldg_dn:\n"
        "  v_mov_b32_e32 v8, 0\n"
        "  s_mov_b64 vcc, s[58:59]\n"
        "  v_cndmask_b32_e32 v20, v8, v20, vcc\n");
    ops_emit_wave64_sum_f32(&s, 20, 83);
    ops_sb_add(&s,
        "  v_mov_b32_e32 v12, s64\n"
        "  s_and_saveexec_b64 s[66:67], s[60:61]\n"
        "  global_store_dword v12, v20, s[26:27]\n" /* dg[t] */
        "  s_mov_b64 exec, s[66:67]\n  s_waitcnt vmcnt(0)\n"
        "  s_sub_u32 s68, s68, 1\n  s_branch .Lbt_lp\n"
        ".Lbt_dn:\n"
        "  ; Optionally write d_init_state[0..d_k-1, lane]\n"
        "  s_and_b32 s63, s36, 2\n  s_cmp_eq_u32 s63, 0\n  s_cbranch_scc1 .Lb_end\n"
        "  s_mov_b32 s62, 0\n"
        ".Lbf_lp:\n  s_cmp_lt_u32 s62, s34\n  s_cbranch_scc0 .Lb_end\n"
        "  s_lshl_b32 s65, s62, 8\n  s_add_u32 s82, s65, 32768\n"
        "  v_add_u32_e32 v10, s82, v1\n"
        "  ds_read_b32 v4, v10\n  s_waitcnt lgkmcnt(0)\n"
        "  s_and_saveexec_b64 s[66:67], s[58:59]\n"
        "  global_store_dword v1, v4, s[30:31]\n"
        "  s_mov_b64 exec, s[66:67]\n"
        "  s_add_u32 s30, s30, s41\n  s_addc_u32 s31, s31, 0\n"
        "  s_add_u32 s62, s62, 1\n  s_branch .Lbf_lp\n"
        ".Lb_end:\n  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- Module Lookup & Public Entry Points ------------------------------- */

const char *ops_v3_advanced_kernel_src(enum kiln_ops_kid kid, char **owned_out) {
    *owned_out = NULL;
    switch (kid) {
    case OPS_KID_V3_GSPO_SEQ_LOSS:    *owned_out = gen_v3_gspo_seq_loss(); return *owned_out;
    case OPS_KID_V3_TILED_VOCAB_BWD:  *owned_out = gen_v3_tiled_vocab_bwd(); return *owned_out;
    case OPS_KID_V3_HESSIAN_ACCUM:    *owned_out = gen_v3_hessian_accum(); return *owned_out;
    case OPS_KID_V3_GSQ_CODEBOOK_FWD: *owned_out = gen_v3_gsq_codebook_fwd(); return *owned_out;
    case OPS_KID_V3_GSQ_CODEBOOK_BWD: *owned_out = gen_v3_gsq_codebook_bwd(); return *owned_out;
    case OPS_KID_V3_REPACK_MXFP4:     *owned_out = gen_v3_repack_mxfp4(); return *owned_out;
    case OPS_KID_V3_MXFP4_MOE_GEMM:   *owned_out = gen_v3_mxfp4_moe_gemm(); return *owned_out;
    case OPS_KID_V3_SMOOTH_UP_DOWN:   *owned_out = gen_v3_smooth_up_down(); return *owned_out;
    case OPS_KID_V3_LDLQ_COL_UPDATE:  *owned_out = gen_v3_ldlq_col_update(); return *owned_out;
    case OPS_KID_V3_RSPO_ICEPOP_MASK: *owned_out = gen_v3_rspo_icepop_mask(); return *owned_out;
    case OPS_KID_V3_SIMKO_TOPK_GRAD:  *owned_out = gen_v3_simko_topk_grad(); return *owned_out;
    case OPS_KID_V3_GDN_HH_FWD:       *owned_out = gen_v3_gdn_hh_fwd(); return *owned_out;
    case OPS_KID_V3_GDN_HH_BWD:       *owned_out = gen_v3_gdn_hh_bwd(); return *owned_out;
    default: return NULL;
    }
}

int kiln_ops_gspo_seq_loss(kiln_ops_ctx *ctx, const struct kiln_ops_gspo_desc *d) {
    if (!ctx || !d || !d->log_pi || !d->old_logp || !d->advantages || !d->targets ||
        !d->seq_offsets || !d->out_loss || !d->out_dlogp || !d->out_seq_ratios ||
        !d->num_seqs || !d->num_tokens)
        return -EINVAL;
    uint32_t flags = 0u;
    if (d->ref_logp && (d->kl_weights || d->default_kl_beta > 0.0f)) flags |= 1u;
    if (d->kl_weights) flags |= 2u;
    struct ka_v3_gspo ka = {
        .log_pi_va = kiln_gpu_buffer_address(d->log_pi),
        .old_logp_va = kiln_gpu_buffer_address(d->old_logp),
        .ref_logp_va = d->ref_logp ? kiln_gpu_buffer_address(d->ref_logp) : 0ULL,
        .adv_va = kiln_gpu_buffer_address(d->advantages),
        .kl_w_va = d->kl_weights ? kiln_gpu_buffer_address(d->kl_weights) : 0ULL,
        .targets_va = kiln_gpu_buffer_address(d->targets),
        .seq_off_va = kiln_gpu_buffer_address(d->seq_offsets),
        .out_loss_va = kiln_gpu_buffer_address(d->out_loss),
        .out_dlogp_va = kiln_gpu_buffer_address(d->out_dlogp),
        .out_seq_ratio_va = kiln_gpu_buffer_address(d->out_seq_ratios),
        .num_seqs = d->num_seqs,
        .num_tokens = d->num_tokens,
        .mode = (uint32_t)d->mode,
        .flags = flags,
        .eps_low = d->eps_low,
        .eps_high = d->eps_high,
        .default_kl_beta = d->default_kl_beta,
        .inv_scale = (d->inv_scale == 0.0f) ? (1.0f / (float)d->num_tokens) : d->inv_scale,
    };
    return ops_launch(ctx, OPS_KID_V3_GSPO_SEQ_LOSS, 64u, 1u, 1u,
                      d->num_seqs, 1u, 1u, &ka, 1);
}

int kiln_ops_tiled_vocab_dhidden(kiln_ops_ctx *ctx,
                                   const struct kiln_ops_tiled_vocab_bwd_desc *d) {
    if (!ctx || !d || !d->hidden || !d->lm_head || !d->targets || !d->lse ||
        !d->d_logp || !d->d_hidden || !d->num_tokens || !d->hidden_dim || !d->vocab_size)
        return -EINVAL;
    struct ka_v3_tiled_bwd ka = {
        .hidden_va = kiln_gpu_buffer_address(d->hidden),
        .lm_head_va = kiln_gpu_buffer_address(d->lm_head),
        .targets_va = kiln_gpu_buffer_address(d->targets),
        .lse_va = kiln_gpu_buffer_address(d->lse),
        .dlogp_va = kiln_gpu_buffer_address(d->d_logp),
        .dhidden_va = kiln_gpu_buffer_address(d->d_hidden),
        .num_tokens = d->num_tokens,
        .hidden_dim = d->hidden_dim,
        .vocab_size = d->vocab_size,
        .is_bf16 = (d->dtype == KILN_DTYPE_BF16) ? 1u : 0u,
    };
    return ops_launch(ctx, OPS_KID_V3_TILED_VOCAB_BWD, 64u, 1u, 1u,
                      d->num_tokens, 1u, 1u, &ka, 1);
}

int kiln_ops_hessian_accum(kiln_ops_ctx *ctx,
                             const kiln_gpu_buffer *x_sorted_f32,
                             const kiln_gpu_buffer *expert_offsets_u32,
                             kiln_gpu_buffer *out_h_f32,
                             uint32_t num_experts, uint32_t dim, float damp) {
    if (!ctx || !x_sorted_f32 || !expert_offsets_u32 || !out_h_f32 || !num_experts || !dim)
        return -EINVAL;
    struct ka_v3_hessian ka = {
        .x_va = kiln_gpu_buffer_address(x_sorted_f32),
        .off_va = kiln_gpu_buffer_address(expert_offsets_u32),
        .out_h_va = kiln_gpu_buffer_address(out_h_f32),
        .num_experts = num_experts,
        .dim = dim,
        .damp = damp,
        .pad = 0u,
    };
    return ops_launch(ctx, OPS_KID_V3_HESSIAN_ACCUM, 64u, 1u, 1u,
                      (dim + 63u) / 64u, dim, num_experts, &ka, 1);
}

static uint64_t splitmix64_mix_host(uint64_t z) {
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

int kiln_ops_gsq_codebook_fwd(kiln_ops_ctx *ctx,
                                const kiln_gpu_buffer *logits_f32,
                                const kiln_gpu_buffer *cand_vals_f32,
                                const kiln_gpu_buffer *scales_f32,
                                kiln_gpu_buffer *out_probs_f32,
                                kiln_gpu_buffer *out_wq_f32,
                                uint32_t n_groups, uint32_t top_k,
                                uint32_t vec_dim, uint32_t groups_per_sb,
                                float tau, float noise_scale,
                                uint32_t seed, uint32_t step) {
    if (!ctx || !logits_f32 || !cand_vals_f32 || !scales_f32 || !out_probs_f32 ||
        !out_wq_f32 || !n_groups || !top_k || !vec_dim || !groups_per_sb || tau <= 0.0f)
        return -EINVAL;
    uint64_t km = splitmix64_mix_host(((uint64_t)seed << 32) ^ (uint64_t)step ^ 0x9e3779b97f4a7c15ULL);
    struct ka_v3_gsq_cb ka = {
        .a_va = kiln_gpu_buffer_address(logits_f32),
        .b_va = kiln_gpu_buffer_address(cand_vals_f32),
        .c_va = kiln_gpu_buffer_address(scales_f32),
        .d_va = kiln_gpu_buffer_address(out_probs_f32),
        .e_va = kiln_gpu_buffer_address(out_wq_f32),
        .f_va = 0ULL,
        .n_groups = n_groups,
        .top_k = top_k,
        .vec_dim = vec_dim,
        .groups_per_sb = groups_per_sb,
        .inv_tau = 1.0f / tau,
        .noise_scale = noise_scale,
        .k_lo = (uint32_t)(km & 0xffffffffu),
        .k_hi = (uint32_t)(km >> 32),
    };
    return ops_launch(ctx, OPS_KID_V3_GSQ_CODEBOOK_FWD, 64u, 1u, 1u,
                      (n_groups + 63u) / 64u, 1u, 1u, &ka, 1);
}

int kiln_ops_gsq_codebook_bwd(kiln_ops_ctx *ctx,
                                const kiln_gpu_buffer *dw_f32,
                                const kiln_gpu_buffer *probs_f32,
                                const kiln_gpu_buffer *cand_vals_f32,
                                const kiln_gpu_buffer *scales_f32,
                                kiln_gpu_buffer *out_dlogits_f32,
                                kiln_gpu_buffer *out_dscale_grp_f32,
                                uint32_t n_groups, uint32_t top_k,
                                uint32_t vec_dim, uint32_t groups_per_sb,
                                float tau) {
    if (!ctx || !dw_f32 || !probs_f32 || !cand_vals_f32 || !scales_f32 ||
        !out_dlogits_f32 || !out_dscale_grp_f32 || !n_groups || !top_k ||
        !vec_dim || !groups_per_sb || tau <= 0.0f)
        return -EINVAL;
    struct ka_v3_gsq_cb ka = {
        .a_va = kiln_gpu_buffer_address(dw_f32),
        .b_va = kiln_gpu_buffer_address(probs_f32),
        .c_va = kiln_gpu_buffer_address(cand_vals_f32),
        .d_va = kiln_gpu_buffer_address(scales_f32),
        .e_va = kiln_gpu_buffer_address(out_dlogits_f32),
        .f_va = kiln_gpu_buffer_address(out_dscale_grp_f32),
        .n_groups = n_groups,
        .top_k = top_k,
        .vec_dim = vec_dim,
        .groups_per_sb = groups_per_sb,
        .inv_tau = 1.0f / tau,
        .noise_scale = 0.0f,
        .k_lo = 0u,
        .k_hi = 0u,
    };
    return ops_launch(ctx, OPS_KID_V3_GSQ_CODEBOOK_BWD, 64u, 1u, 1u,
                      (n_groups + 63u) / 64u, 1u, 1u, &ka, 1);
}

int kiln_ops_repack_to_mxfp4(kiln_ops_ctx *ctx,
                               const kiln_gpu_buffer *w_src,
                               enum kiln_ops_dtype src_dtype,
                               kiln_gpu_buffer *out_q_u8,
                               kiln_gpu_buffer *out_scales_u8,
                               uint32_t rows, uint32_t cols) {
    if (!ctx || !w_src || !out_q_u8 || !out_scales_u8 || !rows || !cols || (cols & 31u))
        return -EINVAL;
    uint32_t total_blocks = rows * (cols / 32u);
    struct ka_v3_repack_mxfp4 ka = {
        .src_va = kiln_gpu_buffer_address(w_src),
        .q_va = kiln_gpu_buffer_address(out_q_u8),
        .s_va = kiln_gpu_buffer_address(out_scales_u8),
        .total_blocks = total_blocks,
        .is_bf16 = (src_dtype == KILN_DTYPE_BF16) ? 1u : 0u,
    };
    return ops_launch(ctx, OPS_KID_V3_REPACK_MXFP4, 64u, 1u, 1u,
                      (total_blocks + 63u) / 64u, 1u, 1u, &ka, 1);
}

int kiln_ops_mxfp4_moe_gemm(kiln_ops_ctx *ctx,
                              const kiln_gpu_buffer *x_sorted_f32,
                              const kiln_gpu_buffer *w_q_u8,
                              const kiln_gpu_buffer *w_scales_u8,
                              const kiln_gpu_buffer *expert_offsets_u32,
                              kiln_gpu_buffer *y_out_f32,
                              uint32_t num_experts, uint32_t n_out, uint32_t k_in) {
    if (!ctx || !x_sorted_f32 || !w_q_u8 || !w_scales_u8 || !expert_offsets_u32 ||
        !y_out_f32 || !num_experts || !n_out || !k_in || (k_in & 31u))
        return -EINVAL;
    struct ka_v3_mxfp4_moe ka = {
        .x_va = kiln_gpu_buffer_address(x_sorted_f32),
        .wq_va = kiln_gpu_buffer_address(w_q_u8),
        .ws_va = kiln_gpu_buffer_address(w_scales_u8),
        .off_va = kiln_gpu_buffer_address(expert_offsets_u32),
        .y_va = kiln_gpu_buffer_address(y_out_f32),
        .num_experts = num_experts,
        .n_out = n_out,
        .k_in = k_in,
        .pad = 0u,
    };
    if (kiln_gpu_vendor(ctx->gpu) == KILN_GPU_VENDOR_NVIDIA &&
        (n_out % 64u == 0u) && (k_in % 64u == 0u)) {
        return ops_launch_nv_fast(ctx, NV_FAST_MOE_MXFP4_MMA, 256u, 1u, 1u,
                                  n_out / 64u, num_experts, 1u, &ka, 1);
    }
    return ops_launch(ctx, OPS_KID_V3_MXFP4_MOE_GEMM, 64u, 1u, 1u,
                      (n_out + 63u) / 64u, num_experts, 1u, &ka, 1);
}

int kiln_ops_mxfp4_moe_gemm_bf16(kiln_ops_ctx *ctx,
                                 const kiln_gpu_buffer *x_sorted_bf16,
                                 const kiln_gpu_buffer *w_q_u8,
                                 const kiln_gpu_buffer *w_scales_u8,
                                 const kiln_gpu_buffer *expert_offsets_u32,
                                 kiln_gpu_buffer *y_out_bf16,
                                 uint32_t num_experts, uint32_t n_out, uint32_t k_in) {
    if (!ctx || !x_sorted_bf16 || !w_q_u8 || !w_scales_u8 || !expert_offsets_u32 ||
        !y_out_bf16 || !num_experts || !n_out || !k_in || (k_in & 31u))
        return -EINVAL;
    if (kiln_gpu_vendor(ctx->gpu) != KILN_GPU_VENDOR_NVIDIA ||
        (n_out % 64u) != 0u || (k_in % 64u) != 0u)
        return -ENOTSUP;

    struct ka_v3_mxfp4_moe ka = {
        .x_va = kiln_gpu_buffer_address(x_sorted_bf16),
        .wq_va = kiln_gpu_buffer_address(w_q_u8),
        .ws_va = kiln_gpu_buffer_address(w_scales_u8),
        .off_va = kiln_gpu_buffer_address(expert_offsets_u32),
        .y_va = kiln_gpu_buffer_address(y_out_bf16),
        .num_experts = num_experts,
        .n_out = n_out,
        .k_in = k_in,
        .pad = 0u,
    };
    return ops_launch_nv_fast(ctx, NV_FAST_MOE_MXFP4_BF16_MMA, 256u, 1u, 1u,
                              n_out / 64u, num_experts, 1u, &ka, 1);
}

int kiln_ops_smooth_up_down(kiln_ops_ctx *ctx,
                              kiln_gpu_buffer *w_up_f32,
                              kiln_gpu_buffer *w_down_f32,
                              const kiln_gpu_buffer *smooth_f32,
                              uint32_t hidden_dim, uint32_t inter_dim) {
    if (!ctx || !w_up_f32 || !w_down_f32 || !smooth_f32 || !hidden_dim || !inter_dim)
        return -EINVAL;
    struct ka_v3_smooth ka = {
        .w_up_va = kiln_gpu_buffer_address(w_up_f32),
        .w_down_va = kiln_gpu_buffer_address(w_down_f32),
        .smooth_va = kiln_gpu_buffer_address(smooth_f32),
        .hidden_dim = hidden_dim,
        .inter_dim = inter_dim,
    };
    return ops_launch(ctx, OPS_KID_V3_SMOOTH_UP_DOWN, 64u, 1u, 1u,
                      (hidden_dim + 63u) / 64u, inter_dim, 1u, &ka, 1);
}

int kiln_ops_ldlq_col_update(kiln_ops_ctx *ctx,
                               kiln_gpu_buffer *w_f32,
                               const kiln_gpu_buffer *err_col_f32,
                               const kiln_gpu_buffer *l_inv_row_f32,
                               uint32_t rows, uint32_t cols, uint32_t col_j) {
    if (!ctx || !w_f32 || !err_col_f32 || !l_inv_row_f32 || !rows || !cols)
        return -EINVAL;
    if (col_j + 1u >= cols) return 0;
    uint32_t rem = cols - (col_j + 1u);
    struct ka_v3_ldlq ka = {
        .w_va = kiln_gpu_buffer_address(w_f32),
        .err_va = kiln_gpu_buffer_address(err_col_f32),
        .linv_va = kiln_gpu_buffer_address(l_inv_row_f32),
        .rows = rows,
        .cols = cols,
        .col_j = col_j,
        .pad = 0u,
    };
    return ops_launch(ctx, OPS_KID_V3_LDLQ_COL_UPDATE, 64u, 1u, 1u,
                      (rem + 63u) / 64u, rows, 1u, &ka, 1);
}

int kiln_ops_rspo_icepop_mask(kiln_ops_ctx *ctx,
                                const kiln_gpu_buffer *log_pi_f32,
                                const kiln_gpu_buffer *old_logp_f32,
                                const kiln_gpu_buffer *rs_ratio_f32,
                                kiln_gpu_buffer *out_weight_f32,
                                kiln_gpu_buffer *out_keep_u32,
                                uint32_t num_tokens,
                                float icepop_lo, float icepop_hi,
                                float kpop_kl_max, float rspo_floor,
                                float clip_lo, float clip_hi) {
    if (!ctx || !log_pi_f32 || !old_logp_f32 || !rs_ratio_f32 ||
        !out_weight_f32 || !out_keep_u32 || !num_tokens)
        return -EINVAL;
    struct ka_v3_rspo_icepop ka = {
        .log_pi_va = kiln_gpu_buffer_address(log_pi_f32),
        .old_lp_va = kiln_gpu_buffer_address(old_logp_f32),
        .rs_ratio_va = kiln_gpu_buffer_address(rs_ratio_f32),
        .out_w_va = kiln_gpu_buffer_address(out_weight_f32),
        .out_keep_va = kiln_gpu_buffer_address(out_keep_u32),
        .num_tokens = num_tokens,
        .icepop_lo = icepop_lo,
        .icepop_hi = icepop_hi,
        .kpop_kl_max = kpop_kl_max,
        .rspo_floor = rspo_floor,
        .clip_lo = clip_lo,
        .clip_hi = clip_hi,
        .pad = 0u,
    };
    return ops_launch(ctx, OPS_KID_V3_RSPO_ICEPOP_MASK, 64u, 1u, 1u,
                      (num_tokens + 63u) / 64u, 1u, 1u, &ka, 1);
}

int kiln_ops_simko_topk_grad(kiln_ops_ctx *ctx,
                               const kiln_gpu_buffer *topk_probs_f32,
                               const kiln_gpu_buffer *entropy_f32,
                               const kiln_gpu_buffer *adv_f32,
                               kiln_gpu_buffer *out_dlogits_f32,
                               uint32_t num_tokens, uint32_t top_k,
                               float entropy_thr, float neg_top1_mult,
                               float scale) {
    if (!ctx || !topk_probs_f32 || !entropy_f32 || !adv_f32 || !out_dlogits_f32 ||
        !num_tokens || !top_k)
        return -EINVAL;
    struct ka_v3_simko ka = {
        .probs_va = kiln_gpu_buffer_address(topk_probs_f32),
        .ent_va = kiln_gpu_buffer_address(entropy_f32),
        .adv_va = kiln_gpu_buffer_address(adv_f32),
        .out_g_va = kiln_gpu_buffer_address(out_dlogits_f32),
        .num_tokens = num_tokens,
        .top_k = top_k,
        .ent_thr = entropy_thr,
        .neg_top1_mult = neg_top1_mult,
        .scale = scale,
        .pad = 0u,
    };
    return ops_launch(ctx, OPS_KID_V3_SIMKO_TOPK_GRAD, 64u, 1u, 1u,
                      (num_tokens + 63u) / 64u, 1u, 1u, &ka, 1);
}

int kiln_ops_gdn_householder_fwd(kiln_ops_ctx *ctx,
                                   const struct kiln_ops_gdn_hh_fwd_desc *d) {
    if (!ctx || !d || !d->q || !d->k || !d->v || !d->g || !d->beta || !d->out ||
        !d->batch_heads || !d->seq_len || d->seq_len > (1u << 29) ||
        d->householder_r == 0u || d->householder_r > 4u ||
        d->d_k == 0u || d->d_k > 128u ||
        d->d_v == 0u || d->d_v > 64u)
        return -EINVAL;
    uint32_t flags = 0u;
    if (d->init_state)  flags |= 1u;
    if (d->final_state) flags |= 2u;
    if (d->s_hist)      flags |= 4u;
    struct ka_v3_gdn_hh_fwd ka = {
        .q_va     = kiln_gpu_buffer_address(d->q),
        .k_va     = kiln_gpu_buffer_address(d->k),
        .v_va     = kiln_gpu_buffer_address(d->v),
        .g_va     = kiln_gpu_buffer_address(d->g),
        .beta_va  = kiln_gpu_buffer_address(d->beta),
        .init_va  = d->init_state  ? kiln_gpu_buffer_address(d->init_state)  : 0ULL,
        .out_va   = kiln_gpu_buffer_address(d->out),
        .final_va = d->final_state ? kiln_gpu_buffer_address(d->final_state) : 0ULL,
        .shist_va = d->s_hist      ? kiln_gpu_buffer_address(d->s_hist)      : 0ULL,
        .seq_len  = d->seq_len,
        .r        = d->householder_r,
        .d_k      = d->d_k,
        .d_v      = d->d_v,
        .flags    = flags,
        .pad      = 0u,
    };
    return ops_launch(ctx, OPS_KID_V3_GDN_HH_FWD, 64u, 1u, 1u,
                      d->batch_heads, 1u, 1u, &ka, 1);
}

int kiln_ops_gdn_householder_bwd(kiln_ops_ctx *ctx,
                                   const struct kiln_ops_gdn_hh_bwd_desc *d) {
    if (!ctx || !d || !d->q || !d->k || !d->v || !d->g || !d->beta ||
        !d->s_hist || !d->dout || !d->dq || !d->dk || !d->dv || !d->dg || !d->dbeta ||
        !d->batch_heads || !d->seq_len || d->seq_len > (1u << 29) ||
        d->householder_r == 0u || d->householder_r > 4u ||
        d->d_k == 0u || d->d_k > 128u ||
        d->d_v == 0u || d->d_v > 64u)
        return -EINVAL;
    uint32_t flags = 0u;
    if (d->d_final_state) flags |= 1u;
    if (d->d_init_state)  flags |= 2u;
    struct ka_v3_gdn_hh_bwd ka = {
        .q_va      = kiln_gpu_buffer_address(d->q),
        .k_va      = kiln_gpu_buffer_address(d->k),
        .v_va      = kiln_gpu_buffer_address(d->v),
        .g_va      = kiln_gpu_buffer_address(d->g),
        .beta_va   = kiln_gpu_buffer_address(d->beta),
        .shist_va  = kiln_gpu_buffer_address(d->s_hist),
        .dout_va   = kiln_gpu_buffer_address(d->dout),
        .dfinal_va = d->d_final_state ? kiln_gpu_buffer_address(d->d_final_state) : 0ULL,
        .dq_va     = kiln_gpu_buffer_address(d->dq),
        .dk_va     = kiln_gpu_buffer_address(d->dk),
        .dv_va     = kiln_gpu_buffer_address(d->dv),
        .dg_va     = kiln_gpu_buffer_address(d->dg),
        .dbeta_va  = kiln_gpu_buffer_address(d->dbeta),
        .dinit_va  = d->d_init_state  ? kiln_gpu_buffer_address(d->d_init_state)  : 0ULL,
        .seq_len   = d->seq_len,
        .r         = d->householder_r,
        .d_k       = d->d_k,
        .d_v       = d->d_v,
        .flags     = flags,
        .pad       = 0u,
    };
    return ops_launch(ctx, OPS_KID_V3_GDN_HH_BWD, 64u, 1u, 1u,
                      d->batch_heads, 1u, 1u, &ka, 1);
}
