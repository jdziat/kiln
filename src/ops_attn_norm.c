/* SPDX-License-Identifier: MIT */
/* libkiln_ops Module 3: FlashAttention Fwd+Bwd (GQA, causal, sliding-window,
 * document-ID block mask), RMSNorm Fwd+Bwd, RoPE Fwd+Bwd, SwiGLU Fwd+Bwd,
 * ReLU^2 Fwd+Bwd, and Mixture-of-Depths (MoD) Compact / Scatter-Add. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "ops_internal.h"

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ---- 1. FlashAttention Fwd + Bwd (GQA, Causal, Window, Doc-ID) --------- */
struct ka_flash_attn {
    uint64_t q_va;
    uint64_t k_va;
    uint64_t v_va;
    uint64_t doc_va;
    uint64_t o_va;
    uint64_t lse_va;
    uint64_t do_va;
    uint64_t dq_va;
    uint64_t dk_va;
    uint64_t dv_va;
    uint32_t batch;
    uint32_t heads_q;
    uint32_t heads_kv;
    uint32_t seq_len;
    uint32_t head_dim;
    uint32_t window_size;
    float sm_scale;
    uint32_t flags; /* bit0: bf16, bit1: causal, bit2: has_doc_ids */
};

/* Helper: load up to 2 elements per lane (lane l and l+64) from a row of length
 * D <= 128 at s[s_base:s_base+1] into (v_lo, v_hi). Handles F32 or BF16 (s_bf16). */
static void emit_load_row_d128(struct ops_sb *s, int s_base, int s_d, int s_bf16,
                               int v_lo, int v_hi, int v_off, int v_idx2,
                               const char *lbl) {
    ops_sb_add(s,
        "  v_mov_b32_e32 v%d, 0\n  v_mov_b32_e32 v%d, 0\n"
        "  v_add_u32_e32 v%d, 64, v0\n"
        "  s_cmp_eq_u32 s%d, 0\n  s_cbranch_scc0 .L%s_16\n"
        "  v_cmp_gt_u32_e32 vcc, s%d, v0\n  s_and_saveexec_b64 s[50:51], vcc\n"
        "  v_lshlrev_b32_e32 v%d, 2, v0\n  global_load_dword v%d, v%d, s[%d:%d]\n"
        "  s_mov_b64 exec, s[50:51]\n"
        "  v_cmp_gt_u32_e32 vcc, s%d, v%d\n  s_and_saveexec_b64 s[50:51], vcc\n"
        "  v_lshlrev_b32_e32 v%d, 2, v%d\n  global_load_dword v%d, v%d, s[%d:%d]\n"
        "  s_mov_b64 exec, s[50:51]\n  s_waitcnt vmcnt(0)\n  s_branch .L%s_dn\n"
        ".L%s_16:\n"
        "  v_cmp_gt_u32_e32 vcc, s%d, v0\n  s_and_saveexec_b64 s[50:51], vcc\n"
        "  v_lshlrev_b32_e32 v%d, 1, v0\n  global_load_ushort v%d, v%d, s[%d:%d]\n"
        "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v%d, 16, v%d\n"
        "  s_mov_b64 exec, s[50:51]\n"
        "  v_cmp_gt_u32_e32 vcc, s%d, v%d\n  s_and_saveexec_b64 s[50:51], vcc\n"
        "  v_lshlrev_b32_e32 v%d, 1, v%d\n  global_load_ushort v%d, v%d, s[%d:%d]\n"
        "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v%d, 16, v%d\n"
        "  s_mov_b64 exec, s[50:51]\n"
        ".L%s_dn:\n",
        v_lo, v_hi, v_idx2, s_bf16, lbl,
        s_d, v_off, v_lo, v_off, s_base, s_base + 1,
        s_d, v_idx2, v_off, v_idx2, v_hi, v_off, s_base, s_base + 1, lbl,
        lbl,
        s_d, v_off, v_lo, v_off, s_base, s_base + 1, v_lo, v_lo,
        s_d, v_idx2, v_off, v_idx2, v_hi, v_off, s_base, s_base + 1, v_hi, v_hi,
        lbl);
}

static void emit_store_row_d128_f32(struct ops_sb *s, int s_base, int s_d,
                                    int v_lo, int v_hi, int v_off, int v_idx2) {
    ops_sb_add(s,
        "  v_add_u32_e32 v%d, 64, v0\n"
        "  v_cmp_gt_u32_e32 vcc, s%d, v0\n  s_and_saveexec_b64 s[50:51], vcc\n"
        "  v_lshlrev_b32_e32 v%d, 2, v0\n  global_store_dword v%d, v%d, s[%d:%d]\n"
        "  s_mov_b64 exec, s[50:51]\n"
        "  v_cmp_gt_u32_e32 vcc, s%d, v%d\n  s_and_saveexec_b64 s[50:51], vcc\n"
        "  v_lshlrev_b32_e32 v%d, 2, v%d\n  global_store_dword v%d, v%d, s[%d:%d]\n"
        "  s_mov_b64 exec, s[50:51]\n  s_waitcnt vmcnt(0)\n",
        v_idx2, s_d, v_off, v_off, v_lo, s_base, s_base + 1,
        s_d, v_idx2, v_off, v_idx2, v_off, v_hi, s_base, s_base + 1);
}

static char *gen_flash_attn_fwd(void) {
    /* Grid = {S, Hq, B}, WG = {64, 1, 1}. Supports D <= 128, GQA, causal, window, doc_ids. */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_flash_attn_fwd\n"
        "  .wave64\n  .workgroup_id x y z\n"
        "  .vgprs 32\n  .sgprs 60\n  .kernarg_size 112\n  .max_workgroup_size 64\n"
        "  ; s2=qi, s3=hq, s4=b -> move wgid immediately before s_load overwrites s4!\n"
        "  s_mov_b32 s30, s2\n  s_mov_b32 s31, s3\n  s_mov_b32 s32, s4\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* Q=s[4:5], K=s[6:7] */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* V=s[8:9], doc=s[10:11] */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* O=s[12:13], LSE=s[14:15] */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x50\n" /* B=s16, Hq=s17, Hkv=s18, S=s19 */
        "  s_load_dwordx4 s[20:23], s[0:1], 0x60\n" /* D=s20, win=s21, sm_scale=s22, flags=s23 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_and_b32 s24, s23, 1\n" /* is_bf16 */
        "  s_cmp_eq_u32 s24, 0\n  s_cbranch_scc0 .Lstr16\n"
        "  s_lshl_b32 s25, s20, 2\n  s_branch .Lstr_ok\n"
        ".Lstr16:\n  s_lshl_b32 s25, s20, 1\n" /* row_bytes */
        ".Lstr_ok:\n"
        "  ; Compute hkv = (hq * Hkv) / Hq using exact loop-free quotient via scalar mul/sub\n"
        "  ; Since Hq is a multiple of Hkv (GQA ratio g = Hq / Hkv), compute g via simple loop\n"
        "  s_mov_b32 s33, 0\n  s_mov_b32 s34, s18\n" /* hkv=0, acc=Hkv */
        "  s_mul_i32 s35, s31, s18\n" /* hq * Hkv */
        ".Lhkv_lp:\n"
        "  s_cmp_ge_u32 s35, s17\n  s_cbranch_scc0 .Lhkv_dn\n"
        "  s_sub_u32 s35, s35, s17\n  s_add_u32 s33, s33, 1\n  s_branch .Lhkv_lp\n"
        ".Lhkv_dn:\n"
        "  ; Q/O row index = ((b * Hq + hq) * S + qi)\n"
        "  s_mul_i32 s36, s32, s17\n  s_add_u32 s36, s36, s31\n"
        "  s_mul_i32 s36, s36, s19\n  s_add_u32 s36, s36, s30\n"
        "  s_mul_i32 s37, s36, s25\n  s_mul_hi_u32 s38, s36, s25\n"
        "  s_add_u32 s4, s4, s37\n    s_addc_u32 s5, s5, s38\n"
        "  s_add_u32 s12, s12, s37\n  s_addc_u32 s13, s13, s38\n"
        "  ; K/V base for (b, hkv, 0) = (b * Hkv + hkv) * S * row_bytes\n"
        "  s_mul_i32 s39, s32, s18\n  s_add_u32 s39, s39, s33\n  s_mul_i32 s39, s39, s19\n"
        "  s_mul_i32 s37, s39, s25\n  s_mul_hi_u32 s38, s39, s25\n"
        "  s_add_u32 s6, s6, s37\n    s_addc_u32 s7, s7, s38\n"
        "  s_add_u32 s8, s8, s37\n    s_addc_u32 s9, s9, s38\n"
        "  ; Load q[qi] -> (v10, v11)\n");
    emit_load_row_d128(&s, 4, 20, 24, 10, 11, 2, 3, "fq");
    ops_sb_add(&s,
        "  ; Compute [k_start (s40), k_end (s41))\n"
        "  s_mov_b32 s40, 0\n  s_mov_b32 s41, s19\n"
        "  s_and_b32 s42, s23, 2\n  s_cmp_eq_u32 s42, 0\n  s_cbranch_scc1 .Lno_causal\n"
        "  s_add_u32 s41, s30, 1\n"
        ".Lno_causal:\n"
        "  s_cmp_eq_u32 s21, 0\n  s_cbranch_scc1 .Lno_win\n"
        "  s_cmp_ge_u32 s30, s21\n  s_cbranch_scc0 .Lno_win\n"
        "  s_sub_u32 s40, s30, s21\n  s_add_u32 s40, s40, 1\n"
        ".Lno_win:\n"
        "  ; Advance K, V to k_start\n"
        "  s_mul_i32 s37, s40, s25\n  s_mul_hi_u32 s38, s40, s25\n"
        "  s_add_u32 s6, s6, s37\n    s_addc_u32 s7, s7, s38\n"
        "  s_add_u32 s8, s8, s37\n    s_addc_u32 s9, s9, s38\n"
        "  ; If doc_ids (flags & 4), load q_doc = doc_ids[b*S + qi] into s44\n"
        "  s_mov_b32 s44, 0\n  s_mul_i32 s45, s32, s19\n"
        "  s_and_b32 s42, s23, 4\n  s_cmp_eq_u32 s42, 0\n  s_cbranch_scc1 .Lno_doc0\n"
        "  s_add_u32 s46, s45, s30\n  s_lshl_b32 s46, s46, 2\n"
        "  s_load_dword s44, s[10:11], s46\n  s_waitcnt lgkmcnt(0)\n"
        ".Lno_doc0:\n"
        "  v_mov_b32_e32 v12, 0\n  v_mov_b32_e32 v13, 0\n" /* o_lo, o_hi */
        "  v_mov_b32_e32 v14, 0xff7fffff\n" /* m = -FLT_MAX */
        "  v_mov_b32_e32 v15, 0\n"          /* sum_exp = 0 */
        "  s_mov_b32 s43, s40\n"            /* kj = k_start */
        ".Lkloop:\n"
        "  s_cmp_lt_u32 s43, s41\n  s_cbranch_scc0 .Lkdone\n"
        "  s_and_b32 s42, s23, 4\n  s_cmp_eq_u32 s42, 0\n  s_cbranch_scc1 .Ldoc_ok\n"
        "  s_add_u32 s46, s45, s43\n  s_lshl_b32 s46, s46, 2\n"
        "  s_load_dword s47, s[10:11], s46\n  s_waitcnt lgkmcnt(0)\n"
        "  s_cmp_eq_u32 s47, s44\n  s_cbranch_scc0 .Lknext\n"
        ".Ldoc_ok:\n");
    emit_load_row_d128(&s, 6, 20, 24, 16, 17, 2, 3, "fk");
    emit_load_row_d128(&s, 8, 20, 24, 18, 19, 2, 3, "fv");
    ops_sb_add(&s,
        "  v_mul_f32_e32 v20, v10, v16\n  v_fma_f32 v20, v11, v17, v20\n");
    ops_emit_wave64_sum_f32(&s, 20, 48);
    ops_sb_add(&s,
        "  v_mul_f32_e32 v20, s22, v20\n" /* score = dot(q,k) * sm_scale */
        "  v_max_f32_e32 v21, v14, v20\n" /* new_m */
        "  v_sub_f32_e32 v22, v14, v21\n  v_mul_f32_e32 v22, 0x3fb8aa3b, v22\n"
        "  v_exp_f32_e32 v22, v22\n  s_nop 0\n" /* alpha */
        "  v_sub_f32_e32 v23, v20, v21\n  v_mul_f32_e32 v23, 0x3fb8aa3b, v23\n"
        "  v_exp_f32_e32 v23, v23\n  s_nop 0\n" /* p */
        "  v_fma_f32 v15, v15, v22, v23\n"
        "  v_mul_f32_e32 v12, v12, v22\n  v_fma_f32 v12, v23, v18, v12\n"
        "  v_mul_f32_e32 v13, v13, v22\n  v_fma_f32 v13, v23, v19, v13\n"
        "  v_mov_b32_e32 v14, v21\n"
        ".Lknext:\n"
        "  s_add_u32 s6, s6, s25\n  s_addc_u32 s7, s7, 0\n"
        "  s_add_u32 s8, s8, s25\n  s_addc_u32 s9, s9, 0\n"
        "  s_add_u32 s43, s43, 1\n  s_branch .Lkloop\n"
        ".Lkdone:\n"
        "  v_rcp_f32_e32 v22, v15\n  v_log_f32_e32 v23, v15\n  s_nop 0\n"
        "  v_mul_f32_e32 v12, v12, v22\n  v_mul_f32_e32 v13, v13, v22\n"
        "  v_mov_b32_e32 v24, 0x3f317218\n  v_fma_f32 v14, v23, v24, v14\n" /* lse */
        "  ; Write LSE[b, hq, qi]\n"
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n  s_and_saveexec_b64 s[50:51], vcc\n"
        "  s_lshl_b32 s49, s36, 2\n  v_mov_b32_e32 v2, s49\n"
        "  global_store_dword v2, v14, s[14:15]\n"
        "  s_mov_b64 exec, s[50:51]\n"
        "  ; Store O (F32 or BF16)\n"
        "  s_cmp_eq_u32 s24, 0\n  s_cbranch_scc0 .Lso16\n");
    emit_store_row_d128_f32(&s, 12, 20, 12, 13, 2, 3);
    ops_sb_add(&s,
        "  s_endpgm\n"
        ".Lso16:\n"
        "  v_lshrrev_b32_e32 v25, 16, v12\n  v_and_b32_e32 v25, 1, v25\n"
        "  v_add_u32_e32 v25, 0x7fff, v25\n  v_add_u32_e32 v12, v12, v25\n"
        "  v_lshrrev_b32_e32 v12, 16, v12\n"
        "  v_lshrrev_b32_e32 v25, 16, v13\n  v_and_b32_e32 v25, 1, v25\n"
        "  v_add_u32_e32 v25, 0x7fff, v25\n  v_add_u32_e32 v13, v13, v25\n"
        "  v_lshrrev_b32_e32 v13, 16, v13\n"
        "  v_add_u32_e32 v3, 64, v0\n"
        "  v_cmp_gt_u32_e32 vcc, s20, v0\n  s_and_saveexec_b64 s[50:51], vcc\n"
        "  v_lshlrev_b32_e32 v2, 1, v0\n  global_store_short v2, v12, s[12:13]\n"
        "  s_mov_b64 exec, s[50:51]\n"
        "  v_cmp_gt_u32_e32 vcc, s20, v3\n  s_and_saveexec_b64 s[50:51], vcc\n"
        "  v_lshlrev_b32_e32 v2, 1, v3\n  global_store_short v2, v13, s[12:13]\n"
        "  s_mov_b64 exec, s[50:51]\n  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

static char *gen_flash_attn_bwd_d(void) {
    /* Standalone helper D_i = dot(dO_i, O_i), stored into do_va (unused when fused). */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_flash_attn_bwd_d\n"
        "  .wave64\n  .workgroup_id x y z\n"
        "  .vgprs 16\n  .sgprs 56\n  .kernarg_size 112\n  .max_workgroup_size 64\n"
        "  s_mov_b32 s30, s2\n  s_mov_b32 s31, s3\n  s_mov_b32 s32, s4\n"
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* O=s[12:13], LSE=s[14:15] */
        "  s_load_dwordx2 s[6:7], s[0:1], 0x30\n"   /* dO=s[6:7] */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x50\n" /* B, Hq, Hkv, S */
        "  s_load_dwordx4 s[20:23], s[0:1], 0x60\n" /* D, win, sm_scale, flags */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_and_b32 s24, s23, 1\n"
        "  s_cmp_eq_u32 s24, 0\n  s_cbranch_scc0 .Ls16\n"
        "  s_lshl_b32 s25, s20, 2\n  s_branch .Lsok\n"
        ".Ls16:\n  s_lshl_b32 s25, s20, 1\n"
        ".Lsok:\n"
        "  s_mul_i32 s36, s32, s17\n  s_add_u32 s36, s36, s31\n"
        "  s_mul_i32 s36, s36, s19\n  s_add_u32 s36, s36, s30\n"
        "  s_mul_i32 s37, s36, s25\n  s_mul_hi_u32 s38, s36, s25\n"
        "  s_add_u32 s12, s12, s37\n  s_addc_u32 s13, s13, s38\n"
        "  s_add_u32 s6, s6, s37\n    s_addc_u32 s7, s7, s38\n");
    emit_load_row_d128(&s, 12, 20, 24, 4, 5, 2, 3, "do1");
    emit_load_row_d128(&s, 6, 20, 24, 6, 7, 2, 3, "do2");
    ops_sb_add(&s, "  v_mul_f32_e32 v8, v4, v6\n  v_fma_f32 v8, v5, v7, v8\n");
    ops_emit_wave64_sum_f32(&s, 8, 48);
    ops_sb_add(&s, "  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

static char *gen_flash_attn_bwd_dq(void) {
    /* Grid = {S, Hq, B}, WG = {64, 1, 1}. Computes exact dQ with zero atomics. */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_flash_attn_bwd_dq\n"
        "  .wave64\n  .workgroup_id x y z\n"
        "  .vgprs 36\n  .sgprs 64\n  .kernarg_size 112\n  .max_workgroup_size 64\n"
        "  s_mov_b32 s30, s2\n  s_mov_b32 s31, s3\n  s_mov_b32 s32, s4\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* Q, K */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* V, doc */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* O, LSE */
        "  s_load_dwordx4 s[52:55], s[0:1], 0x30\n" /* dO=s[52:53], dQ=s[54:55] */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x50\n" /* B, Hq, Hkv, S */
        "  s_load_dwordx4 s[20:23], s[0:1], 0x60\n" /* D, win, sm_scale, flags */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_and_b32 s24, s23, 1\n"
        "  s_cmp_eq_u32 s24, 0\n  s_cbranch_scc0 .Lstr16\n"
        "  s_lshl_b32 s25, s20, 2\n  s_branch .Lstr_ok\n"
        ".Lstr16:\n  s_lshl_b32 s25, s20, 1\n"
        ".Lstr_ok:\n"
        "  s_lshl_b32 s26, s20, 2\n" /* F32 stride for dQ */
        "  s_mov_b32 s33, 0\n  s_mul_i32 s35, s31, s18\n"
        ".Lhkv_lp:\n"
        "  s_cmp_ge_u32 s35, s17\n  s_cbranch_scc0 .Lhkv_dn\n"
        "  s_sub_u32 s35, s35, s17\n  s_add_u32 s33, s33, 1\n  s_branch .Lhkv_lp\n"
        ".Lhkv_dn:\n"
        "  s_mul_i32 s36, s32, s17\n  s_add_u32 s36, s36, s31\n"
        "  s_mul_i32 s36, s36, s19\n  s_add_u32 s36, s36, s30\n"
        "  s_mul_i32 s37, s36, s25\n  s_mul_hi_u32 s38, s36, s25\n"
        "  s_add_u32 s4, s4, s37\n    s_addc_u32 s5, s5, s38\n"
        "  s_add_u32 s12, s12, s37\n  s_addc_u32 s13, s13, s38\n"
        "  s_add_u32 s52, s52, s37\n  s_addc_u32 s53, s53, s38\n"
        "  s_mul_i32 s37, s36, s26\n  s_mul_hi_u32 s38, s36, s26\n"
        "  s_add_u32 s54, s54, s37\n  s_addc_u32 s55, s55, s38\n"
        "  s_lshl_b32 s37, s36, 2\n  s_load_dword s56, s[14:15], s37\n  s_waitcnt lgkmcnt(0)\n" /* lse_i */
        "  s_mul_i32 s39, s32, s18\n  s_add_u32 s39, s39, s33\n  s_mul_i32 s39, s39, s19\n"
        "  s_mul_i32 s37, s39, s25\n  s_mul_hi_u32 s38, s39, s25\n"
        "  s_add_u32 s6, s6, s37\n    s_addc_u32 s7, s7, s38\n"
        "  s_add_u32 s8, s8, s37\n    s_addc_u32 s9, s9, s38\n");
    emit_load_row_d128(&s, 4, 20, 24, 10, 11, 2, 3, "bq");   /* q_i */
    emit_load_row_d128(&s, 12, 20, 24, 12, 13, 2, 3, "bo");  /* o_i */
    emit_load_row_d128(&s, 52, 20, 24, 14, 15, 2, 3, "bdo"); /* do_i */
    ops_sb_add(&s, "  v_mul_f32_e32 v26, v12, v14\n  v_fma_f32 v26, v13, v15, v26\n");
    ops_emit_wave64_sum_f32(&s, 26, 48); /* v26 = D_i */
    ops_sb_add(&s,
        "  s_mov_b32 s40, 0\n  s_mov_b32 s41, s19\n"
        "  s_and_b32 s42, s23, 2\n  s_cmp_eq_u32 s42, 0\n  s_cbranch_scc1 .Lnc\n"
        "  s_add_u32 s41, s30, 1\n"
        ".Lnc:\n  s_cmp_eq_u32 s21, 0\n  s_cbranch_scc1 .Lnw\n"
        "  s_cmp_ge_u32 s30, s21\n  s_cbranch_scc0 .Lnw\n"
        "  s_sub_u32 s40, s30, s21\n  s_add_u32 s40, s40, 1\n"
        ".Lnw:\n"
        "  s_mul_i32 s37, s40, s25\n  s_mul_hi_u32 s38, s40, s25\n"
        "  s_add_u32 s6, s6, s37\n    s_addc_u32 s7, s7, s38\n"
        "  s_add_u32 s8, s8, s37\n    s_addc_u32 s9, s9, s38\n"
        "  s_mov_b32 s44, 0\n  s_mul_i32 s45, s32, s19\n"
        "  s_and_b32 s42, s23, 4\n  s_cmp_eq_u32 s42, 0\n  s_cbranch_scc1 .Lnd0\n"
        "  s_add_u32 s46, s45, s30\n  s_lshl_b32 s46, s46, 2\n"
        "  s_load_dword s44, s[10:11], s46\n  s_waitcnt lgkmcnt(0)\n"
        ".Lnd0:\n"
        "  v_mov_b32_e32 v28, 0\n  v_mov_b32_e32 v29, 0\n" /* dq_lo, dq_hi */
        "  s_mov_b32 s43, s40\n"
        ".Lkloop:\n"
        "  s_cmp_lt_u32 s43, s41\n  s_cbranch_scc0 .Lkdone\n"
        "  s_and_b32 s42, s23, 4\n  s_cmp_eq_u32 s42, 0\n  s_cbranch_scc1 .Ldok\n"
        "  s_add_u32 s46, s45, s43\n  s_lshl_b32 s46, s46, 2\n"
        "  s_load_dword s47, s[10:11], s46\n  s_waitcnt lgkmcnt(0)\n"
        "  s_cmp_eq_u32 s47, s44\n  s_cbranch_scc0 .Lkn\n"
        ".Ldok:\n");
    emit_load_row_d128(&s, 6, 20, 24, 16, 17, 2, 3, "bk");
    emit_load_row_d128(&s, 8, 20, 24, 18, 19, 2, 3, "bv");
    ops_sb_add(&s, "  v_mul_f32_e32 v20, v10, v16\n  v_fma_f32 v20, v11, v17, v20\n");
    ops_emit_wave64_sum_f32(&s, 20, 48);
    ops_sb_add(&s, "  v_mul_f32_e32 v21, v14, v18\n  v_fma_f32 v21, v15, v19, v21\n");
    ops_emit_wave64_sum_f32(&s, 21, 48); /* dp = dot(dO_i, V_j) */
    ops_sb_add(&s,
        "  v_mul_f32_e32 v20, s22, v20\n" /* score */
        "  v_subrev_f32_e32 v20, s56, v20\n" /* score - lse_i */
        "  v_mul_f32_e32 v20, 0x3fb8aa3b, v20\n  v_exp_f32_e32 v20, v20\n  s_nop 0\n" /* p */
        "  v_sub_f32_e32 v21, v21, v26\n" /* dp - D_i */
        "  v_mul_f32_e32 v20, v20, v21\n  v_mul_f32_e32 v20, s22, v20\n" /* ds */
        "  v_fma_f32 v28, v20, v16, v28\n  v_fma_f32 v29, v20, v17, v29\n"
        ".Lkn:\n"
        "  s_add_u32 s6, s6, s25\n  s_addc_u32 s7, s7, 0\n"
        "  s_add_u32 s8, s8, s25\n  s_addc_u32 s9, s9, 0\n"
        "  s_add_u32 s43, s43, 1\n  s_branch .Lkloop\n"
        ".Lkdone:\n");
    emit_store_row_d128_f32(&s, 54, 20, 28, 29, 2, 3);
    ops_sb_add(&s, "  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

static char *gen_flash_attn_bwd_dkv(void) {
    /* Grid = {S, Hkv, B}, WG = {64, 1, 1}. Owns one (b, hkv, kj), accumulates across
     * all GQA query heads hq in that group and all attending queries qi. ZERO atomics! */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_flash_attn_bwd_dkv\n"
        "  .wave64\n  .workgroup_id x y z\n"
        "  .vgprs 40\n  .sgprs 72\n  .kernarg_size 112\n  .max_workgroup_size 64\n"
        "  s_mov_b32 s30, s2\n  s_mov_b32 s31, s3\n  s_mov_b32 s32, s4\n" /* kj, hkv, b */
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* Q, K */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* V, doc */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* O, LSE */
        "  s_load_dwordx2 s[52:53], s[0:1], 0x30\n" /* dO */
        "  s_load_dwordx4 s[56:59], s[0:1], 0x40\n" /* dK=s[56:57], dV=s[58:59] */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x50\n" /* B, Hq, Hkv, S */
        "  s_load_dwordx4 s[20:23], s[0:1], 0x60\n" /* D, win, sm_scale, flags */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_and_b32 s24, s23, 1\n"
        "  s_cmp_eq_u32 s24, 0\n  s_cbranch_scc0 .Lstr16\n"
        "  s_lshl_b32 s25, s20, 2\n  s_branch .Lstr_ok\n"
        ".Lstr16:\n  s_lshl_b32 s25, s20, 1\n"
        ".Lstr_ok:\n"
        "  s_lshl_b32 s26, s20, 2\n" /* F32 stride for dK/dV */
        "  ; Load K_j -> (v10, v11), V_j -> (v12, v13)\n"
        "  s_mul_i32 s36, s32, s18\n  s_add_u32 s36, s36, s31\n"
        "  s_mul_i32 s36, s36, s19\n  s_add_u32 s36, s36, s30\n"
        "  s_mul_i32 s37, s36, s25\n  s_mul_hi_u32 s38, s36, s25\n"
        "  s_add_u32 s6, s6, s37\n    s_addc_u32 s7, s7, s38\n"
        "  s_add_u32 s8, s8, s37\n    s_addc_u32 s9, s9, s38\n"
        "  s_mul_i32 s37, s36, s26\n  s_mul_hi_u32 s38, s36, s26\n"
        "  s_add_u32 s56, s56, s37\n  s_addc_u32 s57, s57, s38\n"
        "  s_add_u32 s58, s58, s37\n  s_addc_u32 s59, s59, s38\n");
    emit_load_row_d128(&s, 6, 20, 24, 10, 11, 2, 3, "kvk");
    emit_load_row_d128(&s, 8, 20, 24, 12, 13, 2, 3, "kvv");
    ops_sb_add(&s,
        "  ; Attending query range [q_start (s40), q_end (s41))\n"
        "  s_mov_b32 s40, 0\n  s_mov_b32 s41, s19\n"
        "  s_and_b32 s42, s23, 2\n  s_cmp_eq_u32 s42, 0\n  s_cbranch_scc1 .Lnc\n"
        "  s_mov_b32 s40, s30\n" /* causal: qi >= kj */
        ".Lnc:\n  s_cmp_eq_u32 s21, 0\n  s_cbranch_scc1 .Lnw\n"
        "  s_add_u32 s42, s30, s21\n  s_min_u32 s41, s41, s42\n"
        ".Lnw:\n"
        "  s_mov_b32 s44, 0\n  s_mul_i32 s45, s32, s19\n"
        "  s_and_b32 s42, s23, 4\n  s_cmp_eq_u32 s42, 0\n  s_cbranch_scc1 .Lnd0\n"
        "  s_add_u32 s46, s45, s30\n  s_lshl_b32 s46, s46, 2\n"
        "  s_load_dword s44, s[10:11], s46\n  s_waitcnt lgkmcnt(0)\n"
        ".Lnd0:\n"
        "  ; GQA group: g = Hq / Hkv -> hq in [hkv*g .. (hkv+1)*g)\n"
        "  s_mov_b32 s60, 0\n  s_mov_b32 s61, s17\n"
        ".Lg_lp:\n  s_cmp_ge_u32 s61, s18\n  s_cbranch_scc0 .Lg_dn\n"
        "  s_sub_u32 s61, s61, s18\n  s_add_u32 s60, s60, 1\n  s_branch .Lg_lp\n"
        ".Lg_dn:\n"
        "  s_mul_i32 s62, s31, s60\n  s_add_u32 s63, s62, s60\n" /* [hq_start, hq_end) */
        "  v_mov_b32_e32 v28, 0\n  v_mov_b32_e32 v29, 0\n" /* dk */
        "  v_mov_b32_e32 v30, 0\n  v_mov_b32_e32 v31, 0\n" /* dv */
        ".Lhq_lp:\n"
        "  s_cmp_lt_u32 s62, s63\n  s_cbranch_scc0 .Lhq_dn\n"
        "  s_mov_b32 s43, s40\n" /* qi */
        ".Lqi_lp:\n"
        "  s_cmp_lt_u32 s43, s41\n  s_cbranch_scc0 .Lqi_dn\n"
        "  s_and_b32 s42, s23, 4\n  s_cmp_eq_u32 s42, 0\n  s_cbranch_scc1 .Ldok\n"
        "  s_add_u32 s46, s45, s43\n  s_lshl_b32 s46, s46, 2\n"
        "  s_load_dword s47, s[10:11], s46\n  s_waitcnt lgkmcnt(0)\n"
        "  s_cmp_eq_u32 s47, s44\n  s_cbranch_scc0 .Lqin\n"
        ".Ldok:\n"
        "  s_mul_i32 s36, s32, s17\n  s_add_u32 s36, s36, s62\n"
        "  s_mul_i32 s36, s36, s19\n  s_add_u32 s36, s36, s43\n"
        "  s_lshl_b32 s37, s36, 2\n  s_load_dword s64, s[14:15], s37\n  s_waitcnt lgkmcnt(0)\n" /* lse_i */
        "  s_mul_i32 s37, s36, s25\n  s_mul_hi_u32 s38, s36, s25\n"
        "  s_add_u32 s66, s4, s37\n   s_addc_u32 s67, s5, s38\n"   /* Q_i */
        "  s_add_u32 s68, s12, s37\n  s_addc_u32 s69, s13, s38\n"  /* O_i */
        "  s_add_u32 s70, s52, s37\n  s_addc_u32 s71, s53, s38\n");/* dO_i */
    emit_load_row_d128(&s, 66, 20, 24, 14, 15, 2, 3, "kvq");
    emit_load_row_d128(&s, 68, 20, 24, 16, 17, 2, 3, "kvo");
    emit_load_row_d128(&s, 70, 20, 24, 18, 19, 2, 3, "kvdo");
    ops_sb_add(&s, "  v_mul_f32_e32 v20, v14, v10\n  v_fma_f32 v20, v15, v11, v20\n");
    ops_emit_wave64_sum_f32(&s, 20, 48); /* dot(q_i, k_j) */
    ops_sb_add(&s, "  v_mul_f32_e32 v21, v18, v12\n  v_fma_f32 v21, v19, v13, v21\n");
    ops_emit_wave64_sum_f32(&s, 21, 48); /* dp = dot(dO_i, v_j) */
    ops_sb_add(&s, "  v_mul_f32_e32 v22, v18, v16\n  v_fma_f32 v22, v19, v17, v22\n");
    ops_emit_wave64_sum_f32(&s, 22, 48); /* D_i = dot(dO_i, O_i) */
    ops_sb_add(&s,
        "  v_mul_f32_e32 v20, s22, v20\n  v_subrev_f32_e32 v20, s64, v20\n"
        "  v_mul_f32_e32 v20, 0x3fb8aa3b, v20\n  v_exp_f32_e32 v20, v20\n  s_nop 0\n" /* p */
        "  v_fma_f32 v30, v20, v18, v30\n  v_fma_f32 v31, v20, v19, v31\n" /* dV += p * dO_i */
        "  v_sub_f32_e32 v21, v21, v22\n  v_mul_f32_e32 v20, v20, v21\n"
        "  v_mul_f32_e32 v20, s22, v20\n" /* ds */
        "  v_fma_f32 v28, v20, v14, v28\n  v_fma_f32 v29, v20, v15, v29\n" /* dK += ds * q_i */
        ".Lqin:\n  s_add_u32 s43, s43, 1\n  s_branch .Lqi_lp\n"
        ".Lqi_dn:\n  s_add_u32 s62, s62, 1\n  s_branch .Lhq_lp\n"
        ".Lhq_dn:\n");
    emit_store_row_d128_f32(&s, 56, 20, 28, 29, 2, 3);
    emit_store_row_d128_f32(&s, 58, 20, 30, 31, 2, 3);
    ops_sb_add(&s, "  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 2. RMSNorm Fwd + Bwd (arbitrary rows, cols, F32 or BF16) ---------- */
struct ka_rmsnorm_fwd {
    uint64_t x_va, w_va, y_va, rstd_va;
    uint32_t rows, cols;
    float eps;
    uint32_t is_bf16;
};

static char *gen_rmsnorm_fwd(void) {
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_rmsnorm_fwd\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 16\n  .sgprs 32\n  .kernarg_size 48\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* x, w */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* y, rstd */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* rows=s12, cols=s13, eps=s14, bf16=s15 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_cmp_eq_u32 s15, 0\n  s_cbranch_scc0 .Ls16\n"
        "  s_lshl_b32 s16, s13, 2\n  s_branch .Lsok\n"
        ".Ls16:\n  s_lshl_b32 s16, s13, 1\n"
        ".Lsok:\n"
        "  s_mul_i32 s18, s2, s16\n  s_mul_hi_u32 s19, s2, s16\n"
        "  s_add_u32 s4, s4, s18\n   s_addc_u32 s5, s5, s19\n"
        "  s_add_u32 s8, s8, s18\n   s_addc_u32 s9, s9, s19\n"
        "  v_mov_b32_e32 v1, 0\n  v_mov_b32_e32 v2, v0\n"
        ".Lss_lp:\n"
        "  v_cmp_gt_u32_e32 vcc, s13, v2\n  s_and_saveexec_b64 s[20:21], vcc\n"
        "  s_cbranch_execz .Lss_dn\n"
        "  s_cmp_eq_u32 s15, 0\n  s_cbranch_scc0 .Lx16\n"
        "  v_lshlrev_b32_e32 v3, 2, v2\n  global_load_dword v4, v3, s[4:5]\n"
        "  s_waitcnt vmcnt(0)\n  s_branch .Lxsq\n"
        ".Lx16:\n"
        "  v_lshlrev_b32_e32 v3, 1, v2\n  global_load_ushort v4, v3, s[4:5]\n"
        "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v4, 16, v4\n"
        ".Lxsq:\n"
        "  v_fma_f32 v1, v4, v4, v1\n"
        "  s_mov_b64 exec, s[20:21]\n  v_add_u32_e32 v2, 64, v2\n  s_branch .Lss_lp\n"
        ".Lss_dn:\n  s_mov_b64 exec, s[20:21]\n");
    ops_emit_wave64_sum_f32(&s, 1, 22);
    ops_sb_add(&s,
        "  v_mov_b32_e32 v5, s13\n  v_cvt_f32_u32_e32 v5, v5\n"
        "  v_rcp_f32_e32 v5, v5\n  s_nop 0\n"
        "  v_mul_f32_e32 v1, v1, v5\n  v_add_f32_e32 v1, s14, v1\n"
        "  v_rsq_f32_e32 v1, v1\n  s_nop 0\n" /* rstd */
        "  ; Store rstd[row] if non-NULL\n"
        "  s_or_b32 s23, s10, s11\n  s_cmp_eq_u32 s23, 0\n  s_cbranch_scc1 .Lno_rstd\n"
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n  s_and_saveexec_b64 s[20:21], vcc\n"
        "  s_lshl_b32 s24, s2, 2\n  v_mov_b32_e32 v6, s24\n"
        "  global_store_dword v6, v1, s[10:11]\n  s_mov_b64 exec, s[20:21]\n"
        ".Lno_rstd:\n  v_mov_b32_e32 v2, v0\n"
        ".Lwr_lp:\n"
        "  v_cmp_gt_u32_e32 vcc, s13, v2\n  s_and_saveexec_b64 s[20:21], vcc\n"
        "  s_cbranch_execz .Ldone\n"
        "  v_lshlrev_b32_e32 v7, 2, v2\n  global_load_dword v8, v7, s[6:7]\n" /* weight f32 */
        "  s_cmp_eq_u32 s15, 0\n  s_cbranch_scc0 .Lwx16\n"
        "  global_load_dword v4, v7, s[4:5]\n  s_waitcnt vmcnt(0)\n"
        "  v_mul_f32_e32 v4, v4, v1\n  v_mul_f32_e32 v4, v4, v8\n"
        "  global_store_dword v7, v4, s[8:9]\n  s_branch .Lwnxt\n"
        ".Lwx16:\n"
        "  v_lshlrev_b32_e32 v3, 1, v2\n  global_load_ushort v4, v3, s[4:5]\n"
        "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v4, 16, v4\n"
        "  v_mul_f32_e32 v4, v4, v1\n  v_mul_f32_e32 v4, v4, v8\n"
        "  v_lshrrev_b32_e32 v9, 16, v4\n  v_and_b32_e32 v9, 1, v9\n"
        "  v_add_u32_e32 v9, 0x7fff, v9\n  v_add_u32_e32 v4, v4, v9\n"
        "  v_lshrrev_b32_e32 v4, 16, v4\n  global_store_short v3, v4, s[8:9]\n"
        ".Lwnxt:\n  s_mov_b64 exec, s[20:21]\n  v_add_u32_e32 v2, 64, v2\n  s_branch .Lwr_lp\n"
        ".Ldone:\n  s_mov_b64 exec, s[20:21]\n  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

struct ka_rmsnorm_bwd {
    uint64_t dy_va, x_va, w_va, rstd_va, dx_va, dw_va;
    uint32_t rows, cols, is_bf16, pad;
};

static char *gen_rmsnorm_bwd_dx(void) {
    /* 1 wave64 per row: computes dot = mean(dy * w * x) and dx = rstd * (dy*w - x*rstd^2*dot). */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_rmsnorm_bwd_dx\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 16\n  .sgprs 36\n  .kernarg_size 64\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* dy, x */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* w, rstd */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* dx, dw */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x30\n" /* rows, cols, bf16 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_cmp_eq_u32 s18, 0\n  s_cbranch_scc0 .Ls16\n"
        "  s_lshl_b32 s20, s17, 2\n  s_branch .Lsok\n"
        ".Ls16:\n  s_lshl_b32 s20, s17, 1\n"
        ".Lsok:\n"
        "  s_mul_i32 s22, s2, s20\n  s_mul_hi_u32 s23, s2, s20\n"
        "  s_add_u32 s4, s4, s22\n   s_addc_u32 s5, s5, s23\n"
        "  s_add_u32 s6, s6, s22\n   s_addc_u32 s7, s7, s23\n"
        "  s_add_u32 s12, s12, s22\n s_addc_u32 s13, s13, s23\n"
        "  s_lshl_b32 s24, s2, 2\n  s_load_dword s25, s[10:11], s24\n  s_waitcnt lgkmcnt(0)\n" /* rstd */
        "  v_mov_b32_e32 v1, 0\n  v_mov_b32_e32 v2, v0\n"
        ".Ldot_lp:\n"
        "  v_cmp_gt_u32_e32 vcc, s17, v2\n  s_and_saveexec_b64 s[26:27], vcc\n"
        "  s_cbranch_execz .Ldot_dn\n"
        "  v_lshlrev_b32_e32 v7, 2, v2\n  global_load_dword v8, v7, s[8:9]\n"
        "  s_cmp_eq_u32 s18, 0\n  s_cbranch_scc0 .Ld16\n"
        "  global_load_dword v4, v7, s[4:5]\n  global_load_dword v5, v7, s[6:7]\n"
        "  s_waitcnt vmcnt(0)\n  s_branch .Ldfma\n"
        ".Ld16:\n"
        "  v_lshlrev_b32_e32 v3, 1, v2\n  global_load_ushort v4, v3, s[4:5]\n"
        "  global_load_ushort v5, v3, s[6:7]\n  s_waitcnt vmcnt(0)\n"
        "  v_lshlrev_b32_e32 v4, 16, v4\n  v_lshlrev_b32_e32 v5, 16, v5\n"
        ".Ldfma:\n"
        "  v_mul_f32_e32 v4, v4, v8\n  v_fma_f32 v1, v4, v5, v1\n"
        "  s_mov_b64 exec, s[26:27]\n  v_add_u32_e32 v2, 64, v2\n  s_branch .Ldot_lp\n"
        ".Ldot_dn:\n  s_mov_b64 exec, s[26:27]\n");
    ops_emit_wave64_sum_f32(&s, 1, 28);
    ops_sb_add(&s,
        "  ; c = (rstd^3 / cols) * dot\n"
        "  v_mov_b32_e32 v9, s25\n" /* rstd */
        "  v_mul_f32_e32 v10, v9, v9\n  v_mul_f32_e32 v10, v10, v9\n" /* rstd^3 */
        "  v_mov_b32_e32 v11, s17\n  v_cvt_f32_u32_e32 v11, v11\n"
        "  v_rcp_f32_e32 v11, v11\n  s_nop 0\n"
        "  v_mul_f32_e32 v10, v10, v11\n  v_mul_f32_e32 v10, v10, v1\n" /* c */
        "  v_xor_b32_e32 v10, 0x80000000, v10\n" /* -c */
        "  v_mov_b32_e32 v2, v0\n"
        ".Ldx_lp:\n"
        "  v_cmp_gt_u32_e32 vcc, s17, v2\n  s_and_saveexec_b64 s[26:27], vcc\n"
        "  s_cbranch_execz .Ldone\n"
        "  v_lshlrev_b32_e32 v7, 2, v2\n  global_load_dword v8, v7, s[8:9]\n"
        "  s_cmp_eq_u32 s18, 0\n  s_cbranch_scc0 .Lx16\n"
        "  global_load_dword v4, v7, s[4:5]\n  global_load_dword v5, v7, s[6:7]\n"
        "  s_waitcnt vmcnt(0)\n"
        "  v_mul_f32_e32 v4, v4, v8\n  v_mul_f32_e32 v4, v4, v9\n"
        "  v_fma_f32 v4, v10, v5, v4\n  global_store_dword v7, v4, s[12:13]\n  s_branch .Lxnxt\n"
        ".Lx16:\n"
        "  v_lshlrev_b32_e32 v3, 1, v2\n  global_load_ushort v4, v3, s[4:5]\n"
        "  global_load_ushort v5, v3, s[6:7]\n  s_waitcnt vmcnt(0)\n"
        "  v_lshlrev_b32_e32 v4, 16, v4\n  v_lshlrev_b32_e32 v5, 16, v5\n"
        "  v_mul_f32_e32 v4, v4, v8\n  v_mul_f32_e32 v4, v4, v9\n"
        "  v_fma_f32 v4, v10, v5, v4\n"
        "  v_lshrrev_b32_e32 v12, 16, v4\n  v_and_b32_e32 v12, 1, v12\n"
        "  v_add_u32_e32 v12, 0x7fff, v12\n  v_add_u32_e32 v4, v4, v12\n"
        "  v_lshrrev_b32_e32 v4, 16, v4\n  global_store_short v3, v4, s[12:13]\n"
        ".Lxnxt:\n  s_mov_b64 exec, s[26:27]\n  v_add_u32_e32 v2, 64, v2\n  s_branch .Ldx_lp\n"
        ".Ldone:\n  s_mov_b64 exec, s[26:27]\n  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

static const char k_rmsnorm_bwd_dw_src[] =
    ".target gfx942\n.kernel ops_rmsnorm_bwd_dw\n"
    "  .wave64\n  .workgroup_id x\n"
    "  .vgprs 12\n  .sgprs 32\n  .kernarg_size 64\n  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* dy, x */
    "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* w, rstd */
    "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* dx, dw */
    "  s_load_dwordx4 s[16:19], s[0:1], 0x30\n" /* rows=s16, cols=s17, bf16=s18 */
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s20, s2, 8\n  v_add_u32_e32 v1, s20, v0\n" /* col */
    "  v_cmp_gt_u32_e32 vcc, s17, v1\n  s_and_saveexec_b64 s[22:23], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  s_cmp_eq_u32 s18, 0\n  s_cbranch_scc0 .Ls16\n"
    "  s_lshl_b32 s21, s17, 2\n  v_lshlrev_b32_e32 v2, 2, v1\n  s_branch .Lsok\n"
    ".Ls16:\n  s_lshl_b32 s21, s17, 1\n  v_lshlrev_b32_e32 v2, 1, v1\n"
    ".Lsok:\n"
    "  v_mov_b32_e32 v3, 0\n" /* acc dw */
    "  s_mov_b32 s24, 0\n"    /* row = 0 */
    ".Lrloop:\n"
    "  s_cmp_lt_u32 s24, s16\n  s_cbranch_scc0 .Lrdone\n"
    "  s_lshl_b32 s25, s24, 2\n  s_load_dword s26, s[10:11], s25\n" /* rstd[row] */
    "  s_cmp_eq_u32 s18, 0\n  s_cbranch_scc0 .Lr16\n"
    "  global_load_dword v4, v2, s[4:5]\n  global_load_dword v5, v2, s[6:7]\n"
    "  s_waitcnt lgkmcnt(0) vmcnt(0)\n  s_branch .Lrfma\n"
    ".Lr16:\n"
    "  global_load_ushort v4, v2, s[4:5]\n  global_load_ushort v5, v2, s[6:7]\n"
    "  s_waitcnt lgkmcnt(0) vmcnt(0)\n"
    "  v_lshlrev_b32_e32 v4, 16, v4\n  v_lshlrev_b32_e32 v5, 16, v5\n"
    ".Lrfma:\n"
    "  v_mul_f32_e32 v5, s26, v5\n  v_fma_f32 v3, v4, v5, v3\n"
    "  s_add_u32 s4, s4, s21\n  s_addc_u32 s5, s5, 0\n"
    "  s_add_u32 s6, s6, s21\n  s_addc_u32 s7, s7, 0\n"
    "  s_add_u32 s24, s24, 1\n  s_branch .Lrloop\n"
    ".Lrdone:\n"
    "  v_lshlrev_b32_e32 v6, 2, v1\n  global_store_dword v6, v3, s[14:15]\n"
    "  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

/* ---- 3. RoPE Fwd / Bwd (interleaved cos/sin, optional pos_ids) --------- */
struct ka_rope {
    uint64_t x_va, cs_va, pos_va, y_va;
    uint32_t num_tokens, num_heads, head_dim;
    uint32_t flags; /* bit0: bf16, bit1: bwd, bit2: has_pos */
};

static const char k_rope_fb_src[] =
    ".target gfx942\n.kernel ops_rope_fb\n"
    "  .wave64\n  .workgroup_id x y\n"
    "  .vgprs 16\n  .sgprs 36\n  .kernarg_size 48\n  .max_workgroup_size 64\n"
    "  ; wgid_x (s2) = head h, wgid_y (s3) = token t; lane v0 = pair p in [0, D/2)\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* x, cs */
    "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* pos, y */
    "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* T=s12, H=s13, D=s14, flags=s15 */
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshr_b32 s16, s14, 1\n" /* half_d = D / 2 */
    "  v_cmp_gt_u32_e32 vcc, s16, v0\n  s_and_saveexec_b64 s[18:19], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  ; pos = has_pos ? pos_ids[t] : t\n"
    "  s_mov_b32 s20, s3\n"
    "  s_and_b32 s21, s15, 4\n  s_cmp_eq_u32 s21, 0\n  s_cbranch_scc1 .Lpos_ok\n"
    "  s_lshl_b32 s22, s3, 2\n  s_load_dword s20, s[8:9], s22\n  s_waitcnt lgkmcnt(0)\n"
    ".Lpos_ok:\n"
    "  ; cos_sin[pos, 2*p] & [pos, 2*p+1] (F32, stride = D * 4)\n"
    "  s_lshl_b32 s22, s14, 2\n  s_mul_i32 s23, s20, s22\n  s_mul_hi_u32 s24, s20, s22\n"
    "  s_add_u32 s6, s6, s23\n   s_addc_u32 s7, s7, s24\n"
    "  v_lshlrev_b32_e32 v1, 3, v0\n" /* 2*p * 4 = 8*p */
    "  global_load_dwordx2 v[2:3], v1, s[6:7]\n" /* v2=cos, v3=sin */
    "  ; Row index = (t * H + h) * D\n"
    "  s_mul_i32 s25, s3, s13\n  s_add_u32 s25, s25, s2\n"
    "  s_and_b32 s26, s15, 1\n" /* bf16 */
    "  s_cmp_eq_u32 s26, 0\n  s_cbranch_scc0 .Lr16\n"
    "  s_mul_i32 s27, s25, s22\n  s_mul_hi_u32 s28, s25, s22\n"
    "  s_add_u32 s4, s4, s27\n    s_addc_u32 s5, s5, s28\n"
    "  s_add_u32 s10, s10, s27\n  s_addc_u32 s11, s11, s28\n"
    "  v_lshlrev_b32_e32 v4, 2, v0\n"
    "  s_lshl_b32 s29, s16, 2\n  v_add_u32_e32 v5, s29, v4\n"
    "  global_load_dword v6, v4, s[4:5]\n  global_load_dword v7, v5, s[4:5]\n"
    "  s_waitcnt vmcnt(0)\n  s_branch .Lrot\n"
    ".Lr16:\n"
    "  s_lshl_b32 s22, s14, 1\n  s_mul_i32 s27, s25, s22\n  s_mul_hi_u32 s28, s25, s22\n"
    "  s_add_u32 s4, s4, s27\n    s_addc_u32 s5, s5, s28\n"
    "  s_add_u32 s10, s10, s27\n  s_addc_u32 s11, s11, s28\n"
    "  v_lshlrev_b32_e32 v4, 1, v0\n  s_lshl_b32 s29, s16, 1\n  v_add_u32_e32 v5, s29, v4\n"
    "  global_load_ushort v6, v4, s[4:5]\n  global_load_ushort v7, v5, s[4:5]\n"
    "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v6, 16, v6\n  v_lshlrev_b32_e32 v7, 16, v7\n"
    ".Lrot:\n"
    "  ; If bwd (flags & 2), negate sin!\n"
    "  s_and_b32 s30, s15, 2\n  s_cmp_eq_u32 s30, 0\n  s_cbranch_scc1 .Lfwd_sin\n"
    "  v_xor_b32_e32 v3, 0x80000000, v3\n"
    ".Lfwd_sin:\n"
    "  ; y0 = x0*cos - x1*sin; y1 = x0*sin + x1*cos\n"
    "  v_mul_f32_e32 v8, v6, v2\n  v_mul_f32_e32 v9, v7, v3\n  v_sub_f32_e32 v8, v8, v9\n"
    "  v_mul_f32_e32 v9, v6, v3\n  v_fma_f32 v9, v7, v2, v9\n"
    "  s_cmp_eq_u32 s26, 0\n  s_cbranch_scc0 .Lw16\n"
    "  global_store_dword v4, v8, s[10:11]\n  global_store_dword v5, v9, s[10:11]\n"
    "  s_branch .Lwait\n"
    ".Lw16:\n"
    "  v_lshrrev_b32_e32 v10, 16, v8\n  v_and_b32_e32 v10, 1, v10\n"
    "  v_add_u32_e32 v10, 0x7fff, v10\n  v_add_u32_e32 v8, v8, v10\n  v_lshrrev_b32_e32 v8, 16, v8\n"
    "  v_lshrrev_b32_e32 v10, 16, v9\n  v_and_b32_e32 v10, 1, v10\n"
    "  v_add_u32_e32 v10, 0x7fff, v10\n  v_add_u32_e32 v9, v9, v10\n  v_lshrrev_b32_e32 v9, 16, v9\n"
    "  global_store_short v4, v8, s[10:11]\n  global_store_short v5, v9, s[10:11]\n"
    ".Lwait:\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

/* ---- 4. SwiGLU & ReLU^2 Fwd + Bwd -------------------------------------- */
struct ka_elem5 {
    uint64_t p0, p1, p2, p3, p4;
    uint32_t count;
    uint32_t is_bf16;
};

static const char k_swiglu_fwd_src[] =
    ".target gfx942\n.kernel ops_swiglu_fwd\n"
    "  .wave64\n  .workgroup_id x\n"
    "  .vgprs 12\n  .sgprs 24\n  .kernarg_size 48\n  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* gate, up */
    "  s_load_dwordx2 s[8:9], s[0:1], 0x10\n"   /* out */
    "  s_load_dwordx2 s[12:13], s[0:1], 0x28\n" /* count, bf16 */
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s14, s2, 8\n  v_add_u32_e32 v1, s14, v0\n"
    "  v_cmp_gt_u32_e32 vcc, s12, v1\n  s_and_saveexec_b64 s[16:17], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  s_cmp_eq_u32 s13, 0\n  s_cbranch_scc0 .L16\n"
    "  v_lshlrev_b32_e32 v2, 2, v1\n"
    "  global_load_dword v3, v2, s[4:5]\n  global_load_dword v4, v2, s[6:7]\n"
    "  s_waitcnt vmcnt(0)\n  s_branch .Lcomp\n"
    ".L16:\n"
    "  v_lshlrev_b32_e32 v2, 1, v1\n"
    "  global_load_ushort v3, v2, s[4:5]\n  global_load_ushort v4, v2, s[6:7]\n"
    "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v3, 16, v3\n  v_lshlrev_b32_e32 v4, 16, v4\n"
    ".Lcomp:\n"
    "  v_mul_f32_e32 v5, 0xbfb8aa3b, v3\n  v_exp_f32_e32 v5, v5\n  s_nop 0\n"
    "  v_add_f32_e32 v5, 1.0, v5\n  v_rcp_f32_e32 v5, v5\n  s_nop 0\n"
    "  v_mul_f32_e32 v3, v3, v5\n  v_mul_f32_e32 v3, v3, v4\n"
    "  s_cmp_eq_u32 s13, 0\n  s_cbranch_scc0 .Lw16\n"
    "  global_store_dword v2, v3, s[8:9]\n  s_branch .Lwt\n"
    ".Lw16:\n"
    "  v_lshrrev_b32_e32 v6, 16, v3\n  v_and_b32_e32 v6, 1, v6\n"
    "  v_add_u32_e32 v6, 0x7fff, v6\n  v_add_u32_e32 v3, v3, v6\n  v_lshrrev_b32_e32 v3, 16, v3\n"
    "  global_store_short v2, v3, s[8:9]\n"
    ".Lwt:\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

static const char k_swiglu_bwd_src[] =
    ".target gfx942\n.kernel ops_swiglu_bwd\n"
    "  .wave64\n  .workgroup_id x\n"
    "  .vgprs 14\n  .sgprs 28\n  .kernarg_size 48\n  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* dout, gate */
    "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* up, dgate */
    "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* dup=s[12:13], count=s14, bf16=s15 */
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s16, s2, 8\n  v_add_u32_e32 v1, s16, v0\n"
    "  v_cmp_gt_u32_e32 vcc, s14, v1\n  s_and_saveexec_b64 s[18:19], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  s_cmp_eq_u32 s15, 0\n  s_cbranch_scc0 .L16\n"
    "  v_lshlrev_b32_e32 v2, 2, v1\n"
    "  global_load_dword v3, v2, s[4:5]\n  global_load_dword v4, v2, s[6:7]\n"
    "  global_load_dword v5, v2, s[8:9]\n  s_waitcnt vmcnt(0)\n  s_branch .Lcomp\n"
    ".L16:\n"
    "  v_lshlrev_b32_e32 v2, 1, v1\n"
    "  global_load_ushort v3, v2, s[4:5]\n  global_load_ushort v4, v2, s[6:7]\n"
    "  global_load_ushort v5, v2, s[8:9]\n  s_waitcnt vmcnt(0)\n"
    "  v_lshlrev_b32_e32 v3, 16, v3\n  v_lshlrev_b32_e32 v4, 16, v4\n  v_lshlrev_b32_e32 v5, 16, v5\n"
    ".Lcomp:\n"
    "  ; sig = 1 / (1 + exp(-gate)); silu = gate * sig;\n"
    "  ; dup = dout * silu; dgate = dout * up * sig * (1 + gate * (1 - sig))\n"
    "  v_mul_f32_e32 v6, 0xbfb8aa3b, v4\n  v_exp_f32_e32 v6, v6\n  s_nop 0\n"
    "  v_add_f32_e32 v6, 1.0, v6\n  v_rcp_f32_e32 v6, v6\n  s_nop 0\n" /* sig */
    "  v_mul_f32_e32 v7, v4, v6\n  v_mul_f32_e32 v8, v3, v7\n" /* dup */
    "  v_sub_f32_e32 v9, 1.0, v6\n  v_fma_f32 v9, v4, v9, 1.0\n"
    "  v_mul_f32_e32 v9, v9, v6\n  v_mul_f32_e32 v9, v9, v5\n  v_mul_f32_e32 v9, v9, v3\n" /* dgate */
    "  s_cmp_eq_u32 s15, 0\n  s_cbranch_scc0 .Lw16\n"
    "  global_store_dword v2, v9, s[10:11]\n  global_store_dword v2, v8, s[12:13]\n  s_branch .Lwt\n"
    ".Lw16:\n"
    "  v_lshrrev_b32_e32 v10, 16, v9\n  v_and_b32_e32 v10, 1, v10\n"
    "  v_add_u32_e32 v10, 0x7fff, v10\n  v_add_u32_e32 v9, v9, v10\n  v_lshrrev_b32_e32 v9, 16, v9\n"
    "  v_lshrrev_b32_e32 v10, 16, v8\n  v_and_b32_e32 v10, 1, v10\n"
    "  v_add_u32_e32 v10, 0x7fff, v10\n  v_add_u32_e32 v8, v8, v10\n  v_lshrrev_b32_e32 v8, 16, v8\n"
    "  global_store_short v2, v9, s[10:11]\n  global_store_short v2, v8, s[12:13]\n"
    ".Lwt:\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

static const char k_relu2_fwd_src[] =
    ".target gfx942\n.kernel ops_relu2_fwd\n"
    "  .wave64\n  .workgroup_id x\n"
    "  .vgprs 8\n  .sgprs 20\n  .kernarg_size 48\n  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* x, y */
    "  s_load_dwordx2 s[12:13], s[0:1], 0x28\n" /* count, bf16 */
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s14, s2, 8\n  v_add_u32_e32 v1, s14, v0\n"
    "  v_cmp_gt_u32_e32 vcc, s12, v1\n  s_and_saveexec_b64 s[16:17], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  s_cmp_eq_u32 s13, 0\n  s_cbranch_scc0 .L16\n"
    "  v_lshlrev_b32_e32 v2, 2, v1\n  global_load_dword v3, v2, s[4:5]\n"
    "  s_waitcnt vmcnt(0)\n  v_max_f32_e32 v3, 0, v3\n  v_mul_f32_e32 v3, v3, v3\n"
    "  global_store_dword v2, v3, s[6:7]\n  s_branch .Lwt\n"
    ".L16:\n"
    "  v_lshlrev_b32_e32 v2, 1, v1\n  global_load_ushort v3, v2, s[4:5]\n"
    "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v3, 16, v3\n"
    "  v_max_f32_e32 v3, 0, v3\n  v_mul_f32_e32 v3, v3, v3\n"
    "  v_lshrrev_b32_e32 v4, 16, v3\n  v_and_b32_e32 v4, 1, v4\n"
    "  v_add_u32_e32 v4, 0x7fff, v4\n  v_add_u32_e32 v3, v3, v4\n  v_lshrrev_b32_e32 v3, 16, v3\n"
    "  global_store_short v2, v3, s[6:7]\n"
    ".Lwt:\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

static const char k_relu2_bwd_src[] =
    ".target gfx942\n.kernel ops_relu2_bwd\n"
    "  .wave64\n  .workgroup_id x\n"
    "  .vgprs 10\n  .sgprs 24\n  .kernarg_size 48\n  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* dy, x */
    "  s_load_dwordx2 s[8:9], s[0:1], 0x10\n"   /* dx */
    "  s_load_dwordx2 s[12:13], s[0:1], 0x28\n" /* count, bf16 */
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s14, s2, 8\n  v_add_u32_e32 v1, s14, v0\n"
    "  v_cmp_gt_u32_e32 vcc, s12, v1\n  s_and_saveexec_b64 s[16:17], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  s_cmp_eq_u32 s13, 0\n  s_cbranch_scc0 .L16\n"
    "  v_lshlrev_b32_e32 v2, 2, v1\n"
    "  global_load_dword v3, v2, s[4:5]\n  global_load_dword v4, v2, s[6:7]\n"
    "  s_waitcnt vmcnt(0)\n  v_max_f32_e32 v4, 0, v4\n  v_mul_f32_e32 v4, 2.0, v4\n"
    "  v_mul_f32_e32 v3, v3, v4\n  global_store_dword v2, v3, s[8:9]\n  s_branch .Lwt\n"
    ".L16:\n"
    "  v_lshlrev_b32_e32 v2, 1, v1\n"
    "  global_load_ushort v3, v2, s[4:5]\n  global_load_ushort v4, v2, s[6:7]\n"
    "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v3, 16, v3\n  v_lshlrev_b32_e32 v4, 16, v4\n"
    "  v_max_f32_e32 v4, 0, v4\n  v_mul_f32_e32 v4, 2.0, v4\n  v_mul_f32_e32 v3, v3, v4\n"
    "  v_lshrrev_b32_e32 v5, 16, v3\n  v_and_b32_e32 v5, 1, v5\n"
    "  v_add_u32_e32 v5, 0x7fff, v5\n  v_add_u32_e32 v3, v3, v5\n  v_lshrrev_b32_e32 v3, 16, v3\n"
    "  global_store_short v2, v3, s[8:9]\n"
    ".Lwt:\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

/* ---- 5. Mixture-of-Depths (MoD) Compact & Scatter-Add ------------------ */
struct ka_mod {
    uint64_t src_va, idx_va, rw_va, dst_va;
    uint32_t k_active, hidden_dim, flags, pad; /* bit0: bf16, bit1: has_rw */
};

static const char k_mod_compact_src[] =
    ".target gfx942\n.kernel ops_mod_compact\n"
    "  .wave64\n  .workgroup_id x y\n"
    "  .vgprs 8\n  .sgprs 28\n  .kernarg_size 48\n  .max_workgroup_size 256\n"
    "  ; wgid_y (s3) = active slot i, wgid_x (s2) = col block\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* src, idx */
    "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* rw, dst */
    "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* k_active, D, flags */
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s16, s2, 8\n  v_add_u32_e32 v1, s16, v0\n" /* col */
    "  v_cmp_gt_u32_e32 vcc, s13, v1\n  s_and_saveexec_b64 s[18:19], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  s_lshl_b32 s20, s3, 2\n  s_load_dword s21, s[6:7], s20\n  s_waitcnt lgkmcnt(0)\n" /* tok */
    "  s_and_b32 s22, s14, 1\n  s_cmp_eq_u32 s22, 0\n  s_cbranch_scc0 .L16\n"
    "  s_lshl_b32 s23, s13, 2\n"
    "  s_mul_i32 s24, s21, s23\n  s_mul_hi_u32 s25, s21, s23\n"
    "  s_add_u32 s4, s4, s24\n    s_addc_u32 s5, s5, s25\n"
    "  s_mul_i32 s24, s3, s23\n   s_mul_hi_u32 s25, s3, s23\n"
    "  s_add_u32 s10, s10, s24\n  s_addc_u32 s11, s11, s25\n"
    "  v_lshlrev_b32_e32 v2, 2, v1\n"
    "  global_load_dword v3, v2, s[4:5]\n  s_waitcnt vmcnt(0)\n"
    "  global_store_dword v2, v3, s[10:11]\n  s_branch .Lwt\n"
    ".L16:\n"
    "  s_lshl_b32 s23, s13, 1\n"
    "  s_mul_i32 s24, s21, s23\n  s_mul_hi_u32 s25, s21, s23\n"
    "  s_add_u32 s4, s4, s24\n    s_addc_u32 s5, s5, s25\n"
    "  s_mul_i32 s24, s3, s23\n   s_mul_hi_u32 s25, s3, s23\n"
    "  s_add_u32 s10, s10, s24\n  s_addc_u32 s11, s11, s25\n"
    "  v_lshlrev_b32_e32 v2, 1, v1\n"
    "  global_load_ushort v3, v2, s[4:5]\n  s_waitcnt vmcnt(0)\n"
    "  global_store_short v2, v3, s[10:11]\n"
    ".Lwt:\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

static const char k_mod_scatter_add_src[] =
    ".target gfx942\n.kernel ops_mod_scatter_add\n"
    "  .wave64\n  .workgroup_id x y\n"
    "  .vgprs 10\n  .sgprs 32\n  .kernarg_size 48\n  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* y_compact, idx */
    "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* rw, y_full */
    "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* k_active, D, flags */
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s16, s2, 8\n  v_add_u32_e32 v1, s16, v0\n"
    "  v_cmp_gt_u32_e32 vcc, s13, v1\n  s_and_saveexec_b64 s[18:19], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  s_lshl_b32 s20, s3, 2\n  s_load_dword s21, s[6:7], s20\n"
    "  s_mov_b32 s26, 0x3f800000\n" /* default rw = 1.0f */
    "  s_and_b32 s22, s14, 2\n  s_cmp_eq_u32 s22, 0\n  s_cbranch_scc1 .Lrw_ok\n"
    "  s_load_dword s26, s[8:9], s20\n"
    ".Lrw_ok:\n  s_waitcnt lgkmcnt(0)\n"
    "  s_and_b32 s22, s14, 1\n  s_cmp_eq_u32 s22, 0\n  s_cbranch_scc0 .L16\n"
    "  s_lshl_b32 s23, s13, 2\n"
    "  s_mul_i32 s24, s3, s23\n   s_mul_hi_u32 s25, s3, s23\n"
    "  s_add_u32 s4, s4, s24\n    s_addc_u32 s5, s5, s25\n"
    "  s_mul_i32 s24, s21, s23\n  s_mul_hi_u32 s25, s21, s23\n"
    "  s_add_u32 s10, s10, s24\n  s_addc_u32 s11, s11, s25\n"
    "  v_lshlrev_b32_e32 v2, 2, v1\n"
    "  global_load_dword v3, v2, s[4:5]\n  global_load_dword v4, v2, s[10:11]\n"
    "  s_waitcnt vmcnt(0)\n  v_mul_f32_e32 v3, s26, v3\n  v_add_f32_e32 v4, v4, v3\n"
    "  global_store_dword v2, v4, s[10:11]\n  s_branch .Lwt\n"
    ".L16:\n"
    "  s_lshl_b32 s23, s13, 1\n"
    "  s_mul_i32 s24, s3, s23\n   s_mul_hi_u32 s25, s3, s23\n"
    "  s_add_u32 s4, s4, s24\n    s_addc_u32 s5, s5, s25\n"
    "  s_mul_i32 s24, s21, s23\n  s_mul_hi_u32 s25, s21, s23\n"
    "  s_add_u32 s10, s10, s24\n  s_addc_u32 s11, s11, s25\n"
    "  v_lshlrev_b32_e32 v2, 1, v1\n"
    "  global_load_ushort v3, v2, s[4:5]\n  global_load_ushort v4, v2, s[10:11]\n"
    "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v3, 16, v3\n  v_lshlrev_b32_e32 v4, 16, v4\n"
    "  v_mul_f32_e32 v3, s26, v3\n  v_add_f32_e32 v4, v4, v3\n"
    "  v_lshrrev_b32_e32 v5, 16, v4\n  v_and_b32_e32 v5, 1, v5\n"
    "  v_add_u32_e32 v5, 0x7fff, v5\n  v_add_u32_e32 v4, v4, v5\n  v_lshrrev_b32_e32 v4, 16, v4\n"
    "  global_store_short v2, v4, s[10:11]\n"
    ".Lwt:\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

/* ---- 6. Embedding Fwd/Bwd, Elem Add/Cast/Scale/Norm, Transpose BSHD ---- */
struct ka_emb {
    uint64_t ids_va, tbl_va, io_va;
    uint32_t num_tokens, vocab_size, hidden_dim, flags; /* bit0: bf16 */
};

static const char k_embedding_fwd_src[] =
    ".target gfx942\n.kernel ops_embedding_fwd\n"
    "  .wave64\n  .workgroup_id x y\n"
    "  .vgprs 8\n  .sgprs 28\n  .kernarg_size 40\n  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* ids, tbl */
    "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* out, T, V */
    "  s_load_dwordx2 s[12:13], s[0:1], 0x20\n" /* D, flags */
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s14, s2, 8\n  v_add_u32_e32 v1, s14, v0\n" /* col */
    "  v_cmp_gt_u32_e32 vcc, s12, v1\n  s_and_saveexec_b64 s[16:17], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  s_lshl_b32 s18, s3, 2\n  s_load_dword s19, s[4:5], s18\n  s_waitcnt lgkmcnt(0)\n" /* tok_id */
    "  s_cmp_lt_u32 s19, s11\n  s_cbranch_scc0 .Ldone\n"
    "  s_and_b32 s20, s13, 1\n  s_cmp_eq_u32 s20, 0\n  s_cbranch_scc0 .L16\n"
    "  s_lshl_b32 s21, s12, 2\n"
    "  s_mul_i32 s22, s19, s21\n  s_mul_hi_u32 s23, s19, s21\n"
    "  s_add_u32 s6, s6, s22\n    s_addc_u32 s7, s7, s23\n"
    "  s_mul_i32 s22, s3, s21\n   s_mul_hi_u32 s23, s3, s21\n"
    "  s_add_u32 s8, s8, s22\n    s_addc_u32 s9, s9, s23\n"
    "  v_lshlrev_b32_e32 v2, 2, v1\n"
    "  global_load_dword v3, v2, s[6:7]\n  s_waitcnt vmcnt(0)\n"
    "  global_store_dword v2, v3, s[8:9]\n  s_branch .Lwt\n"
    ".L16:\n"
    "  s_lshl_b32 s21, s12, 1\n"
    "  s_mul_i32 s22, s19, s21\n  s_mul_hi_u32 s23, s19, s21\n"
    "  s_add_u32 s6, s6, s22\n    s_addc_u32 s7, s7, s23\n"
    "  s_mul_i32 s22, s3, s21\n   s_mul_hi_u32 s23, s3, s21\n"
    "  s_add_u32 s8, s8, s22\n    s_addc_u32 s9, s9, s23\n"
    "  v_lshlrev_b32_e32 v2, 1, v1\n"
    "  global_load_ushort v3, v2, s[6:7]\n  s_waitcnt vmcnt(0)\n"
    "  global_store_short v2, v3, s[8:9]\n"
    ".Lwt:\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

/* Deterministic embedding backward: grid=(ceil(D/256), V, 1). Zero atomics! */
static const char k_embedding_bwd_src[] =
    ".target gfx942\n.kernel ops_embedding_bwd\n"
    "  .wave64\n  .workgroup_id x y\n"
    "  .vgprs 10\n  .sgprs 32\n  .kernarg_size 40\n  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* ids, d_tbl_f32 */
    "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* d_out, T, V */
    "  s_load_dwordx2 s[12:13], s[0:1], 0x20\n" /* D, flags(bit0:dout_bf16, bit1:zero) */
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s14, s2, 8\n  v_add_u32_e32 v1, s14, v0\n" /* col */
    "  v_cmp_gt_u32_e32 vcc, s12, v1\n  s_and_saveexec_b64 s[16:17], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  ; d_tbl row s3 (v), byte stride = D*4\n"
    "  s_lshl_b32 s18, s12, 2\n"
    "  s_mul_i32 s20, s3, s18\n  s_mul_hi_u32 s21, s3, s18\n"
    "  s_add_u32 s6, s6, s20\n   s_addc_u32 s7, s7, s21\n"
    "  v_lshlrev_b32_e32 v2, 2, v1\n"
    "  v_mov_b32_e32 v3, 0\n"
    "  s_and_b32 s22, s13, 2\n  s_cmp_eq_u32 s22, 0\n  s_cbranch_scc0 .Lz_ok\n"
    "  global_load_dword v3, v2, s[6:7]\n  s_waitcnt vmcnt(0)\n"
    ".Lz_ok:\n"
    "  s_and_b32 s23, s13, 1\n" /* dout_bf16 */
    "  s_cmp_eq_u32 s23, 0\n  s_cbranch_scc0 .Lds16\n"
    "  s_lshl_b32 s24, s12, 2\n  v_lshlrev_b32_e32 v4, 2, v1\n  s_branch .Lds_ok\n"
    ".Lds16:\n  s_lshl_b32 s24, s12, 1\n  v_lshlrev_b32_e32 v4, 1, v1\n"
    ".Lds_ok:\n"
    "  s_mov_b32 s25, 0\n" /* t = 0 */
    ".Ltloop:\n"
    "  s_cmp_lt_u32 s25, s10\n  s_cbranch_scc0 .Ltdone\n"
    "  s_lshl_b32 s26, s25, 2\n  s_load_dword s27, s[4:5], s26\n  s_waitcnt lgkmcnt(0)\n"
    "  s_cmp_eq_u32 s27, s3\n  s_cbranch_scc0 .Ltnext\n"
    "  s_cmp_eq_u32 s23, 0\n  s_cbranch_scc0 .Lld16\n"
    "  global_load_dword v5, v4, s[8:9]\n  s_waitcnt vmcnt(0)\n  s_branch .Lacc\n"
    ".Lld16:\n"
    "  global_load_ushort v5, v4, s[8:9]\n  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v5, 16, v5\n"
    ".Lacc:\n  v_add_f32_e32 v3, v3, v5\n"
    ".Ltnext:\n"
    "  s_add_u32 s8, s8, s24\n  s_addc_u32 s9, s9, 0\n"
    "  s_add_u32 s25, s25, 1\n  s_branch .Ltloop\n"
    ".Ltdone:\n"
    "  global_store_dword v2, v3, s[6:7]\n  s_waitcnt vmcnt(0)\n"
    ".Ldone:\n  s_endpgm\n.end_kernel\n";

struct ka_elem_arith {
    uint64_t a_va, b_va, dst_va;
    uint32_t count, flags;
    float alpha, beta;
};

static const char k_elem_add_src[] =
    ".target gfx942\n.kernel ops_elem_add\n"
    "  .wave64\n  .workgroup_id x\n"
    "  .vgprs 8\n  .sgprs 24\n  .kernarg_size 40\n  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* a, b */
    "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* dst, count, flags(bit0:bf16) */
    "  s_load_dwordx2 s[12:13], s[0:1], 0x20\n" /* alpha, beta */
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s14, s2, 8\n  v_add_u32_e32 v1, s14, v0\n"
    "  v_cmp_gt_u32_e32 vcc, s10, v1\n  s_and_saveexec_b64 s[16:17], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  s_and_b32 s15, s11, 1\n  s_cmp_eq_u32 s15, 0\n  s_cbranch_scc0 .L16\n"
    "  v_lshlrev_b32_e32 v2, 2, v1\n"
    "  global_load_dword v3, v2, s[4:5]\n  global_load_dword v4, v2, s[6:7]\n"
    "  s_waitcnt vmcnt(0)\n"
    "  v_mul_f32_e32 v3, s12, v3\n  v_mul_f32_e32 v4, s13, v4\n  v_add_f32_e32 v3, v3, v4\n"
    "  global_store_dword v2, v3, s[8:9]\n  s_branch .Lwt\n"
    ".L16:\n"
    "  v_lshlrev_b32_e32 v2, 1, v1\n"
    "  global_load_ushort v3, v2, s[4:5]\n  global_load_ushort v4, v2, s[6:7]\n"
    "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v3, 16, v3\n  v_lshlrev_b32_e32 v4, 16, v4\n"
    "  v_mul_f32_e32 v3, s12, v3\n  v_mul_f32_e32 v4, s13, v4\n  v_add_f32_e32 v3, v3, v4\n"
    "  v_lshrrev_b32_e32 v5, 16, v3\n  v_and_b32_e32 v5, 1, v5\n"
    "  v_add_u32_e32 v5, 0x7fff, v5\n  v_add_u32_e32 v3, v3, v5\n  v_lshrrev_b32_e32 v3, 16, v3\n"
    "  global_store_short v2, v3, s[8:9]\n"
    ".Lwt:\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

static const char k_elem_cast_src[] =
    ".target gfx942\n.kernel ops_elem_cast\n"
    "  .wave64\n  .workgroup_id x\n"
    "  .vgprs 8\n  .sgprs 20\n  .kernarg_size 40\n  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* src, pad */
    "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* dst, count, flags(bit0:src_bf16, bit1:dst_bf16) */
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s14, s2, 8\n  v_add_u32_e32 v1, s14, v0\n"
    "  v_cmp_gt_u32_e32 vcc, s10, v1\n  s_and_saveexec_b64 s[16:17], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  s_and_b32 s12, s11, 1\n  s_cmp_eq_u32 s12, 0\n  s_cbranch_scc0 .Lld16\n"
    "  v_lshlrev_b32_e32 v2, 2, v1\n  global_load_dword v3, v2, s[4:5]\n  s_waitcnt vmcnt(0)\n"
    "  s_branch .Lst\n"
    ".Lld16:\n"
    "  v_lshlrev_b32_e32 v2, 1, v1\n  global_load_ushort v3, v2, s[4:5]\n  s_waitcnt vmcnt(0)\n"
    "  v_lshlrev_b32_e32 v3, 16, v3\n"
    ".Lst:\n"
    "  s_and_b32 s13, s11, 2\n  s_cmp_eq_u32 s13, 0\n  s_cbranch_scc0 .Lst16\n"
    "  v_lshlrev_b32_e32 v2, 2, v1\n  global_store_dword v2, v3, s[8:9]\n  s_branch .Lwt\n"
    ".Lst16:\n"
    "  v_lshrrev_b32_e32 v4, 16, v3\n  v_and_b32_e32 v4, 1, v4\n"
    "  v_add_u32_e32 v4, 0x7fff, v4\n  v_add_u32_e32 v3, v3, v4\n  v_lshrrev_b32_e32 v3, 16, v3\n"
    "  v_lshlrev_b32_e32 v2, 1, v1\n  global_store_short v2, v3, s[8:9]\n"
    ".Lwt:\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

static char *gen_grad_norm_sq(void) {
    /* Grid = {num_partials, 1, 1}, WG = {64, 1, 1}. Each wave grid-strides over
     * count elements, accumulates sum(x^2) with wave64 DPP, writes out[wgid_x]. */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_grad_norm_sq\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 8\n  .sgprs 24\n  .kernarg_size 40\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* grad, out_partial */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* unused, count=s10, flags=s11(bit0:bf16) */
        "  s_load_dword s12, s[0:1], 0x20\n"        /* stride = num_partials * 64 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshl_b32 s14, s2, 6\n  v_add_u32_e32 v1, s14, v0\n" /* idx */
        "  v_mov_b32_e32 v3, 0\n"
        "  s_and_b32 s15, s11, 1\n"
        ".Llp:\n"
        "  v_cmp_gt_u32_e32 vcc, s10, v1\n  s_and_saveexec_b64 s[16:17], vcc\n"
        "  s_cbranch_execz .Ldn\n"
        "  s_cmp_eq_u32 s15, 0\n  s_cbranch_scc0 .L16\n"
        "  v_lshlrev_b32_e32 v2, 2, v1\n  global_load_dword v4, v2, s[4:5]\n  s_waitcnt vmcnt(0)\n"
        "  s_branch .Lfma\n"
        ".L16:\n"
        "  v_lshlrev_b32_e32 v2, 1, v1\n  global_load_ushort v4, v2, s[4:5]\n  s_waitcnt vmcnt(0)\n"
        "  v_lshlrev_b32_e32 v4, 16, v4\n"
        ".Lfma:\n  v_fma_f32 v3, v4, v4, v3\n"
        "  s_mov_b64 exec, s[16:17]\n  v_add_u32_e32 v1, s12, v1\n  s_branch .Llp\n"
        ".Ldn:\n  s_mov_b64 exec, s[16:17]\n");
    ops_emit_wave64_sum_f32(&s, 3, 18);
    ops_sb_add(&s,
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n  s_and_saveexec_b64 s[16:17], vcc\n"
        "  s_lshl_b32 s19, s2, 2\n  v_mov_b32_e32 v2, s19\n"
        "  global_store_dword v2, v3, s[6:7]\n  s_waitcnt vmcnt(0)\n"
        "  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

static const char k_elem_scale_src[] =
    ".target gfx942\n.kernel ops_elem_scale\n"
    "  .wave64\n  .workgroup_id x\n"
    "  .vgprs 8\n  .sgprs 20\n  .kernarg_size 40\n  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* buf */
    "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* unused, count=s10, flags=s11(bit0:bf16) */
    "  s_load_dword s12, s[0:1], 0x20\n"        /* scale */
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s14, s2, 8\n  v_add_u32_e32 v1, s14, v0\n"
    "  v_cmp_gt_u32_e32 vcc, s10, v1\n  s_and_saveexec_b64 s[16:17], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  s_and_b32 s15, s11, 1\n  s_cmp_eq_u32 s15, 0\n  s_cbranch_scc0 .L16\n"
    "  v_lshlrev_b32_e32 v2, 2, v1\n  global_load_dword v3, v2, s[4:5]\n  s_waitcnt vmcnt(0)\n"
    "  v_mul_f32_e32 v3, s12, v3\n  global_store_dword v2, v3, s[4:5]\n  s_branch .Lwt\n"
    ".L16:\n"
    "  v_lshlrev_b32_e32 v2, 1, v1\n  global_load_ushort v3, v2, s[4:5]\n  s_waitcnt vmcnt(0)\n"
    "  v_lshlrev_b32_e32 v3, 16, v3\n  v_mul_f32_e32 v3, s12, v3\n"
    "  v_lshrrev_b32_e32 v4, 16, v3\n  v_and_b32_e32 v4, 1, v4\n"
    "  v_add_u32_e32 v4, 0x7fff, v4\n  v_add_u32_e32 v3, v3, v4\n  v_lshrrev_b32_e32 v3, 16, v3\n"
    "  global_store_short v2, v3, s[4:5]\n"
    ".Lwt:\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

struct ka_transpose_bshd {
    uint64_t src_va, dst_va;
    uint32_t batch, seq_len, num_heads, head_dim, flags, pad; /* bit0:bf16, bit1:to_bhsd */
};

static const char k_transpose_bshd_src[] =
    ".target gfx942\n.kernel ops_transpose_bshd\n"
    "  .wave64\n  .workgroup_id x y z\n"
    "  .vgprs 8\n  .sgprs 32\n  .kernarg_size 40\n  .max_workgroup_size 256\n"
    "  ; wgid_x=s2 (seq s), wgid_y=s3 (head h), wgid_z=s4 (batch b), tid=v0 (dim d)\n"
    "  s_load_dwordx2 s[6:7], s[0:1], 0x0\n"    /* src=s[6:7] */
    "  s_load_dwordx2 s[8:9], s[0:1], 0x8\n"    /* dst=s[8:9] */
    "  s_load_dwordx2 s[10:11], s[0:1], 0x10\n" /* B=s10, S=s11 */
    "  s_load_dwordx2 s[12:13], s[0:1], 0x18\n" /* H=s12, D=s13 */
    "  s_load_dword s14, s[0:1], 0x20\n"        /* flags */
    "  s_waitcnt lgkmcnt(0)\n"
    "  v_cmp_gt_u32_e32 vcc, s13, v0\n  s_and_saveexec_b64 s[16:17], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  ; bshd_row = (b * S + s) * H + h; bhsd_row = (b * H + h) * S + s\n"
    "  s_mul_i32 s18, s4, s11\n  s_add_u32 s18, s18, s2\n  s_mul_i32 s18, s18, s12\n  s_add_u32 s18, s18, s3\n"
    "  s_mul_i32 s19, s4, s12\n  s_add_u32 s19, s19, s3\n  s_mul_i32 s19, s19, s11\n  s_add_u32 s19, s19, s2\n"
    "  s_and_b32 s20, s14, 2\n  s_cmp_eq_u32 s20, 0\n  s_cbranch_scc0 .Lto_bhsd\n"
    "  ; bhsd -> bshd: src_row = s19, dst_row = s18\n"
    "  s_mov_b32 s21, s19\n  s_mov_b32 s22, s18\n  s_branch .Lrows_ok\n"
    ".Lto_bhsd:\n"
    "  s_mov_b32 s21, s18\n  s_mov_b32 s22, s19\n"
    ".Lrows_ok:\n"
    "  s_and_b32 s23, s14, 1\n  s_cmp_eq_u32 s23, 0\n  s_cbranch_scc0 .L16\n"
    "  s_lshl_b32 s24, s13, 2\n"
    "  s_mul_i32 s25, s21, s24\n  s_mul_hi_u32 s26, s21, s24\n"
    "  s_add_u32 s6, s6, s25\n    s_addc_u32 s7, s7, s26\n"
    "  s_mul_i32 s25, s22, s24\n  s_mul_hi_u32 s26, s22, s24\n"
    "  s_add_u32 s8, s8, s25\n    s_addc_u32 s9, s9, s26\n"
    "  v_lshlrev_b32_e32 v1, 2, v0\n"
    "  global_load_dword v2, v1, s[6:7]\n  s_waitcnt vmcnt(0)\n"
    "  global_store_dword v1, v2, s[8:9]\n  s_branch .Lwt\n"
    ".L16:\n"
    "  s_lshl_b32 s24, s13, 1\n"
    "  s_mul_i32 s25, s21, s24\n  s_mul_hi_u32 s26, s21, s24\n"
    "  s_add_u32 s6, s6, s25\n    s_addc_u32 s7, s7, s26\n"
    "  s_mul_i32 s25, s22, s24\n  s_mul_hi_u32 s26, s22, s24\n"
    "  s_add_u32 s8, s8, s25\n    s_addc_u32 s9, s9, s26\n"
    "  v_lshlrev_b32_e32 v1, 1, v0\n"
    "  global_load_ushort v2, v1, s[6:7]\n  s_waitcnt vmcnt(0)\n"
    "  global_store_short v1, v2, s[8:9]\n"
    ".Lwt:\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

/* ---- Module Lookup & Public Entry Points ------------------------------- */

const char *ops_attn_norm_kernel_src(enum kiln_ops_kid kid, char **owned_out) {
    *owned_out = NULL;
    switch (kid) {
    case OPS_KID_FLASH_ATTN_FWD:     *owned_out = gen_flash_attn_fwd(); return *owned_out;
    case OPS_KID_FLASH_ATTN_BWD_D:   *owned_out = gen_flash_attn_bwd_d(); return *owned_out;
    case OPS_KID_FLASH_ATTN_BWD_DQ:  *owned_out = gen_flash_attn_bwd_dq(); return *owned_out;
    case OPS_KID_FLASH_ATTN_BWD_DKV: *owned_out = gen_flash_attn_bwd_dkv(); return *owned_out;
    case OPS_KID_RMSNORM_FWD:        *owned_out = gen_rmsnorm_fwd(); return *owned_out;
    case OPS_KID_RMSNORM_BWD_DX:     *owned_out = gen_rmsnorm_bwd_dx(); return *owned_out;
    case OPS_KID_RMSNORM_BWD_DW:     return k_rmsnorm_bwd_dw_src;
    case OPS_KID_ROPE_FB:            return k_rope_fb_src;
    case OPS_KID_SWIGLU_FWD:         return k_swiglu_fwd_src;
    case OPS_KID_SWIGLU_BWD:         return k_swiglu_bwd_src;
    case OPS_KID_RELU2_FWD:          return k_relu2_fwd_src;
    case OPS_KID_RELU2_BWD:          return k_relu2_bwd_src;
    case OPS_KID_MOD_COMPACT:        return k_mod_compact_src;
    case OPS_KID_MOD_SCATTER_ADD:    return k_mod_scatter_add_src;
    case OPS_KID_EMBEDDING_FWD:      return k_embedding_fwd_src;
    case OPS_KID_EMBEDDING_BWD:      return k_embedding_bwd_src;
    case OPS_KID_ELEM_ADD:           return k_elem_add_src;
    case OPS_KID_ELEM_CAST:          return k_elem_cast_src;
    case OPS_KID_GRAD_NORM_SQ:       *owned_out = gen_grad_norm_sq(); return *owned_out;
    case OPS_KID_ELEM_SCALE:         return k_elem_scale_src;
    case OPS_KID_TRANSPOSE_BSHD:     return k_transpose_bshd_src;
    default: return NULL;
    }
}

static void fill_flash_ka(const struct kiln_ops_flash_attn_desc *d, struct ka_flash_attn *ka) {
    memset(ka, 0, sizeof(*ka));
    ka->q_va = kiln_gpu_buffer_address(d->q);
    ka->k_va = kiln_gpu_buffer_address(d->k);
    ka->v_va = kiln_gpu_buffer_address(d->v);
    ka->doc_va = d->doc_ids ? kiln_gpu_buffer_address(d->doc_ids) : 0ULL;
    ka->o_va = kiln_gpu_buffer_address(d->o);
    ka->lse_va = kiln_gpu_buffer_address(d->lse);
    ka->do_va = d->d_o ? kiln_gpu_buffer_address(d->d_o) : 0ULL;
    ka->dq_va = d->d_q ? kiln_gpu_buffer_address(d->d_q) : 0ULL;
    ka->dk_va = d->d_k ? kiln_gpu_buffer_address(d->d_k) : 0ULL;
    ka->dv_va = d->d_v ? kiln_gpu_buffer_address(d->d_v) : 0ULL;
    ka->batch = d->batch;
    ka->heads_q = d->heads_q;
    ka->heads_kv = d->heads_kv;
    ka->seq_len = d->seq_len;
    ka->head_dim = d->head_dim;
    ka->window_size = d->window_size;
    ka->sm_scale = (d->sm_scale == 0.0f) ? (1.0f / sqrtf((float)d->head_dim)) : d->sm_scale;
    ka->flags = (d->dtype == KILN_DTYPE_BF16 ? 1u : 0u) |
                (d->causal ? 2u : 0u) |
                (d->doc_ids ? 4u : 0u);
}

int kiln_ops_flash_attn_fwd(kiln_ops_ctx *ctx, const struct kiln_ops_flash_attn_desc *d) {
    if (!ctx || !d || !d->q || !d->k || !d->v || !d->o || !d->lse ||
        !d->batch || !d->heads_q || !d->heads_kv || !d->seq_len || !d->head_dim ||
        d->head_dim > 128u || (d->heads_q % d->heads_kv) != 0)
        return -EINVAL;
    struct ka_flash_attn ka;
    fill_flash_ka(d, &ka);
    if (kiln_gpu_vendor(ctx->gpu) == KILN_GPU_VENDOR_NVIDIA &&
        d->dtype == KILN_DTYPE_BF16 && d->head_dim == 128u &&
        (d->seq_len % 64u == 0) && !d->doc_ids) {
        return ops_launch_nv_fast(ctx, NV_FAST_FA_FWD_MMA_D128, 128u, 1u, 1u,
                                  d->seq_len / 64u, d->heads_q, d->batch, &ka, 1);
    }
    return ops_launch(ctx, OPS_KID_FLASH_ATTN_FWD, 64u, 1u, 1u,
                      d->seq_len, d->heads_q, d->batch, &ka, 1);
}

int kiln_ops_flash_attn_bwd(kiln_ops_ctx *ctx, const struct kiln_ops_flash_attn_desc *d) {
    if (!ctx || !d || !d->q || !d->k || !d->v || !d->o || !d->lse || !d->d_o ||
        !d->d_q || !d->d_k || !d->d_v || !d->batch || !d->heads_q || !d->heads_kv ||
        !d->seq_len || !d->head_dim || d->head_dim > 128u || (d->heads_q % d->heads_kv) != 0)
        return -EINVAL;
    struct ka_flash_attn ka;
    fill_flash_ka(d, &ka);
    int r = ops_launch(ctx, OPS_KID_FLASH_ATTN_BWD_DQ, 64u, 1u, 1u,
                       d->seq_len, d->heads_q, d->batch, &ka, 1);
    if (r != 0) return r;
    return ops_launch(ctx, OPS_KID_FLASH_ATTN_BWD_DKV, 64u, 1u, 1u,
                      d->seq_len, d->heads_kv, d->batch, &ka, 1);
}

int kiln_ops_rmsnorm_fwd(kiln_ops_ctx *ctx, const kiln_gpu_buffer *x,
                           const kiln_gpu_buffer *weight_f32, kiln_gpu_buffer *y,
                           kiln_gpu_buffer *out_rstd_f32, uint32_t rows, uint32_t cols,
                           float eps, enum kiln_ops_dtype io_dtype) {
    if (!ctx || !x || !weight_f32 || !y || !rows || !cols) return -EINVAL;
    if (io_dtype != KILN_DTYPE_F32 && io_dtype != KILN_DTYPE_BF16) return -EINVAL;
    struct ka_rmsnorm_fwd ka = {
        .x_va = kiln_gpu_buffer_address(x),
        .w_va = kiln_gpu_buffer_address(weight_f32),
        .y_va = kiln_gpu_buffer_address(y),
        .rstd_va = out_rstd_f32 ? kiln_gpu_buffer_address(out_rstd_f32) : 0ULL,
        .rows = rows, .cols = cols, .eps = eps,
        .is_bf16 = (io_dtype == KILN_DTYPE_BF16) ? 1u : 0u,
    };
    if (kiln_gpu_vendor(ctx->gpu) == KILN_GPU_VENDOR_NVIDIA &&
        io_dtype == KILN_DTYPE_BF16 && (cols % 8u == 0u) && cols <= 8192u) {
        return ops_launch_nv_fast(ctx, NV_FAST_RMSNORM_BF16, 256u, 1u, 1u,
                                  rows, 1u, 1u, &ka, 1);
    }
    return ops_launch(ctx, OPS_KID_RMSNORM_FWD, 64u, 1u, 1u, rows, 1u, 1u, &ka, 1);
}

int kiln_ops_rmsnorm_bwd(kiln_ops_ctx *ctx, const kiln_gpu_buffer *dy,
                           const kiln_gpu_buffer *x, const kiln_gpu_buffer *weight_f32,
                           const kiln_gpu_buffer *rstd_f32, kiln_gpu_buffer *dx,
                           kiln_gpu_buffer *dw_f32, kiln_gpu_buffer *dw_partial_f32,
                           uint32_t rows, uint32_t cols, enum kiln_ops_dtype io_dtype) {
    (void)dw_partial_f32;
    if (!ctx || !dy || !x || !weight_f32 || !rstd_f32 || !dx || !dw_f32 || !rows || !cols)
        return -EINVAL;
    struct ka_rmsnorm_bwd ka = {
        .dy_va = kiln_gpu_buffer_address(dy),
        .x_va = kiln_gpu_buffer_address(x),
        .w_va = kiln_gpu_buffer_address(weight_f32),
        .rstd_va = kiln_gpu_buffer_address(rstd_f32),
        .dx_va = kiln_gpu_buffer_address(dx),
        .dw_va = kiln_gpu_buffer_address(dw_f32),
        .rows = rows, .cols = cols,
        .is_bf16 = (io_dtype == KILN_DTYPE_BF16) ? 1u : 0u, .pad = 0,
    };
    int r = ops_launch(ctx, OPS_KID_RMSNORM_BWD_DX, 64u, 1u, 1u, rows, 1u, 1u, &ka, 1);
    if (r != 0) return r;
    return ops_launch(ctx, OPS_KID_RMSNORM_BWD_DW, 256u, 1u, 1u,
                      (cols + 255u) / 256u, 1u, 1u, &ka, 1);
}

static int rope_common(kiln_ops_ctx *ctx, const kiln_gpu_buffer *x,
                       const kiln_gpu_buffer *cs, const kiln_gpu_buffer *pos,
                       kiln_gpu_buffer *y, uint32_t num_tokens, uint32_t num_heads,
                       uint32_t head_dim, enum kiln_ops_dtype io_dtype, int is_bwd) {
    if (!ctx || !x || !cs || !y || !num_tokens || !num_heads || !head_dim ||
        (head_dim & 1u) || head_dim > 128u)
        return -EINVAL;
    struct ka_rope ka = {
        .x_va = kiln_gpu_buffer_address(x),
        .cs_va = kiln_gpu_buffer_address(cs),
        .pos_va = pos ? kiln_gpu_buffer_address(pos) : 0ULL,
        .y_va = kiln_gpu_buffer_address(y),
        .num_tokens = num_tokens, .num_heads = num_heads, .head_dim = head_dim,
        .flags = (io_dtype == KILN_DTYPE_BF16 ? 1u : 0u) |
                 (is_bwd ? 2u : 0u) | (pos ? 4u : 0u),
    };
    return ops_launch(ctx, OPS_KID_ROPE_FB, 64u, 1u, 1u, num_heads, num_tokens, 1u, &ka, 1);
}

int kiln_ops_rope_fwd(kiln_ops_ctx *ctx, const kiln_gpu_buffer *x,
                        const kiln_gpu_buffer *cos_sin_f32, const kiln_gpu_buffer *pos_ids_u32,
                        kiln_gpu_buffer *y, uint32_t num_tokens, uint32_t num_heads,
                        uint32_t head_dim, enum kiln_ops_dtype io_dtype) {
    return rope_common(ctx, x, cos_sin_f32, pos_ids_u32, y, num_tokens, num_heads, head_dim, io_dtype, 0);
}

int kiln_ops_rope_bwd(kiln_ops_ctx *ctx, const kiln_gpu_buffer *dy,
                        const kiln_gpu_buffer *cos_sin_f32, const kiln_gpu_buffer *pos_ids_u32,
                        kiln_gpu_buffer *dx, uint32_t num_tokens, uint32_t num_heads,
                        uint32_t head_dim, enum kiln_ops_dtype io_dtype) {
    return rope_common(ctx, dy, cos_sin_f32, pos_ids_u32, dx, num_tokens, num_heads, head_dim, io_dtype, 1);
}

int kiln_ops_swiglu_fwd(kiln_ops_ctx *ctx, const kiln_gpu_buffer *gate,
                          const kiln_gpu_buffer *up, kiln_gpu_buffer *out,
                          uint64_t count, enum kiln_ops_dtype io_dtype) {
    if (!ctx || !gate || !up || !out || !count || count > UINT32_MAX) return -EINVAL;
    struct ka_elem5 ka = {
        .p0 = kiln_gpu_buffer_address(gate),
        .p1 = kiln_gpu_buffer_address(up),
        .p2 = kiln_gpu_buffer_address(out),
        .count = (uint32_t)count, .is_bf16 = (io_dtype == KILN_DTYPE_BF16) ? 1u : 0u,
    };
    if (kiln_gpu_vendor(ctx->gpu) == KILN_GPU_VENDOR_NVIDIA &&
        io_dtype == KILN_DTYPE_BF16 && (count % 8u == 0u)) {
        uint32_t n8 = (uint32_t)(count / 8u);
        return ops_launch_nv_fast(ctx, NV_FAST_SWIGLU_BF16, 256u, 1u, 1u,
                                  (n8 + 255u) / 256u, 1u, 1u, &ka, 1);
    }
    return ops_launch(ctx, OPS_KID_SWIGLU_FWD, 256u, 1u, 1u,
                      ((uint32_t)count + 255u) / 256u, 1u, 1u, &ka, 1);
}

int kiln_ops_swiglu_bwd(kiln_ops_ctx *ctx, const kiln_gpu_buffer *dout,
                          const kiln_gpu_buffer *gate, const kiln_gpu_buffer *up,
                          kiln_gpu_buffer *dgate, kiln_gpu_buffer *dup,
                          uint64_t count, enum kiln_ops_dtype io_dtype) {
    if (!ctx || !dout || !gate || !up || !dgate || !dup || !count || count > UINT32_MAX)
        return -EINVAL;
    struct ka_elem5 ka = {
        .p0 = kiln_gpu_buffer_address(dout),
        .p1 = kiln_gpu_buffer_address(gate),
        .p2 = kiln_gpu_buffer_address(up),
        .p3 = kiln_gpu_buffer_address(dgate),
        .p4 = kiln_gpu_buffer_address(dup),
        .count = (uint32_t)count, .is_bf16 = (io_dtype == KILN_DTYPE_BF16) ? 1u : 0u,
    };
    return ops_launch(ctx, OPS_KID_SWIGLU_BWD, 256u, 1u, 1u,
                      ((uint32_t)count + 255u) / 256u, 1u, 1u, &ka, 1);
}

int kiln_ops_relu2_fwd(kiln_ops_ctx *ctx, const kiln_gpu_buffer *x,
                         kiln_gpu_buffer *y, uint64_t count, enum kiln_ops_dtype io_dtype) {
    if (!ctx || !x || !y || !count || count > UINT32_MAX) return -EINVAL;
    struct ka_elem5 ka = {
        .p0 = kiln_gpu_buffer_address(x), .p1 = kiln_gpu_buffer_address(y),
        .count = (uint32_t)count, .is_bf16 = (io_dtype == KILN_DTYPE_BF16) ? 1u : 0u,
    };
    return ops_launch(ctx, OPS_KID_RELU2_FWD, 256u, 1u, 1u,
                      ((uint32_t)count + 255u) / 256u, 1u, 1u, &ka, 1);
}

int kiln_ops_relu2_bwd(kiln_ops_ctx *ctx, const kiln_gpu_buffer *dy,
                         const kiln_gpu_buffer *x, kiln_gpu_buffer *dx,
                         uint64_t count, enum kiln_ops_dtype io_dtype) {
    if (!ctx || !dy || !x || !dx || !count || count > UINT32_MAX) return -EINVAL;
    struct ka_elem5 ka = {
        .p0 = kiln_gpu_buffer_address(dy), .p1 = kiln_gpu_buffer_address(x),
        .p2 = kiln_gpu_buffer_address(dx),
        .count = (uint32_t)count, .is_bf16 = (io_dtype == KILN_DTYPE_BF16) ? 1u : 0u,
    };
    return ops_launch(ctx, OPS_KID_RELU2_BWD, 256u, 1u, 1u,
                      ((uint32_t)count + 255u) / 256u, 1u, 1u, &ka, 1);
}

int kiln_ops_mod_compact(kiln_ops_ctx *ctx, const kiln_gpu_buffer *x_full,
                           const kiln_gpu_buffer *active_indices, kiln_gpu_buffer *x_compact,
                           uint32_t k_active, uint32_t hidden_dim, enum kiln_ops_dtype io_dtype) {
    if (!ctx || !x_full || !active_indices || !x_compact || !k_active || !hidden_dim)
        return -EINVAL;
    struct ka_mod ka = {
        .src_va = kiln_gpu_buffer_address(x_full),
        .idx_va = kiln_gpu_buffer_address(active_indices),
        .dst_va = kiln_gpu_buffer_address(x_compact),
        .k_active = k_active, .hidden_dim = hidden_dim,
        .flags = (io_dtype == KILN_DTYPE_BF16 ? 1u : 0u),
    };
    return ops_launch(ctx, OPS_KID_MOD_COMPACT, 256u, 1u, 1u,
                      (hidden_dim + 255u) / 256u, k_active, 1u, &ka, 1);
}

int kiln_ops_mod_scatter_add(kiln_ops_ctx *ctx, const kiln_gpu_buffer *y_compact,
                               const kiln_gpu_buffer *active_indices,
                               const kiln_gpu_buffer *router_weights_f32,
                               kiln_gpu_buffer *y_full, uint32_t k_active, uint32_t hidden_dim,
                               enum kiln_ops_dtype io_dtype) {
    if (!ctx || !y_compact || !active_indices || !y_full || !k_active || !hidden_dim)
        return -EINVAL;
    struct ka_mod ka = {
        .src_va = kiln_gpu_buffer_address(y_compact),
        .idx_va = kiln_gpu_buffer_address(active_indices),
        .rw_va = router_weights_f32 ? kiln_gpu_buffer_address(router_weights_f32) : 0ULL,
        .dst_va = kiln_gpu_buffer_address(y_full),
        .k_active = k_active, .hidden_dim = hidden_dim,
        .flags = (io_dtype == KILN_DTYPE_BF16 ? 1u : 0u) | (router_weights_f32 ? 2u : 0u),
    };
    return ops_launch(ctx, OPS_KID_MOD_SCATTER_ADD, 256u, 1u, 1u,
                      (hidden_dim + 255u) / 256u, k_active, 1u, &ka, 1);
}

int kiln_ops_embedding_fwd(kiln_ops_ctx *ctx, const kiln_gpu_buffer *token_ids_u32,
                             const kiln_gpu_buffer *table, kiln_gpu_buffer *out,
                             uint32_t num_tokens, uint32_t vocab_size, uint32_t hidden_dim,
                             enum kiln_ops_dtype io_dtype) {
    if (!ctx || !token_ids_u32 || !table || !out || !num_tokens || !vocab_size || !hidden_dim)
        return -EINVAL;
    if (io_dtype != KILN_DTYPE_F32 && io_dtype != KILN_DTYPE_BF16) return -EINVAL;
    struct ka_emb ka = {
        .ids_va = kiln_gpu_buffer_address(token_ids_u32),
        .tbl_va = kiln_gpu_buffer_address(table),
        .io_va = kiln_gpu_buffer_address(out),
        .num_tokens = num_tokens, .vocab_size = vocab_size, .hidden_dim = hidden_dim,
        .flags = (io_dtype == KILN_DTYPE_BF16) ? 1u : 0u,
    };
    return ops_launch(ctx, OPS_KID_EMBEDDING_FWD, 256u, 1u, 1u,
                      (hidden_dim + 255u) / 256u, num_tokens, 1u, &ka, 1);
}

int kiln_ops_embedding_bwd(kiln_ops_ctx *ctx, const kiln_gpu_buffer *token_ids_u32,
                             const kiln_gpu_buffer *d_out, kiln_gpu_buffer *d_table_f32,
                             uint32_t num_tokens, uint32_t vocab_size, uint32_t hidden_dim,
                             enum kiln_ops_dtype dout_dtype, int zero_d_table) {
    if (!ctx || !token_ids_u32 || !d_out || !d_table_f32 || !num_tokens || !vocab_size || !hidden_dim)
        return -EINVAL;
    if (dout_dtype != KILN_DTYPE_F32 && dout_dtype != KILN_DTYPE_BF16) return -EINVAL;
    struct ka_emb ka = {
        .ids_va = kiln_gpu_buffer_address(token_ids_u32),
        .tbl_va = kiln_gpu_buffer_address(d_table_f32),
        .io_va = kiln_gpu_buffer_address(d_out),
        .num_tokens = num_tokens, .vocab_size = vocab_size, .hidden_dim = hidden_dim,
        .flags = (dout_dtype == KILN_DTYPE_BF16 ? 1u : 0u) | (zero_d_table ? 2u : 0u),
    };
    return ops_launch(ctx, OPS_KID_EMBEDDING_BWD, 256u, 1u, 1u,
                      (hidden_dim + 255u) / 256u, vocab_size, 1u, &ka, 1);
}

int kiln_ops_add(kiln_ops_ctx *ctx, const kiln_gpu_buffer *a, const kiln_gpu_buffer *b,
                   kiln_gpu_buffer *dst, uint64_t count, float alpha, float beta,
                   enum kiln_ops_dtype io_dtype) {
    if (!ctx || !a || !b || !dst || !count || count > UINT32_MAX) return -EINVAL;
    if (io_dtype != KILN_DTYPE_F32 && io_dtype != KILN_DTYPE_BF16) return -EINVAL;
    struct ka_elem_arith ka = {
        .a_va = kiln_gpu_buffer_address(a),
        .b_va = kiln_gpu_buffer_address(b),
        .dst_va = kiln_gpu_buffer_address(dst),
        .count = (uint32_t)count,
        .flags = (io_dtype == KILN_DTYPE_BF16) ? 1u : 0u,
        .alpha = alpha, .beta = beta,
    };
    return ops_launch(ctx, OPS_KID_ELEM_ADD, 256u, 1u, 1u,
                      ((uint32_t)count + 255u) / 256u, 1u, 1u, &ka, 1);
}

int kiln_ops_cast(kiln_ops_ctx *ctx, const kiln_gpu_buffer *src,
                    enum kiln_ops_dtype src_dtype, kiln_gpu_buffer *dst,
                    enum kiln_ops_dtype dst_dtype, uint64_t count) {
    if (!ctx || !src || !dst || !count || count > UINT32_MAX) return -EINVAL;
    if ((src_dtype != KILN_DTYPE_F32 && src_dtype != KILN_DTYPE_BF16) ||
        (dst_dtype != KILN_DTYPE_F32 && dst_dtype != KILN_DTYPE_BF16))
        return -EINVAL;
    struct ka_elem_arith ka = {
        .a_va = kiln_gpu_buffer_address(src),
        .dst_va = kiln_gpu_buffer_address(dst),
        .count = (uint32_t)count,
        .flags = (src_dtype == KILN_DTYPE_BF16 ? 1u : 0u) |
                 (dst_dtype == KILN_DTYPE_BF16 ? 2u : 0u),
    };
    return ops_launch(ctx, OPS_KID_ELEM_CAST, 256u, 1u, 1u,
                      ((uint32_t)count + 255u) / 256u, 1u, 1u, &ka, 1);
}

int kiln_ops_grad_norm_sq(kiln_ops_ctx *ctx, const kiln_gpu_buffer *grad,
                            uint64_t count, enum kiln_ops_dtype dtype,
                            kiln_gpu_buffer *out_partial_f32,
                            uint32_t max_partials, uint32_t *out_num_partials) {
    if (!ctx || !grad || !out_partial_f32 || !count || count > UINT32_MAX || !max_partials)
        return -EINVAL;
    if (dtype != KILN_DTYPE_F32 && dtype != KILN_DTYPE_BF16) return -EINVAL;
    uint32_t np = ((uint32_t)count + 255u) / 256u;
    if (np > max_partials) np = max_partials;
    if (np == 0u) np = 1u;
    if (out_num_partials) *out_num_partials = np;
    struct ka_elem_arith ka;
    memset(&ka, 0, sizeof(ka));
    ka.a_va = kiln_gpu_buffer_address(grad);
    ka.b_va = kiln_gpu_buffer_address(out_partial_f32);
    ka.count = (uint32_t)count;
    ka.flags = (dtype == KILN_DTYPE_BF16) ? 1u : 0u;
    uint32_t stride = np * 64u;
    memcpy(&ka.alpha, &stride, sizeof(stride));
    return ops_launch(ctx, OPS_KID_GRAD_NORM_SQ, 64u, 1u, 1u, np, 1u, 1u, &ka, 1);
}

int kiln_ops_scale(kiln_ops_ctx *ctx, kiln_gpu_buffer *buf, uint64_t count,
                     float scale, enum kiln_ops_dtype io_dtype) {
    if (!ctx || !buf || !count || count > UINT32_MAX) return -EINVAL;
    if (io_dtype != KILN_DTYPE_F32 && io_dtype != KILN_DTYPE_BF16) return -EINVAL;
    struct ka_elem_arith ka;
    memset(&ka, 0, sizeof(ka));
    ka.a_va = kiln_gpu_buffer_address(buf);
    ka.count = (uint32_t)count;
    ka.flags = (io_dtype == KILN_DTYPE_BF16) ? 1u : 0u;
    ka.alpha = scale;
    return ops_launch(ctx, OPS_KID_ELEM_SCALE, 256u, 1u, 1u,
                      ((uint32_t)count + 255u) / 256u, 1u, 1u, &ka, 1);
}

int kiln_ops_transpose_bshd(kiln_ops_ctx *ctx, const kiln_gpu_buffer *src,
                              kiln_gpu_buffer *dst, uint32_t batch, uint32_t seq_len,
                              uint32_t num_heads, uint32_t head_dim, int to_bhsd,
                              enum kiln_ops_dtype io_dtype) {
    if (!ctx || !src || !dst || !batch || !seq_len || !num_heads || !head_dim || head_dim > 256u)
        return -EINVAL;
    if (io_dtype != KILN_DTYPE_F32 && io_dtype != KILN_DTYPE_BF16) return -EINVAL;
    struct ka_transpose_bshd ka = {
        .src_va = kiln_gpu_buffer_address(src),
        .dst_va = kiln_gpu_buffer_address(dst),
        .batch = batch, .seq_len = seq_len, .num_heads = num_heads, .head_dim = head_dim,
        .flags = (io_dtype == KILN_DTYPE_BF16 ? 1u : 0u) | (to_bhsd ? 2u : 0u),
    };
    return ops_launch(ctx, OPS_KID_TRANSPOSE_BSHD, 256u, 1u, 1u,
                      seq_len, num_heads, batch, &ka, 1);
}
