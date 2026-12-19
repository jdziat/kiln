/* SPDX-License-Identifier: MIT */
/* libamdoss_ops Module 4: Bit-exact GGML_OP_OPT_STEP_EX optimizers
 * (SplitMix64 BF16+SR, AdamW, 8-bit AdamW, 4-bit ZIP-SR AdamW, 8/4-bit Lion,
 * Cautious, CWD, and Polar Express Gram Newton-Schulz MeqMuon / NorMuon / Dion3). */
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

/* Precompute host-side mix64(k) for a given (seed, salt, step, stream) so
 * GPU lanes only perform the per-index SplitMix64 finalizer (bit-exact!). */
static uint64_t opt_stream_key(uint32_t seed, uint32_t salt, uint32_t step, uint32_t stream) {
    uint64_t k = ((uint64_t)seed << 32 | (uint64_t)salt) ^
                 ((uint64_t)step * 0x9E3779B97F4A7C15ULL +
                  (uint64_t)stream * 0xD1B54A32D192ED03ULL);
    return amdoss_opt_sr_mix64(k);
}

/* Helper: emit bit-exact F32 -> BF16 conversion (either RN or SplitMix64 SR
 * depending on (s_flags & 4), matching amdoss_opt_f32_to_bf16_sr() bit-for-bit!).
 * v_val = f32 input (overwritten with u16 BF16 in low 16 bits).
 * v_rnd = 32-bit random word from ops_emit_splitmix64_u32.
 * v_t0, v_t1, v_t2 = scratch VGPRs. */
static void emit_f32_to_bf16_opt(struct ops_sb *s, int v_val, int v_rnd, int s_flags,
                                 int v_t0, int v_t1, int v_t2, const char *lbl) {
    ops_sb_add(s,
        "  ; RN result -> v%d\n"
        "  v_lshrrev_b32_e32 v%d, 16, v%d\n  v_and_b32_e32 v%d, 1, v%d\n"
        "  v_add_u32_e32 v%d, 0x7fff, v%d\n  v_add_u32_e32 v%d, v%d, v%d\n"
        "  v_lshrrev_b32_e32 v%d, 16, v%d\n"
        "  ; Check SR flag (s%d & 4)\n"
        "  s_and_b32 s40, s%d, 4\n  s_cmp_eq_u32 s40, 0\n  s_cbranch_scc1 .L%s_use_rn\n"
        "  ; SR path: r = u + (rnd & 0xffff); keep RN if |u|>=inf or |r|>=inf\n"
        "  v_and_b32_e32 v%d, 0xffff, v%d\n"
        "  v_add_u32_e32 v%d, v%d, v%d\n"   /* r in v_t1 */
        "  v_and_b32_e32 v%d, 0x7fffffff, v%d\n" /* |u| in v_t2 */
        "  v_cmp_gt_u32_e32 vcc, 0x7f800000, v%d\n" /* |u| < inf */
        "  v_and_b32_e32 v%d, 0x7fffffff, v%d\n" /* |r| in v_t2 */
        "  v_lshrrev_b32_e32 v%d, 16, v%d\n"     /* sr_bf16 = r >> 16 in v_t1 */
        "  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n"
        "  v_cmp_gt_u32_e32 vcc, 0x7f800000, v%d\n" /* |r| < inf */
        "  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n"
        "  s_branch .L%s_done\n"
        ".L%s_use_rn:\n"
        "  v_mov_b32_e32 v%d, v%d\n"
        ".L%s_done:\n",
        v_t0, v_t0, v_val, v_t0, v_t0, v_t0, v_t0, v_t0, v_val, v_t0, v_t0, v_t0,
        s_flags, s_flags, lbl,
        v_t1, v_rnd,
        v_t1, v_val, v_t1,
        v_t2, v_val,
        v_t2,
        v_t2, v_t1,
        v_t1, v_t1,
        v_val, v_t0, v_t1,
        v_t2,
        v_val, v_t0, v_val,
        lbl, lbl,
        v_val, v_t0, lbl);
}

/* Helper: emit decoupled WD + update matching amdoss_opt_apply_update() (with CWD!).
 * v_w = weight (updated in place), v_upd = update direction (before lr),
 * v_delta = lr * v_upd, s_lr, s_wd, s_flags (bit 16 = CWD). Scratch: v_t0, v_t1. */
static void emit_apply_update_cwd(struct ops_sb *s, int v_w, int v_upd, int v_delta,
                                  int s_lr, int s_wd, int s_flags,
                                  int v_t0, int v_t1, const char *lbl) {
    ops_sb_add(s,
        "  s_and_b32 s40, s%d, 0x10000\n  s_cmp_eq_u32 s40, 0\n  s_cbranch_scc0 .L%s_cwd\n"
        "  ; Standard decoupled WD: w * (1 - lr*wd) - delta\n"
        "  v_mov_b32_e32 v%d, s%d\n  v_mul_f32_e32 v%d, s%d, v%d\n"
        "  v_sub_f32_e32 v%d, 1.0, v%d\n"
        "  v_mul_f32_e32 v%d, v%d, v%d\n"
        "  v_sub_f32_e32 v%d, v%d, v%d\n"
        "  s_branch .L%s_dn\n"
        ".L%s_cwd:\n"
        "  ; CWD: apply -lr*wd*w only when upd * w >= 0.0\n"
        "  v_mul_f32_e32 v%d, v%d, v%d\n" /* upd * w */
        "  v_cmp_le_f32_e32 vcc, 0, v%d\n" /* 0 <= upd * w */
        "  v_mov_b32_e32 v%d, s%d\n  v_mul_f32_e32 v%d, s%d, v%d\n" /* lr * wd */
        "  v_mul_f32_e32 v%d, v%d, v%d\n" /* lr * wd * w */
        "  v_cndmask_b32_e32 v%d, 0, v%d, vcc\n"
        "  v_sub_f32_e32 v%d, v%d, v%d\n"
        "  v_sub_f32_e32 v%d, v%d, v%d\n"
        ".L%s_dn:\n",
        s_flags, lbl,
        v_t0, s_lr, v_t0, s_wd, v_t0,
        v_t0, v_t0, v_w, v_w, v_t0, v_w, v_w, v_delta, lbl,
        lbl,
        v_t0, v_upd, v_w, v_t0,
        v_t1, s_lr, v_t1, s_wd, v_t1, v_t1, v_t1, v_w,
        v_t1, v_t1, v_w, v_w, v_t1, v_w, v_w, v_delta, lbl);
}

/* ---- Shared Kernarg for Elementwise / Quantized Optimizer Steps -------- */
struct ka_opt_elem {
    uint64_t param_va;
    uint64_t grad_va;
    uint64_t m_va;
    uint64_t v_va;
    uint64_t ms_va;
    uint64_t vs_va;
    uint64_t elem_offset;
    uint64_t key0; /* mix64(k) stream 0 (param SR) */
    uint64_t key1; /* mix64(k) stream 1 (m SR) */
    uint64_t key2; /* mix64(k) stream 2 (v SR) */
    uint32_t numel;
    uint32_t flags; /* bit0: p_bf16, bit1: g_bf16, bit2: sr, bit8: cautious, bit16: cwd, bit24: lion4bit */
    float lr;
    float beta1;
    float beta2;
    float eps;
    float wd;
    float b1h;          /* 1 / (1 - beta1^t) */
    float b2h;          /* 1 / (1 - beta2^t) */
    float inv_sqrt_bc2; /* sqrt(b2h) for ZIP-SR */
};

/* ---- 1. Bit-Exact AdamW (F32/BF16+SR, Cautious, CWD) ------------------- */
static char *gen_opt_adamw(void) {
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_opt_adamw\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 32\n  .sgprs 48\n  .kernarg_size 120\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* param, grad */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* m, v */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x30\n" /* elem_offset=s[12:13], key0=s[14:15] */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x50\n" /* numel=s16, flags=s17, lr=s18, b1=s19 */
        "  s_load_dwordx4 s[20:23], s[0:1], 0x60\n" /* b2=s20, eps=s21, wd=s22, b1h=s23 */
        "  s_load_dwordx2 s[24:25], s[0:1], 0x70\n" /* b2h=s24, inv_sqrt_bc2=s25 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshl_b32 s26, s2, 6\n  v_add_u32_e32 v1, s26, v0\n" /* local flat idx */
        "  v_cmp_gt_u32_e32 vcc, s16, v1\n  s_and_saveexec_b64 s[30:31], vcc\n"
        "  s_cbranch_execz .Ldone\n"
        "  ; Load param -> v2 (f32), grad -> v3 (f32), m -> v4, v -> v5\n"
        "  s_and_b32 s27, s17, 1\n  s_cmp_eq_u32 s27, 0\n  s_cbranch_scc0 .Lp16\n"
        "  v_lshlrev_b32_e32 v6, 2, v1\n  global_load_dword v2, v6, s[4:5]\n  s_branch .Lp_ok\n"
        ".Lp16:\n"
        "  v_lshlrev_b32_e32 v6, 1, v1\n  global_load_ushort v2, v6, s[4:5]\n"
        ".Lp_ok:\n"
        "  s_and_b32 s28, s17, 2\n  s_cmp_eq_u32 s28, 0\n  s_cbranch_scc0 .Lg16\n"
        "  v_lshlrev_b32_e32 v7, 2, v1\n  global_load_dword v3, v7, s[6:7]\n  s_branch .Lg_ok\n"
        ".Lg16:\n"
        "  v_lshlrev_b32_e32 v7, 1, v1\n  global_load_ushort v3, v7, s[6:7]\n"
        ".Lg_ok:\n"
        "  v_lshlrev_b32_e32 v8, 2, v1\n"
        "  global_load_dword v4, v8, s[8:9]\n  global_load_dword v5, v8, s[10:11]\n"
        "  s_waitcnt vmcnt(0)\n"
        "  s_cmp_eq_u32 s27, 0\n  s_cbranch_scc1 .Lp_f32\n  v_lshlrev_b32_e32 v2, 16, v2\n.Lp_f32:\n"
        "  s_cmp_eq_u32 s28, 0\n  s_cbranch_scc1 .Lg_f32\n  v_lshlrev_b32_e32 v3, 16, v3\n.Lg_f32:\n"
        "  ; m = b1*m + (1-b1)*g; v = b2*v + (1-b2)*g*g\n"
        "  v_mov_b32_e32 v9, 1.0\n  v_subrev_f32_e32 v9, s19, v9\n"
        "  v_mul_f32_e32 v4, s19, v4\n  v_fma_f32 v4, v9, v3, v4\n"
        "  v_mov_b32_e32 v10, 1.0\n  v_subrev_f32_e32 v10, s20, v10\n"
        "  v_mul_f32_e32 v11, v3, v3\n  v_mul_f32_e32 v5, s20, v5\n  v_fma_f32 v5, v10, v11, v5\n"
        "  global_store_dword v8, v4, s[8:9]\n  global_store_dword v8, v5, s[10:11]\n"
        "  ; upd = (m * b1h) / (sqrt(v * b2h) + eps)\n"
        "  v_mul_f32_e32 v12, s23, v4\n  v_mul_f32_e32 v13, s24, v5\n"
        "  v_sqrt_f32_e32 v13, v13\n  s_nop 0\n  v_add_f32_e32 v13, s21, v13\n"
        "  v_rcp_f32_e32 v13, v13\n  s_nop 0\n  v_mul_f32_e32 v12, v12, v13\n"
        "  ; Optional Cautious mask (flags & 0x100): mask = (upd * g > 0), rescale by 1 / max(mean(mask), 1e-8)\n"
        "  s_and_b32 s29, s17, 0x100\n  s_cmp_eq_u32 s29, 0\n  s_cbranch_scc1 .Lno_caut\n"
        "  v_mul_f32_e32 v14, v12, v3\n  v_cmp_lt_f32_e32 vcc, 0, v14\n"
        "  v_mov_b32_e32 v15, 1.0\n  v_cndmask_b32_e32 v15, 0, v15, vcc\n" /* mask f32 */
        "  v_mov_b32_e32 v16, v15\n");
    ops_emit_wave64_sum_f32(&s, 16, 32);
    ops_sb_add(&s,
        "  v_mov_b32_e32 v17, 1.0\n");
    ops_emit_wave64_sum_f32(&s, 17, 32);
    ops_sb_add(&s,
        "  v_rcp_f32_e32 v17, v17\n  s_nop 0\n  v_mul_f32_e32 v16, v16, v17\n"
        "  v_max_f32_e32 v16, 0x322bcc77, v16\n" /* max(mean, 1e-8) */
        "  v_rcp_f32_e32 v16, v16\n  s_nop 0\n"
        "  v_mul_f32_e32 v15, v15, v16\n  v_mul_f32_e32 v12, v12, v15\n"
        ".Lno_caut:\n"
        "  v_mul_f32_e32 v13, s18, v12\n"); /* delta = lr * upd */
    emit_apply_update_cwd(&s, 2, 12, 13, 18, 22, 17, 14, 15, "aw");
    ops_sb_add(&s,
        "  ; Write back param (F32 or BF16 RN/SR)\n"
        "  s_cmp_eq_u32 s27, 0\n  s_cbranch_scc0 .Lwb16\n"
        "  global_store_dword v6, v2, s[4:5]\n  s_branch .Lwt\n"
        ".Lwb16:\n"
        "  ; Global 64-bit idx = elem_offset + v1\n"
        "  v_mov_b32_e32 v19, s13\n"
        "  v_add_co_u32_e32 v18, vcc, s12, v1\n"
        "  v_addc_co_u32_e32 v19, vcc, 0, v19, vcc\n");
    ops_emit_splitmix64_u32(&s, 14, 15, 18, 19, 20, 21, 22, 23, 24, 25, 26);
    emit_f32_to_bf16_opt(&s, 2, 20, 17, 21, 22, 23, "aw_sr");
    ops_sb_add(&s,
        "  global_store_short v6, v2, s[4:5]\n"
        ".Lwt:\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 2. Bit-Exact Block-256 Sqrt-Companded 8-bit AdamW ----------------- */
static char *gen_opt_adamw8bit(void) {
    /* 1 wave64 per 256-param block (4 params per lane -> zero LDS, zero s_barrier!).
     * Exact sqrt-companded 8-bit moments + SplitMix64 SR on m (stream 1), v (stream 2),
     * and BF16+SR param writeback (stream 0), plus Cautious & CWD! */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_opt_adamw8bit\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 56\n  .sgprs 52\n  .kernarg_size 120\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* param, grad */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* m_q, v_q */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* m_s, v_s */
        "  s_load_dwordx4 s[28:31], s[0:1], 0x30\n" /* elem_off=s[28:29], key0=s[30:31] */
        "  s_load_dwordx4 s[32:35], s[0:1], 0x40\n" /* key1=s[32:33], key2=s[34:35] */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x50\n" /* numel=s16, flags=s17, lr=s18, b1=s19 */
        "  s_load_dwordx4 s[20:23], s[0:1], 0x60\n" /* b2=s20, eps=s21, wd=s22, b1h=s23 */
        "  s_load_dwordx2 s[24:25], s[0:1], 0x70\n" /* b2h=s24, inv_sqrt_bc2=s25 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; Load block scales m_s[blk] -> s26, v_s[blk] -> s27\n"
        "  s_lshl_b32 s36, s2, 2\n"
        "  s_load_dword s26, s[12:13], s36\n  s_load_dword s27, s[14:15], s36\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshl_b32 s37, s2, 8\n" /* blk * 256 */
        "  v_mov_b32_e32 v40, 0\n  v_mov_b32_e32 v41, 0\n" /* block absmax(m), max(v) */
        "  v_mov_b32_e32 v42, 0\n  v_mov_b32_e32 v43, 0\n" /* cautious mask sum, active count */
        "  s_and_b32 s38, s17, 1\n" /* p_bf16 */
        "  s_and_b32 s39, s17, 2\n");/* g_bf16 */
    /* Pass 1: for k = 0..3, load p[k], g[k], decode m[k], v[k], update moments ->
     * store p in v[4+k], g in v[8+k], m in v[12+k], v in v[16+k], upd in v[20+k]! */
    for (int k = 0; k < 4; ++k) {
        ops_sb_add(&s,
            "  s_add_u32 s41, s37, %d\n  v_add_u32_e32 v1, s41, v0\n"
            "  v_mov_b32_e32 v%d, 0\n  v_mov_b32_e32 v%d, 0\n"
            "  v_mov_b32_e32 v%d, 0\n  v_mov_b32_e32 v%d, 0\n  v_mov_b32_e32 v%d, 0\n"
            "  v_cmp_gt_u32_e32 vcc, s16, v1\n  s_and_saveexec_b64 s[42:43], vcc\n"
            "  s_cbranch_execz .Lk1_%d\n"
            "  s_cmp_eq_u32 s38, 0\n  s_cbranch_scc0 .Lp16_%d\n"
            "  v_lshlrev_b32_e32 v2, 2, v1\n  global_load_dword v%d, v2, s[4:5]\n  s_branch .Lp_ok_%d\n"
            ".Lp16_%d:\n  v_lshlrev_b32_e32 v2, 1, v1\n  global_load_ushort v%d, v2, s[4:5]\n"
            ".Lp_ok_%d:\n"
            "  s_cmp_eq_u32 s39, 0\n  s_cbranch_scc0 .Lg16_%d\n"
            "  v_lshlrev_b32_e32 v2, 2, v1\n  global_load_dword v%d, v2, s[6:7]\n  s_branch .Lg_ok_%d\n"
            ".Lg16_%d:\n  v_lshlrev_b32_e32 v2, 1, v1\n  global_load_ushort v%d, v2, s[6:7]\n"
            ".Lg_ok_%d:\n"
            "  global_load_sbyte v24, v1, s[8:9]\n  global_load_ubyte v25, v1, s[10:11]\n"
            "  s_waitcnt vmcnt(0)\n"
            "  s_cmp_eq_u32 s38, 0\n  s_cbranch_scc1 .Lpf_%d\n  v_lshlrev_b32_e32 v%d, 16, v%d\n.Lpf_%d:\n"
            "  s_cmp_eq_u32 s39, 0\n  s_cbranch_scc1 .Lgf_%d\n  v_lshlrev_b32_e32 v%d, 16, v%d\n.Lgf_%d:\n"
            "  ; Decode sqrt-companded 8-bit m (sign*ms*(q/127)^2) and v (vs*(q/255)^2, floored)\n"
            "  v_cvt_f32_i32_e32 v24, v24\n  v_mul_f32_e32 v24, 0x3c010204, v24\n" /* q / 127 */
            "  v_and_b32_e32 v26, 0x7fffffff, v24\n  v_mul_f32_e32 v24, v24, v26\n"
            "  v_mul_f32_e32 v%d, s26, v24\n"
            "  v_cvt_f32_u32_e32 v25, v25\n  v_mul_f32_e32 v25, 0x3b808081, v25\n" /* q / 255 */
            "  v_mul_f32_e32 v25, v25, v25\n  v_max_f32_e32 v25, 0x36810205, v25\n" /* Q8_V_FLOOR */
            "  v_mul_f32_e32 v%d, s27, v25\n"
            "  ; Update m, v\n"
            "  v_mov_b32_e32 v26, 1.0\n  v_subrev_f32_e32 v26, s19, v26\n"
            "  v_mul_f32_e32 v%d, s19, v%d\n  v_fma_f32 v%d, v26, v%d, v%d\n"
            "  v_mov_b32_e32 v26, 1.0\n  v_subrev_f32_e32 v26, s20, v26\n"
            "  v_mul_f32_e32 v27, v%d, v%d\n"
            "  v_mul_f32_e32 v%d, s20, v%d\n  v_fma_f32 v%d, v26, v27, v%d\n"
            "  ; upd = (m * b1h) / (sqrt(v * b2h) + eps)\n"
            "  v_mul_f32_e32 v26, s23, v%d\n  v_mul_f32_e32 v27, s24, v%d\n"
            "  v_sqrt_f32_e32 v27, v27\n  s_nop 0\n  v_add_f32_e32 v27, s21, v27\n"
            "  v_rcp_f32_e32 v27, v27\n  s_nop 0\n  v_mul_f32_e32 v%d, v26, v27\n"
            "  ; Track block absmax(m), max(v), cautious mask\n"
            "  v_and_b32_e32 v26, 0x7fffffff, v%d\n  v_max_f32_e32 v40, v40, v26\n"
            "  v_max_f32_e32 v41, v41, v%d\n"
            "  v_mul_f32_e32 v26, v%d, v%d\n  v_cmp_lt_f32_e32 vcc, 0, v26\n"
            "  v_mov_b32_e32 v26, 1.0\n  v_cndmask_b32_e32 v26, 0, v26, vcc\n  v_add_f32_e32 v42, v42, v26\n"
            "  v_add_f32_e32 v43, 1.0, v43\n"
            ".Lk1_%d:\n  s_mov_b64 exec, s[42:43]\n",
            k * 64, 4 + k, 8 + k, 12 + k, 16 + k, 20 + k, k,
            k, 4 + k, k, k, 4 + k, k,
            k, 8 + k, k, k, 8 + k, k,
            k, 4 + k, 4 + k, k, k, 8 + k, 8 + k, k,
            12 + k, 16 + k,
            12 + k, 12 + k, 12 + k, 8 + k, 12 + k,
            8 + k, 8 + k, 16 + k, 16 + k, 16 + k, 16 + k,
            12 + k, 16 + k, 20 + k,
            12 + k, 16 + k, 20 + k, 8 + k, k);
    }
    /* Wave64 reductions for block absmax(m), max(v), and cautious scale */
    ops_emit_wave64_max_f32(&s, 40, 44);
    ops_emit_wave64_max_f32(&s, 41, 44);
    ops_emit_wave64_sum_f32(&s, 42, 44);
    ops_emit_wave64_sum_f32(&s, 43, 44);
    ops_sb_add(&s,
        "  ; Store new scales m_s[blk], v_s[blk] from lane 0\n"
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n  s_and_saveexec_b64 s[42:43], vcc\n"
        "  v_mov_b32_e32 v2, s36\n"
        "  global_store_dword v2, v40, s[12:13]\n  global_store_dword v2, v41, s[14:15]\n"
        "  s_mov_b64 exec, s[42:43]\n"
        "  ; Prepare inv_ms = rcp(max(ms, 1e-30)), inv_vs = rcp(max(vs, 1e-30)), caut_scale\n"
        "  v_max_f32_e32 v44, 0x0d800000, v40\n  v_rcp_f32_e32 v44, v44\n"
        "  v_max_f32_e32 v45, 0x0d800000, v41\n  v_rcp_f32_e32 v45, v45\n"
        "  v_max_f32_e32 v43, 1.0, v43\n        v_rcp_f32_e32 v46, v43\n  s_nop 0\n"
        "  v_mul_f32_e32 v46, v42, v46\n        v_max_f32_e32 v46, 0x322bcc77, v46\n"
        "  v_rcp_f32_e32 v46, v46\n  s_nop 0\n"); /* v46 = cautious inv_mean */

    /* Pass 2: apply cautious + CWD + BF16+SR writeback AND SplitMix64 SR re-quantize m_q/v_q! */
    for (int k = 0; k < 4; ++k) {
        char lbl[32];
        snprintf(lbl, sizeof(lbl), "a8_%d", k);
        ops_sb_add(&s,
            "  s_add_u32 s41, s37, %d\n  v_add_u32_e32 v1, s41, v0\n"
            "  v_cmp_gt_u32_e32 vcc, s16, v1\n  s_and_saveexec_b64 s[42:43], vcc\n"
            "  s_cbranch_execz .Lk2_%d\n"
            "  ; Optional cautious mask on upd (v%d)\n"
            "  s_and_b32 s40, s17, 0x100\n  s_cmp_eq_u32 s40, 0\n  s_cbranch_scc1 .Lnc8_%d\n"
            "  v_mul_f32_e32 v24, v%d, v%d\n  v_cmp_lt_f32_e32 vcc, 0, v24\n"
            "  v_mul_f32_e32 v25, v%d, v46\n  v_cndmask_b32_e32 v%d, 0, v25, vcc\n"
            ".Lnc8_%d:\n"
            "  v_mul_f32_e32 v24, s18, v%d\n",
            k * 64, k, 20 + k, k, 20 + k, 8 + k, 20 + k, 20 + k, k, 20 + k);
        emit_apply_update_cwd(&s, 4 + k, 20 + k, 24, 18, 22, 17, 25, 26, lbl);
        ops_sb_add(&s,
            "  ; Global 64-bit idx = elem_offset + v1 -> v[28:29]\n"
            "  v_mov_b32_e32 v29, s29\n"
            "  v_add_co_u32_e32 v28, vcc, s28, v1\n"
            "  v_addc_co_u32_e32 v29, vcc, 0, v29, vcc\n"
            "  s_cmp_eq_u32 s38, 0\n  s_cbranch_scc0 .Lwb16_%d\n"
            "  v_lshlrev_b32_e32 v2, 2, v1\n  global_store_dword v2, v%d, s[4:5]\n  s_branch .Lqenc_%d\n"
            ".Lwb16_%d:\n",
            k, 4 + k, k, k);
        ops_emit_splitmix64_u32(&s, 30, 31, 28, 29, 30, 31, 32, 33, 34, 35, 36);
        emit_f32_to_bf16_opt(&s, 4 + k, 30, 17, 31, 32, 33, lbl);
        ops_sb_add(&s,
            "  v_lshlrev_b32_e32 v2, 1, v1\n  global_store_short v2, v%d, s[4:5]\n"
            ".Lqenc_%d:\n", 4 + k, k);
        /* Re-quantize m_q (stream 1) and v_q (stream 2) with exact SplitMix64 SR! */
        ops_emit_splitmix64_u32(&s, 32, 33, 28, 29, 30, 31, 32, 33, 34, 35, 36);
        ops_sb_add(&s,
            "  ; m_q = sign * clamp(floor(sqrt(|m|/ms)*127 + u), 0, 127)\n"
            "  v_lshrrev_b32_e32 v30, 8, v30\n  v_cvt_f32_u32_e32 v30, v30\n"
            "  v_mul_f32_e32 v30, 0x33800000, v30\n" /* / 16777216.0f */
            "  v_and_b32_e32 v31, 0x7fffffff, v%d\n  v_mul_f32_e32 v31, v31, v44\n"
            "  v_sqrt_f32_e32 v31, v31\n  s_nop 0\n"
            "  v_mul_f32_e32 v31, 0x42fe0000, v31\n" /* * 127.0f */
            "  v_add_f32_e32 v31, v31, v30\n  v_floor_f32_e32 v31, v31\n"
            "  v_max_f32_e32 v31, 0, v31\n  v_min_f32_e32 v31, 0x42fe0000, v31\n"
            "  v_cvt_i32_f32_e32 v31, v31\n"
            "  v_cmp_gt_f32_e32 vcc, 0, v%d\n  v_sub_u32_e32 v32, 0, v31\n" /* -q */
            "  v_cndmask_b32_e32 v31, v31, v32, vcc\n"
            "  global_store_byte v1, v31, s[8:9]\n",
            12 + k, 12 + k);
        ops_emit_splitmix64_u32(&s, 34, 35, 28, 29, 30, 31, 32, 33, 34, 35, 36);
        ops_sb_add(&s,
            "  ; v_q = clamp(floor(sqrt(v/vs)*255 + u), 0, 255)\n"
            "  v_lshrrev_b32_e32 v30, 8, v30\n  v_cvt_f32_u32_e32 v30, v30\n"
            "  v_mul_f32_e32 v30, 0x33800000, v30\n"
            "  v_max_f32_e32 v31, 0, v%d\n  v_mul_f32_e32 v31, v31, v45\n"
            "  v_sqrt_f32_e32 v31, v31\n  s_nop 0\n"
            "  v_mul_f32_e32 v31, 0x437f0000, v31\n" /* * 255.0f */
            "  v_add_f32_e32 v31, v31, v30\n  v_floor_f32_e32 v31, v31\n"
            "  v_max_f32_e32 v31, 0, v31\n  v_min_f32_e32 v31, 0x437f0000, v31\n"
            "  v_cvt_u32_f32_e32 v31, v31\n"
            "  global_store_byte v1, v31, s[10:11]\n"
            ".Lk2_%d:\n  s_mov_b64 exec, s[42:43]\n",
            16 + k, k);
    }
    ops_sb_add(&s, "  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* Emit LDS initialization of the exact 16-entry NF4 codebook at LDS[0..63]. */
static void emit_init_nf4_lds(struct ops_sb *s, int v_t0, int v_t1) {
    static const uint32_t nf4_bits[16] = {
        0xbf800000u, 0xbf323980u, 0xbf066b0bu, 0xbeca3186u,
        0xbe91a209u, 0xbe3d3247u, 0xbdba7961u, 0x00000000u,
        0x3da2fa60u, 0x3e24cab3u, 0x3e7c0472u, 0x3ead0280u,
        0x3ee1a5c1u, 0x3f10076au, 0x3f391378u, 0x3f800000u
    };
    ops_sb_add(s, "  v_cmp_eq_u32_e32 vcc, 0, v0\n  s_and_saveexec_b64 s[42:43], vcc\n");
    for (int i = 0; i < 16; ++i) {
        ops_sb_add(s,
            "  v_mov_b32_e32 v%d, %d\n  v_mov_b32_e32 v%d, 0x%08x\n  ds_write_b32 v%d, v%d\n",
            v_t0, i * 4, v_t1, nf4_bits[i], v_t0, v_t1);
    }
    ops_sb_add(s, "  s_mov_b64 exec, s[42:43]\n  s_waitcnt lgkmcnt(0)\n");
}

/* Emit exact nearest NF4 encode of v_x / v_absmax -> code 0..15 in v_code.
 * Reads LDS[0..63]. Scratch: v_xn, v_best, v_cur, v_addr, v_diff, s_loop. */
static void emit_nf4_encode(struct ops_sb *s, int v_x, int v_inv_absmax, int v_code,
                            int v_xn, int v_best, int v_cur, int v_addr, int v_diff,
                            int s_loop, const char *lbl) {
    ops_sb_add(s,
        "  v_mul_f32_e32 v%d, v%d, v%d\n"
        "  v_max_f32_e32 v%d, -1.0, v%d\n  v_min_f32_e32 v%d, 1.0, v%d\n"
        "  v_mov_b32_e32 v%d, 7\n  v_mov_b32_e32 v%d, 0x41200000\n" /* best_err = 10.0 */
        "  s_mov_b32 s%d, 0\n"
        ".L%s_nf:\n"
        "  s_cmp_lt_u32 s%d, 16\n  s_cbranch_scc0 .L%s_nfd\n"
        "  s_lshl_b32 s40, s%d, 2\n  v_mov_b32_e32 v%d, s40\n"
        "  ds_read_b32 v%d, v%d\n  s_waitcnt lgkmcnt(0)\n"
        "  v_sub_f32_e32 v%d, v%d, v%d\n  v_and_b32_e32 v%d, 0x7fffffff, v%d\n"
        "  v_cmp_le_f32_e32 vcc, v%d, v%d\n" /* diff <= best -> pick upper on tie matching ggml-opt-step.h */
        "  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n"
        "  v_mov_b32_e32 v%d, s%d\n"
        "  v_cndmask_b32_e32 v%d, v%d, v%d, vcc\n"
        "  s_add_u32 s%d, s%d, 1\n  s_branch .L%s_nf\n"
        ".L%s_nfd:\n",
        v_xn, v_x, v_inv_absmax, v_xn, v_xn, v_xn, v_xn,
        v_code, v_best, s_loop, lbl, s_loop, lbl,
        s_loop, v_addr, v_cur, v_addr,
        v_diff, v_xn, v_cur, v_diff, v_diff,
        v_diff, v_best,
        v_best, v_best, v_diff,
        v_cur, s_loop,
        v_code, v_code, v_cur,
        s_loop, s_loop, lbl, lbl);
}

/* ---- 3. Bit-Exact ZIP-SR 4-bit AdamW (arXiv:2610.12444) ---------------- */
static char *gen_opt_adamw4bit(void) {
    /* 1 wave64 per 256-param block: each lane owns 2 consecutive pairs = 4 params
     * (indices blk*256 + lane*4 + {0,1,2,3}) -> 2 packed bytes per lane! Zero races! */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_opt_adamw4bit\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 60\n  .sgprs 52\n  .lds 64\n  .kernarg_size 120\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* param, grad */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* m_q4, v_q4 */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* m_s, v_s */
        "  s_load_dwordx4 s[28:31], s[0:1], 0x30\n" /* elem_off, key0 */
        "  s_load_dwordx4 s[32:35], s[0:1], 0x40\n" /* key1, key2 */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x50\n" /* numel, flags, lr, b1 */
        "  s_load_dwordx4 s[20:23], s[0:1], 0x60\n" /* b2, eps, wd, b1h */
        "  s_load_dwordx2 s[24:25], s[0:1], 0x70\n" /* b2h, inv_sqrt_bc2 */
        "  s_waitcnt lgkmcnt(0)\n");
    emit_init_nf4_lds(&s, 2, 3);
    ops_sb_add(&s,
        "  s_lshl_b32 s36, s2, 2\n"
        "  s_load_dword s26, s[12:13], s36\n  s_load_dword s27, s[14:15], s36\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshl_b32 s37, s2, 8\n" /* blk * 256 */
        "  v_lshlrev_b32_e32 v48, 2, v0\n  v_add_u32_e32 v48, s37, v48\n" /* base elem = blk*256 + lane*4 */
        "  v_mov_b32_e32 v40, 0\n  v_mov_b32_e32 v41, 0\n"
        "  v_mov_b32_e32 v42, 0\n  v_mov_b32_e32 v43, 0\n"
        "  s_and_b32 s38, s17, 1\n  s_and_b32 s39, s17, 2\n");
    for (int k = 0; k < 4; ++k) {
        ops_sb_add(&s,
            "  v_add_u32_e32 v1, %d, v48\n"
            "  v_mov_b32_e32 v%d, 0\n  v_mov_b32_e32 v%d, 0\n"
            "  v_mov_b32_e32 v%d, 0\n  v_mov_b32_e32 v%d, 0\n  v_mov_b32_e32 v%d, 0\n"
            "  v_cmp_gt_u32_e32 vcc, s16, v1\n  s_and_saveexec_b64 s[42:43], vcc\n"
            "  s_cbranch_execz .Lz1_%d\n"
            "  s_cmp_eq_u32 s38, 0\n  s_cbranch_scc0 .Lzp16_%d\n"
            "  v_lshlrev_b32_e32 v2, 2, v1\n  global_load_dword v%d, v2, s[4:5]\n  s_branch .Lzpo_%d\n"
            ".Lzp16_%d:\n  v_lshlrev_b32_e32 v2, 1, v1\n  global_load_ushort v%d, v2, s[4:5]\n"
            ".Lzpo_%d:\n"
            "  s_cmp_eq_u32 s39, 0\n  s_cbranch_scc0 .Lzg16_%d\n"
            "  v_lshlrev_b32_e32 v2, 2, v1\n  global_load_dword v%d, v2, s[6:7]\n  s_branch .Lzgo_%d\n"
            ".Lzg16_%d:\n  v_lshlrev_b32_e32 v2, 1, v1\n  global_load_ushort v%d, v2, s[6:7]\n"
            ".Lzgo_%d:\n"
            "  v_lshrrev_b32_e32 v2, 1, v1\n"
            "  global_load_ubyte v24, v2, s[8:9]\n  global_load_ubyte v25, v2, s[10:11]\n"
            "  s_waitcnt vmcnt(0)\n"
            "  s_cmp_eq_u32 s38, 0\n  s_cbranch_scc1 .Lzpf_%d\n  v_lshlrev_b32_e32 v%d, 16, v%d\n.Lzpf_%d:\n"
            "  s_cmp_eq_u32 s39, 0\n  s_cbranch_scc1 .Lzgf_%d\n  v_lshlrev_b32_e32 v%d, 16, v%d\n.Lzgf_%d:\n"
            "  ; Extract 4-bit nibble (%s) for m (NF4) and v (quadratic 1/15)\n"
            "  %s\n"
            "  v_lshlrev_b32_e32 v24, 2, v24\n  ds_read_b32 v24, v24\n  s_waitcnt lgkmcnt(0)\n"
            "  v_mul_f32_e32 v%d, s26, v24\n"
            "  v_cvt_f32_u32_e32 v25, v25\n  v_mul_f32_e32 v25, 0x3d888889, v25\n" /* / 15.0f */
            "  v_mul_f32_e32 v25, v25, v25\n  v_mul_f32_e32 v%d, s27, v25\n"
            "  ; Update m, v\n"
            "  v_mov_b32_e32 v26, 1.0\n  v_subrev_f32_e32 v26, s19, v26\n"
            "  v_mul_f32_e32 v%d, s19, v%d\n  v_fma_f32 v%d, v26, v%d, v%d\n"
            "  v_mov_b32_e32 v26, 1.0\n  v_subrev_f32_e32 v26, s20, v26\n"
            "  v_mul_f32_e32 v27, v%d, v%d\n"
            "  v_mul_f32_e32 v%d, s20, v%d\n  v_fma_f32 v%d, v26, v27, v%d\n"
            "  v_mul_f32_e32 v26, s23, v%d\n  v_mul_f32_e32 v27, s24, v%d\n"
            "  v_sqrt_f32_e32 v27, v27\n  s_nop 0\n  v_add_f32_e32 v27, s21, v27\n"
            "  v_rcp_f32_e32 v27, v27\n  s_nop 0\n  v_mul_f32_e32 v%d, v26, v27\n"
            "  v_and_b32_e32 v26, 0x7fffffff, v%d\n  v_max_f32_e32 v40, v40, v26\n"
            "  v_max_f32_e32 v41, v41, v%d\n"
            "  v_mul_f32_e32 v26, v%d, v%d\n  v_cmp_lt_f32_e32 vcc, 0, v26\n"
            "  v_mov_b32_e32 v26, 1.0\n  v_cndmask_b32_e32 v26, 0, v26, vcc\n  v_add_f32_e32 v42, v42, v26\n"
            "  v_add_f32_e32 v43, 1.0, v43\n"
            ".Lz1_%d:\n  s_mov_b64 exec, s[42:43]\n",
            k, 4 + k, 8 + k, 12 + k, 16 + k, 20 + k, k,
            k, 4 + k, k, k, 4 + k, k,
            k, 8 + k, k, k, 8 + k, k,
            k, 4 + k, 4 + k, k, k, 8 + k, 8 + k, k,
            (k & 1) ? "hi" : "lo",
            (k & 1) ? "v_lshrrev_b32_e32 v24, 4, v24\n  v_lshrrev_b32_e32 v25, 4, v25"
                    : "v_and_b32_e32 v24, 15, v24\n  v_and_b32_e32 v25, 15, v25",
            12 + k, 16 + k,
            12 + k, 12 + k, 12 + k, 8 + k, 12 + k,
            8 + k, 8 + k, 16 + k, 16 + k, 16 + k, 16 + k,
            12 + k, 16 + k, 20 + k,
            12 + k, 16 + k, 20 + k, 8 + k, k);
    }
    ops_emit_wave64_max_f32(&s, 40, 44);
    ops_emit_wave64_max_f32(&s, 41, 44);
    ops_emit_wave64_sum_f32(&s, 42, 44);
    ops_emit_wave64_sum_f32(&s, 43, 44);
    ops_sb_add(&s,
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n  s_and_saveexec_b64 s[42:43], vcc\n"
        "  v_mov_b32_e32 v2, s36\n"
        "  global_store_dword v2, v40, s[12:13]\n  global_store_dword v2, v41, s[14:15]\n"
        "  s_mov_b64 exec, s[42:43]\n"
        "  v_max_f32_e32 v44, 0x0d800000, v40\n  v_rcp_f32_e32 v44, v44\n"
        "  v_max_f32_e32 v45, 0x0d800000, v41\n  v_rcp_f32_e32 v45, v45\n"
        "  v_max_f32_e32 v43, 1.0, v43\n        v_rcp_f32_e32 v46, v43\n  s_nop 0\n"
        "  v_mul_f32_e32 v46, v42, v46\n        v_max_f32_e32 v46, 0x322bcc77, v46\n"
        "  v_rcp_f32_e32 v46, v46\n  s_nop 0\n");

    /* Pass 2: update params (with Cautious + CWD + BF16+SR) + ZIP-SR encode 2 pairs/lane! */
    for (int k = 0; k < 4; ++k) {
        char lbl[32];
        snprintf(lbl, sizeof(lbl), "z4_%d", k);
        ops_sb_add(&s,
            "  v_add_u32_e32 v1, %d, v48\n"
            "  v_mov_b32_e32 v%d, 7\n  v_mov_b32_e32 v%d, 0\n" /* default NF4=7 (0.0), v4=0 */
            "  v_cmp_gt_u32_e32 vcc, s16, v1\n  s_and_saveexec_b64 s[42:43], vcc\n"
            "  s_cbranch_execz .Lz2_%d\n"
            "  s_and_b32 s40, s17, 0x100\n  s_cmp_eq_u32 s40, 0\n  s_cbranch_scc1 .Lznc_%d\n"
            "  v_mul_f32_e32 v24, v%d, v%d\n  v_cmp_lt_f32_e32 vcc, 0, v24\n"
            "  v_mul_f32_e32 v25, v%d, v46\n  v_cndmask_b32_e32 v%d, 0, v25, vcc\n"
            ".Lznc_%d:\n  v_mul_f32_e32 v24, s18, v%d\n",
            k, 50 + (k & 1), 52 + (k & 1), k, k, 20 + k, 8 + k, 20 + k, 20 + k, k, 20 + k);
        emit_apply_update_cwd(&s, 4 + k, 20 + k, 24, 18, 22, 17, 25, 26, lbl);
        ops_sb_add(&s,
            "  v_mov_b32_e32 v29, s29\n"
            "  v_add_co_u32_e32 v28, vcc, s28, v1\n"
            "  v_addc_co_u32_e32 v29, vcc, 0, v29, vcc\n"
            "  s_cmp_eq_u32 s38, 0\n  s_cbranch_scc0 .Lzwb16_%d\n"
            "  v_lshlrev_b32_e32 v2, 2, v1\n  global_store_dword v2, v%d, s[4:5]\n  s_branch .Lzenc_%d\n"
            ".Lzwb16_%d:\n", k, 4 + k, k, k);
        ops_emit_splitmix64_u32(&s, 30, 31, 28, 29, 30, 31, 32, 33, 34, 35, 36);
        emit_f32_to_bf16_opt(&s, 4 + k, 30, 17, 31, 32, 33, lbl);
        ops_sb_add(&s,
            "  v_lshlrev_b32_e32 v2, 1, v1\n  global_store_short v2, v%d, s[4:5]\n"
            ".Lzenc_%d:\n", 4 + k, k);
        /* NF4 encode m[k] -> v[50 + (k&1)] */
        emit_nf4_encode(&s, 12 + k, 44, 50 + (k & 1), 31, 32, 33, 34, 35, 45, lbl);
        /* Exact ZIP-SR preconditioner-space SR for v[k] -> v[52 + (k&1)]! */
        ops_emit_splitmix64_u32(&s, 34, 35, 28, 29, 30, 31, 32, 33, 34, 35, 36);
        ops_sb_add(&s,
            "  v_lshrrev_b32_e32 v30, 8, v30\n  v_cvt_f32_u32_e32 v30, v30\n"
            "  v_mul_f32_e32 v30, 0x33800000, v30\n" /* u in [0, 1) */
            "  v_max_f32_e32 v31, 0, v%d\n  v_mul_f32_e32 v32, v31, v45\n" /* vn = v / vmax */
            "  v_min_f32_e32 v32, 1.0, v32\n  v_sqrt_f32_e32 v32, v32\n  s_nop 0\n"
            "  v_mul_f32_e32 v32, 0x41700000, v32\n  v_floor_f32_e32 v32, v32\n" /* * 15.0f */
            "  v_cvt_u32_f32_e32 v32, v32\n  v_min_u32_e32 v32, 14, v32\n" /* k_lo in 0..14 */
            "  v_add_u32_e32 v33, 1, v32\n" /* k_hi */
            "  ; phi_lo = rcp((k_lo/15)*sqrt(vmax)*inv_sqrt_bc2 + eps)\n"
            "  v_sqrt_f32_e32 v34, v41\n  s_nop 0\n  v_mul_f32_e32 v34, s25, v34\n" /* sqrt(vmax)*inv_sqrt_bc2 */
            "  v_cvt_f32_u32_e32 v35, v32\n  v_mul_f32_e32 v35, 0x3d888889, v35\n"
            "  v_fma_f32 v35, v35, v34, s21\n  v_rcp_f32_e32 v35, v35\n  s_nop 0\n" /* phi_lo */
            "  v_cvt_f32_u32_e32 v36, v33\n  v_mul_f32_e32 v36, 0x3d888889, v36\n"
            "  v_fma_f32 v36, v36, v34, s21\n  v_rcp_f32_e32 v36, v36\n  s_nop 0\n" /* phi_hi */
            "  v_sqrt_f32_e32 v37, v31\n  s_nop 0\n"
            "  v_mul_f32_e32 v37, s25, v37\n  v_add_f32_e32 v37, s21, v37\n"
            "  v_rcp_f32_e32 v37, v37\n  s_nop 0\n" /* phi_v */
            "  v_sub_f32_e32 v38, v35, v36\n  v_sub_f32_e32 v39, v35, v37\n"
            "  v_max_f32_e32 v38, 0x0d800000, v38\n  v_rcp_f32_e32 v38, v38\n  s_nop 0\n"
            "  v_mul_f32_e32 v39, v39, v38\n  v_max_f32_e32 v39, 0, v39\n  v_min_f32_e32 v39, 1.0, v39\n"
            "  v_cmp_lt_f32_e32 vcc, v30, v39\n"
            "  v_cndmask_b32_e32 v%d, v32, v33, vcc\n"
            "  ; Boundary: v <= 0 -> 0; v >= vmax -> 15\n"
            "  v_cmp_lt_f32_e32 vcc, 0, v%d\n  v_cndmask_b32_e32 v%d, 0, v%d, vcc\n"
            "  v_mov_b32_e32 v38, 15\n  v_cmp_ge_f32_e32 vcc, v%d, v41\n  v_cndmask_b32_e32 v%d, v%d, v38, vcc\n"
            "  v_cmp_lt_f32_e32 vcc, 0x0d800000, v41\n  v_cndmask_b32_e32 v%d, 0, v%d, vcc\n"
            ".Lz2_%d:\n  s_mov_b64 exec, s[42:43]\n",
            16 + k, 52 + (k & 1), 16 + k, 52 + (k & 1), 52 + (k & 1),
            16 + k, 52 + (k & 1), 52 + (k & 1), 52 + (k & 1), 52 + (k & 1), k);
        if ((k & 1) == 1) {
            ops_sb_add(&s,
                "  ; Pack pair (k-1, k) into 1 byte and store at byte offset (base + k - 1) >> 1\n"
                "  v_add_u32_e32 v1, %d, v48\n"
                "  v_cmp_gt_u32_e32 vcc, s16, v1\n  s_and_saveexec_b64 s[42:43], vcc\n"
                "  v_lshlrev_b32_e32 v51, 4, v51\n  v_or_b32_e32 v50, v50, v51\n"
                "  v_lshlrev_b32_e32 v53, 4, v53\n  v_or_b32_e32 v52, v52, v53\n"
                "  v_lshrrev_b32_e32 v2, 1, v1\n"
                "  global_store_byte v2, v50, s[8:9]\n  global_store_byte v2, v52, s[10:11]\n"
                "  s_mov_b64 exec, s[42:43]\n",
                k - 1);
        }
    }
    ops_sb_add(&s, "  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 4. Bit-Exact 8-bit & 4-bit Lion (Cautious, CWD, BF16+SR) ---------- */
static char *gen_opt_lion_q(void) {
    /* 1 wave64 per 256-param block (4 consecutive params per lane).
     * flags bit 24 = 0 -> LION8BIT (sqrt-companded 8-bit SR); bit 24 = 1 -> LION4BIT (NF4). */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_opt_lion_q\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 56\n  .sgprs 52\n  .lds 64\n  .kernarg_size 120\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* param, grad */
        "  s_load_dwordx2 s[8:9], s[0:1], 0x10\n"   /* m_q */
        "  s_load_dwordx2 s[12:13], s[0:1], 0x20\n" /* m_s */
        "  s_load_dwordx4 s[28:31], s[0:1], 0x30\n" /* elem_off, key0 */
        "  s_load_dwordx2 s[32:33], s[0:1], 0x40\n" /* key1 */
        "  s_load_dwordx4 s[16:19], s[0:1], 0x50\n" /* numel, flags, lr, b1 */
        "  s_load_dwordx4 s[20:23], s[0:1], 0x60\n" /* b2, eps, wd */
        "  s_waitcnt lgkmcnt(0)\n");
    emit_init_nf4_lds(&s, 2, 3);
    ops_sb_add(&s,
        "  s_lshl_b32 s36, s2, 2\n  s_load_dword s26, s[12:13], s36\n  s_waitcnt lgkmcnt(0)\n"
        "  s_lshl_b32 s37, s2, 8\n"
        "  v_lshlrev_b32_e32 v48, 2, v0\n  v_add_u32_e32 v48, s37, v48\n"
        "  v_mov_b32_e32 v40, 0\n  v_mov_b32_e32 v42, 0\n  v_mov_b32_e32 v43, 0\n"
        "  s_and_b32 s38, s17, 1\n  s_and_b32 s39, s17, 2\n  s_lshr_b32 s27, s17, 24\n  s_and_b32 s27, s27, 1\n");
    for (int k = 0; k < 4; ++k) {
        ops_sb_add(&s,
            "  v_add_u32_e32 v1, %d, v48\n"
            "  v_mov_b32_e32 v%d, 0\n  v_mov_b32_e32 v%d, 0\n  v_mov_b32_e32 v%d, 0\n  v_mov_b32_e32 v%d, 0\n"
            "  v_cmp_gt_u32_e32 vcc, s16, v1\n  s_and_saveexec_b64 s[42:43], vcc\n"
            "  s_cbranch_execz .Ll1_%d\n"
            "  s_cmp_eq_u32 s38, 0\n  s_cbranch_scc0 .Llp16_%d\n"
            "  v_lshlrev_b32_e32 v2, 2, v1\n  global_load_dword v%d, v2, s[4:5]\n  s_branch .Llpo_%d\n"
            ".Llp16_%d:\n  v_lshlrev_b32_e32 v2, 1, v1\n  global_load_ushort v%d, v2, s[4:5]\n"
            ".Llpo_%d:\n"
            "  s_cmp_eq_u32 s39, 0\n  s_cbranch_scc0 .Llg16_%d\n"
            "  v_lshlrev_b32_e32 v2, 2, v1\n  global_load_dword v%d, v2, s[6:7]\n  s_branch .Llgo_%d\n"
            ".Llg16_%d:\n  v_lshlrev_b32_e32 v2, 1, v1\n  global_load_ushort v%d, v2, s[6:7]\n"
            ".Llgo_%d:\n"
            "  s_cmp_eq_u32 s27, 0\n  s_cbranch_scc0 .Llm4_%d\n"
            "  global_load_sbyte v24, v1, s[8:9]\n  s_waitcnt vmcnt(0)\n"
            "  v_cvt_f32_i32_e32 v24, v24\n  v_mul_f32_e32 v24, 0x3c010204, v24\n"
            "  v_and_b32_e32 v25, 0x7fffffff, v24\n  v_mul_f32_e32 v24, v24, v25\n"
            "  v_mul_f32_e32 v%d, s26, v24\n  s_branch .Llmd_%d\n"
            ".Llm4_%d:\n"
            "  v_lshrrev_b32_e32 v2, 1, v1\n  global_load_ubyte v24, v2, s[8:9]\n  s_waitcnt vmcnt(0)\n"
            "  %s\n  v_lshlrev_b32_e32 v24, 2, v24\n  ds_read_b32 v24, v24\n  s_waitcnt lgkmcnt(0)\n"
            "  v_mul_f32_e32 v%d, s26, v24\n"
            ".Llmd_%d:\n"
            "  s_cmp_eq_u32 s38, 0\n  s_cbranch_scc1 .Llpf_%d\n  v_lshlrev_b32_e32 v%d, 16, v%d\n.Llpf_%d:\n"
            "  s_cmp_eq_u32 s39, 0\n  s_cbranch_scc1 .Llgf_%d\n  v_lshlrev_b32_e32 v%d, 16, v%d\n.Llgf_%d:\n"
            "  ; upd = sign(b1*m + (1-b1)*g); m_new = b2*m + (1-b2)*g\n"
            "  v_mov_b32_e32 v25, 1.0\n  v_subrev_f32_e32 v25, s19, v25\n"
            "  v_mul_f32_e32 v26, s19, v%d\n  v_fma_f32 v26, v25, v%d, v26\n"
            "  v_mov_b32_e32 v27, 1.0\n  v_cmp_lt_f32_e32 vcc, 0, v26\n  v_cndmask_b32_e32 v%d, 0, v27, vcc\n"
            "  v_mov_b32_e32 v27, -1.0\n  v_cmp_gt_f32_e32 vcc, 0, v26\n  v_cndmask_b32_e32 v%d, v%d, v27, vcc\n"
            "  v_mov_b32_e32 v25, 1.0\n  v_subrev_f32_e32 v25, s20, v25\n"
            "  v_mul_f32_e32 v%d, s20, v%d\n  v_fma_f32 v%d, v25, v%d, v%d\n"
            "  v_and_b32_e32 v26, 0x7fffffff, v%d\n  v_max_f32_e32 v40, v40, v26\n"
            "  v_mul_f32_e32 v26, v%d, v%d\n  v_cmp_lt_f32_e32 vcc, 0, v26\n"
            "  v_mov_b32_e32 v26, 1.0\n  v_cndmask_b32_e32 v26, 0, v26, vcc\n  v_add_f32_e32 v42, v42, v26\n"
            "  v_add_f32_e32 v43, 1.0, v43\n"
            ".Ll1_%d:\n  s_mov_b64 exec, s[42:43]\n",
            k, 4 + k, 8 + k, 12 + k, 20 + k, k,
            k, 4 + k, k, k, 4 + k, k,
            k, 8 + k, k, k, 8 + k, k,
            k, 12 + k, k, k,
            (k & 1) ? "v_lshrrev_b32_e32 v24, 4, v24" : "v_and_b32_e32 v24, 15, v24",
            12 + k, k,
            k, 4 + k, 4 + k, k, k, 8 + k, 8 + k, k,
            12 + k, 8 + k, 20 + k, 20 + k, 20 + k,
            12 + k, 12 + k, 12 + k, 8 + k, 12 + k,
            12 + k, 20 + k, 8 + k, k);
    }
    ops_emit_wave64_max_f32(&s, 40, 44);
    ops_emit_wave64_sum_f32(&s, 42, 44);
    ops_emit_wave64_sum_f32(&s, 43, 44);
    ops_sb_add(&s,
        "  v_cmp_eq_u32_e32 vcc, 0, v0\n  s_and_saveexec_b64 s[42:43], vcc\n"
        "  v_mov_b32_e32 v2, s36\n  global_store_dword v2, v40, s[12:13]\n"
        "  s_mov_b64 exec, s[42:43]\n"
        "  v_max_f32_e32 v44, 0x0d800000, v40\n  v_rcp_f32_e32 v44, v44\n"
        "  v_max_f32_e32 v43, 1.0, v43\n        v_rcp_f32_e32 v46, v43\n  s_nop 0\n"
        "  v_mul_f32_e32 v46, v42, v46\n        v_max_f32_e32 v46, 0x322bcc77, v46\n"
        "  v_rcp_f32_e32 v46, v46\n  s_nop 0\n");

    for (int k = 0; k < 4; ++k) {
        char lbl[32];
        snprintf(lbl, sizeof(lbl), "ln_%d", k);
        ops_sb_add(&s,
            "  v_add_u32_e32 v1, %d, v48\n  v_mov_b32_e32 v%d, 7\n"
            "  v_cmp_gt_u32_e32 vcc, s16, v1\n  s_and_saveexec_b64 s[42:43], vcc\n"
            "  s_cbranch_execz .Ll2_%d\n"
            "  s_and_b32 s40, s17, 0x100\n  s_cmp_eq_u32 s40, 0\n  s_cbranch_scc1 .Llnc_%d\n"
            "  v_mul_f32_e32 v24, v%d, v%d\n  v_cmp_lt_f32_e32 vcc, 0, v24\n"
            "  v_mul_f32_e32 v25, v%d, v46\n  v_cndmask_b32_e32 v%d, 0, v25, vcc\n"
            ".Llnc_%d:\n  v_mul_f32_e32 v24, s18, v%d\n",
            k, 50 + (k & 1), k, k, 20 + k, 8 + k, 20 + k, 20 + k, k, 20 + k);
        emit_apply_update_cwd(&s, 4 + k, 20 + k, 24, 18, 22, 17, 25, 26, lbl);
        ops_sb_add(&s,
            "  v_mov_b32_e32 v29, s29\n  v_add_co_u32_e32 v28, vcc, s28, v1\n  v_addc_co_u32_e32 v29, vcc, 0, v29, vcc\n"
            "  s_cmp_eq_u32 s38, 0\n  s_cbranch_scc0 .Llwb16_%d\n"
            "  v_lshlrev_b32_e32 v2, 2, v1\n  global_store_dword v2, v%d, s[4:5]\n  s_branch .Llq_%d\n"
            ".Llwb16_%d:\n", k, 4 + k, k, k);
        ops_emit_splitmix64_u32(&s, 30, 31, 28, 29, 30, 31, 32, 33, 34, 35, 36);
        emit_f32_to_bf16_opt(&s, 4 + k, 30, 17, 31, 32, 33, lbl);
        ops_sb_add(&s,
            "  v_lshlrev_b32_e32 v2, 1, v1\n  global_store_short v2, v%d, s[4:5]\n"
            ".Llq_%d:\n"
            "  s_cmp_eq_u32 s27, 0\n  s_cbranch_scc0 .Llq4_%d\n", 4 + k, k, k);
        ops_emit_splitmix64_u32(&s, 32, 33, 28, 29, 30, 31, 32, 33, 34, 35, 36);
        ops_sb_add(&s,
            "  v_lshrrev_b32_e32 v30, 8, v30\n  v_cvt_f32_u32_e32 v30, v30\n"
            "  v_mul_f32_e32 v30, 0x33800000, v30\n"
            "  v_and_b32_e32 v31, 0x7fffffff, v%d\n  v_mul_f32_e32 v31, v31, v44\n"
            "  v_sqrt_f32_e32 v31, v31\n  s_nop 0\n"
            "  v_mul_f32_e32 v31, 0x42fe0000, v31\n  v_add_f32_e32 v31, v31, v30\n"
            "  v_floor_f32_e32 v31, v31\n  v_max_f32_e32 v31, 0, v31\n"
            "  v_min_f32_e32 v31, 0x42fe0000, v31\n  v_cvt_i32_f32_e32 v31, v31\n"
            "  v_cmp_gt_f32_e32 vcc, 0, v%d\n  v_sub_u32_e32 v32, 0, v31\n"
            "  v_cndmask_b32_e32 v31, v31, v32, vcc\n"
            "  global_store_byte v1, v31, s[8:9]\n  s_branch .Ll2_%d\n"
            ".Llq4_%d:\n", 12 + k, 12 + k, k, k);
        emit_nf4_encode(&s, 12 + k, 44, 50 + (k & 1), 31, 32, 33, 34, 35, 45, lbl);
        ops_sb_add(&s, ".Ll2_%d:\n  s_mov_b64 exec, s[42:43]\n", k);
        if ((k & 1) == 1) {
            ops_sb_add(&s,
                "  s_cmp_eq_u32 s27, 0\n  s_cbranch_scc1 .Llp4_%d\n"
                "  v_add_u32_e32 v1, %d, v48\n"
                "  v_cmp_gt_u32_e32 vcc, s16, v1\n  s_and_saveexec_b64 s[42:43], vcc\n"
                "  v_lshlrev_b32_e32 v51, 4, v51\n  v_or_b32_e32 v50, v50, v51\n"
                "  v_lshrrev_b32_e32 v2, 1, v1\n  global_store_byte v2, v50, s[8:9]\n"
                "  s_mov_b64 exec, s[42:43]\n.Llp4_%d:\n", k, k - 1, k);
        }
    }
    ops_sb_add(&s, "  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* ---- 5. Polar Express Gram Newton-Schulz Matrix Rules (Muon / Dion3) --- */
struct ka_muon_mom {
    uint64_t grad_va, mom_va, x_va;
    uint32_t slices, slice_elems, flags; /* bit0: g_bf16, bit1: normuon_ema */
    float beta1;
};

static char *gen_opt_muon_mom(void) {
    /* Grid = {slices, 1, 1}, WG = {64, 1, 1}: updates M = b1*M + (normuon ? (1-b1) : 1)*G,
     * computes slice Frobenius norm ||M||_F, and writes normalized X = M / (||M||_F + 1e-7)! */
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_opt_muon_mom\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 16\n  .sgprs 32\n  .kernarg_size 40\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* grad, mom */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* x=s[8:9], slices=s10, slice_elems=s11 */
        "  s_load_dwordx2 s[12:13], s[0:1], 0x20\n" /* flags=s12, b1=s13 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  ; Advance mom, x (F32) and grad (F32 or BF16) to slice s2\n"
        "  s_lshl_b32 s14, s11, 2\n"
        "  s_mul_i32 s16, s2, s14\n  s_mul_hi_u32 s17, s2, s14\n"
        "  s_add_u32 s6, s6, s16\n  s_addc_u32 s7, s7, s17\n"
        "  s_add_u32 s8, s8, s16\n  s_addc_u32 s9, s9, s17\n"
        "  s_and_b32 s15, s12, 1\n  s_cmp_eq_u32 s15, 0\n  s_cbranch_scc0 .Lg16\n"
        "  s_add_u32 s4, s4, s16\n  s_addc_u32 s5, s5, s17\n  s_branch .Lg_ok\n"
        ".Lg16:\n"
        "  s_lshl_b32 s18, s11, 1\n  s_mul_i32 s16, s2, s18\n  s_mul_hi_u32 s17, s2, s18\n"
        "  s_add_u32 s4, s4, s16\n  s_addc_u32 s5, s5, s17\n"
        ".Lg_ok:\n"
        "  v_mov_b32_e32 v10, 1.0\n" /* g_scale = 1.0 (MeqMuon/Dion3) or 1-b1 (NorMuon) */
        "  s_and_b32 s18, s12, 2\n  s_cmp_eq_u32 s18, 0\n  s_cbranch_scc1 .Lgs_ok\n"
        "  v_subrev_f32_e32 v10, s13, v10\n"
        ".Lgs_ok:\n"
        "  v_mov_b32_e32 v1, 0\n  v_mov_b32_e32 v2, v0\n"
        ".Llp1:\n"
        "  v_cmp_gt_u32_e32 vcc, s11, v2\n  s_and_saveexec_b64 s[20:21], vcc\n"
        "  s_cbranch_execz .Ldn1\n"
        "  v_lshlrev_b32_e32 v3, 2, v2\n  global_load_dword v4, v3, s[6:7]\n"
        "  s_cmp_eq_u32 s15, 0\n  s_cbranch_scc0 .Ll16\n"
        "  global_load_dword v5, v3, s[4:5]\n  s_waitcnt vmcnt(0)\n  s_branch .Llu\n"
        ".Ll16:\n  v_lshlrev_b32_e32 v6, 1, v2\n  global_load_ushort v5, v6, s[4:5]\n"
        "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v5, 16, v5\n"
        ".Llu:\n"
        "  v_mul_f32_e32 v4, s13, v4\n  v_fma_f32 v4, v10, v5, v4\n"
        "  global_store_dword v3, v4, s[6:7]\n  v_fma_f32 v1, v4, v4, v1\n"
        "  s_mov_b64 exec, s[20:21]\n  v_add_u32_e32 v2, 64, v2\n  s_branch .Llp1\n"
        ".Ldn1:\n  s_mov_b64 exec, s[20:21]\n  s_waitcnt vmcnt(0)\n");
    ops_emit_wave64_sum_f32(&s, 1, 22);
    ops_sb_add(&s,
        "  v_sqrt_f32_e32 v1, v1\n  s_nop 0\n  v_add_f32_e32 v1, 0x33d6bf95, v1\n" /* + 1e-7 */
        "  v_rcp_f32_e32 v1, v1\n  s_nop 0\n"
        "  v_mov_b32_e32 v2, v0\n"
        ".Llp2:\n"
        "  v_cmp_gt_u32_e32 vcc, s11, v2\n  s_and_saveexec_b64 s[20:21], vcc\n"
        "  s_cbranch_execz .Ldone\n"
        "  v_lshlrev_b32_e32 v3, 2, v2\n  global_load_dword v4, v3, s[6:7]\n  s_waitcnt vmcnt(0)\n"
        "  v_mul_f32_e32 v4, v4, v1\n  global_store_dword v3, v4, s[8:9]\n"
        "  s_mov_b64 exec, s[20:21]\n  v_add_u32_e32 v2, 64, v2\n  s_branch .Llp2\n"
        ".Ldone:\n  s_mov_b64 exec, s[20:21]\n  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

struct ka_mat_gemm_f32 {
    uint64_t a_va, b_va, c_va;
    uint32_t slices, m, n, k, flags; /* bit0: trans_a, bit1: trans_b */
};

static const char k_mat_gemm_f32_src[] =
    ".target gfx942\n.kernel ops_opt_mat_gemm_f32\n"
    "  .wave64\n  .workgroup_id x y z\n"
    "  .vgprs 16\n  .sgprs 40\n  .kernarg_size 48\n  .max_workgroup_size 256\n"
    "  s_mov_b32 s30, s2\n  s_mov_b32 s31, s3\n  s_mov_b32 s32, s4\n" /* bx, by, slice */
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* A, B */
    "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* C, slices, M */
    "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* N=s12, K=s13, flags=s14 */
    "  s_waitcnt lgkmcnt(0)\n"
    "  ; Advance A, B, C to slice s32\n"
    "  s_mul_i32 s16, s11, s13\n  s_lshl_b32 s16, s16, 2\n" /* A slice bytes */
    "  s_mul_i32 s17, s32, s16\n  s_mul_hi_u32 s18, s32, s16\n"
    "  s_add_u32 s4, s4, s17\n  s_addc_u32 s5, s5, s18\n"
    "  s_mul_i32 s16, s13, s12\n  s_lshl_b32 s16, s16, 2\n" /* B slice bytes */
    "  s_mul_i32 s17, s32, s16\n  s_mul_hi_u32 s18, s32, s16\n"
    "  s_add_u32 s6, s6, s17\n  s_addc_u32 s7, s7, s18\n"
    "  s_mul_i32 s16, s11, s12\n  s_lshl_b32 s16, s16, 2\n" /* C slice bytes */
    "  s_mul_i32 s17, s32, s16\n  s_mul_hi_u32 s18, s32, s16\n"
    "  s_add_u32 s8, s8, s17\n  s_addc_u32 s9, s9, s18\n"
    "  v_lshrrev_b32_e32 v1, 4, v0\n  v_and_b32_e32 v2, 15, v0\n"
    "  s_lshl_b32 s19, s31, 4\n  s_lshl_b32 s20, s30, 4\n"
    "  v_add_u32_e32 v1, s19, v1\n  v_add_u32_e32 v2, s20, v2\n"
    "  v_cmp_gt_u32_e32 vcc, s11, v1\n  s_and_saveexec_b64 s[22:23], vcc\n"
    "  v_cmp_gt_u32_e32 vcc, s12, v2\n  s_and_b64 exec, exec, vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  s_and_b32 s24, s14, 1\n  s_cmp_eq_u32 s24, 0\n  s_cbranch_scc0 .Lat\n"
    "  v_mov_b32_e32 v10, s13\n  v_mul_lo_u32 v3, v1, v10\n  s_mov_b32 s25, 4\n  s_branch .Laok\n"
    ".Lat:\n  v_mov_b32_e32 v3, v1\n  s_lshl_b32 s25, s11, 2\n"
    ".Laok:\n  v_lshlrev_b32_e32 v3, 2, v3\n"
    "  s_and_b32 s24, s14, 2\n  s_cmp_eq_u32 s24, 0\n  s_cbranch_scc0 .Lbt\n"
    "  v_mov_b32_e32 v4, v2\n  s_lshl_b32 s26, s12, 2\n  s_branch .Lbok\n"
    ".Lbt:\n  v_mov_b32_e32 v10, s13\n  v_mul_lo_u32 v4, v2, v10\n  s_mov_b32 s26, 4\n"
    ".Lbok:\n  v_lshlrev_b32_e32 v4, 2, v4\n"
    "  v_mov_b32_e32 v5, 0\n  s_mov_b32 s27, 0\n"
    ".Lkl:\n  s_cmp_lt_u32 s27, s13\n  s_cbranch_scc0 .Lkd\n"
    "  global_load_dword v6, v3, s[4:5]\n  global_load_dword v7, v4, s[6:7]\n"
    "  s_waitcnt vmcnt(0)\n  v_fma_f32 v5, v6, v7, v5\n"
    "  v_add_u32_e32 v3, s25, v3\n  v_add_u32_e32 v4, s26, v4\n"
    "  s_add_u32 s27, s27, 1\n  s_branch .Lkl\n"
    ".Lkd:\n  v_mov_b32_e32 v10, s12\n  v_mul_lo_u32 v8, v1, v10\n"
    "  v_add_u32_e32 v8, v8, v2\n  v_lshlrev_b32_e32 v8, 2, v8\n"
    "  global_store_dword v8, v5, s[8:9]\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

static char *gen_mat_gemm_f32_mfma(void) {
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_opt_mat_gemm_f32_mfma\n"
        "  .wave64\n  .workgroup_id x y z\n"
        "  .vgprs 48\n  .accvgprs 16\n  .sgprs 48\n  .lds 8192\n"
        "  .kernarg_size 48\n  .max_workgroup_size 256\n"
        "  s_mov_b32 s30, s2\n  s_mov_b32 s31, s3\n  s_mov_b32 s32, s4\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n"
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_mul_i32 s16, s11, s13\n  s_lshl_b32 s16, s16, 2\n"
        "  s_mul_i32 s17, s32, s16\n  s_mul_hi_u32 s18, s32, s16\n"
        "  s_add_u32 s4, s4, s17\n    s_addc_u32 s5, s5, s18\n"
        "  s_mul_i32 s16, s13, s12\n  s_lshl_b32 s16, s16, 2\n"
        "  s_mul_i32 s17, s32, s16\n  s_mul_hi_u32 s18, s32, s16\n"
        "  s_add_u32 s6, s6, s17\n    s_addc_u32 s7, s7, s18\n"
        "  s_mul_i32 s16, s11, s12\n  s_lshl_b32 s16, s16, 2\n"
        "  s_mul_i32 s17, s32, s16\n  s_mul_hi_u32 s18, s32, s16\n"
        "  s_add_u32 s8, s8, s17\n    s_addc_u32 s9, s9, s18\n"
        "  s_lshl_b32 s19, s31, 6\n  s_lshl_b32 s20, s30, 6\n"
        "  s_lshl_b32 s21, s13, 2\n"
        "  s_and_b32 s33, s14, 1\n"
        "  s_lshr_b32 s34, s14, 1\n  s_and_b32 s34, s34, 1\n"
        "  v_lshrrev_b32_e32 v1, 2, v0\n"
        "  v_and_b32_e32 v2, 3, v0\n  v_lshlrev_b32_e32 v2, 4, v2\n"
        "  v_lshlrev_b32_e32 v4, 6, v1\n  v_add_u32_e32 v4, v4, v2\n"
        "  v_lshrrev_b32_e32 v32, 4, v0\n"
        "  v_and_b32_e32 v33, 15, v0\n  v_lshlrev_b32_e32 v33, 2, v33\n"
        "  v_lshlrev_b32_e32 v34, 2, v33\n"
        "  v_lshlrev_b32_e32 v35, 6, v33\n  v_lshlrev_b32_e32 v36, 2, v32\n"
        "  v_add_u32_e32 v35, v35, v36\n");
    ops_sb_add(&s,
        "  s_cmp_eq_u32 s33, 0\n  s_cbranch_scc0 .La_tr\n"
        "  s_mul_i32 s22, s19, s21\n  s_mul_hi_u32 s23, s19, s21\n"
        "  s_add_u32 s4, s4, s22\n    s_addc_u32 s5, s5, s23\n"
        "  v_mov_b32_e32 v3, s21\n  v_mul_lo_u32 v3, v1, v3\n  v_add_u32_e32 v3, v3, v2\n"
        "  s_mov_b32 s35, 64\n  s_branch .La_dn\n"
        ".La_tr:\n"
        "  s_lshl_b32 s22, s19, 2\n  s_add_u32 s4, s4, s22\n  s_addc_u32 s5, s5, 0\n"
        "  s_lshl_b32 s22, s11, 2\n"
        "  v_mov_b32_e32 v3, s22\n  v_mul_lo_u32 v3, v32, v3\n  v_add_u32_e32 v3, v3, v34\n"
        "  s_lshl_b32 s35, s11, 6\n"
        ".La_dn:\n"
        "  s_cmp_eq_u32 s34, 0\n  s_cbranch_scc1 .Lb_nn\n"
        "  s_mul_i32 s22, s20, s21\n  s_mul_hi_u32 s23, s20, s21\n"
        "  s_add_u32 s6, s6, s22\n    s_addc_u32 s7, s7, s23\n"
        "  v_mov_b32_e32 v37, s21\n  v_mul_lo_u32 v37, v1, v37\n  v_add_u32_e32 v37, v37, v2\n"
        "  s_mov_b32 s36, 64\n  s_branch .Lb_dn\n"
        ".Lb_nn:\n"
        "  s_lshl_b32 s22, s20, 2\n  s_add_u32 s6, s6, s22\n  s_addc_u32 s7, s7, 0\n"
        "  s_lshl_b32 s22, s12, 2\n"
        "  v_mov_b32_e32 v37, s22\n  v_mul_lo_u32 v37, v32, v37\n  v_add_u32_e32 v37, v37, v34\n"
        "  s_lshl_b32 s36, s12, 6\n"
        ".Lb_dn:\n"
        "  v_and_b32_e32 v5, 15, v0\n  v_lshlrev_b32_e32 v5, 6, v5\n"
        "  v_and_b32_e32 v6, 63, v0\n  v_lshrrev_b32_e32 v6, 4, v6\n  v_lshlrev_b32_e32 v6, 2, v6\n"
        "  v_add_u32_e32 v5, v5, v6\n"
        "  v_lshrrev_b32_e32 v7, 7, v0\n  v_lshlrev_b32_e32 v7, 11, v7\n"
        "  v_add_u32_e32 v8, v5, v7\n"
        "  v_lshrrev_b32_e32 v7, 6, v0\n  v_and_b32_e32 v7, 1, v7\n  v_lshlrev_b32_e32 v7, 11, v7\n"
        "  v_add_u32_e32 v9, v5, v7\n  v_add_u32_e32 v9, 4096, v9\n");
    for (int a = 0; a < 16; ++a) ops_sb_add(&s, "  v_accvgpr_write_b32 a%d, 0\n", a);
    ops_sb_add(&s,
        "  s_lshr_b32 s24, s13, 4\n"
        ".Lkloop:\n"
        "  s_cmp_eq_u32 s24, 0\n  s_cbranch_scc1 .Lkdone\n"
        "  global_load_dwordx4 v[10:13], v3, s[4:5]\n"
        "  global_load_dwordx4 v[20:23], v37, s[6:7]\n"
        "  s_add_u32 s4, s4, s35\n  s_addc_u32 s5, s5, 0\n"
        "  s_add_u32 s6, s6, s36\n  s_addc_u32 s7, s7, 0\n"
        "  s_waitcnt vmcnt(0)\n"
        "  s_cmp_eq_u32 s33, 0\n  s_cbranch_scc0 .Lwa_tr\n"
        "  ds_write_b128 v4, v[10:13] offset:0\n  s_branch .Lwa_dn\n"
        ".Lwa_tr:\n"
        "  ds_write_b32 v35, v10 offset:0\n    ds_write_b32 v35, v11 offset:64\n"
        "  ds_write_b32 v35, v12 offset:128\n  ds_write_b32 v35, v13 offset:192\n"
        ".Lwa_dn:\n"
        "  s_cmp_eq_u32 s34, 0\n  s_cbranch_scc1 .Lwb_tr\n"
        "  ds_write_b128 v4, v[20:23] offset:4096\n  s_branch .Lwb_dn\n"
        ".Lwb_tr:\n"
        "  ds_write_b32 v35, v20 offset:4096\n  ds_write_b32 v35, v21 offset:4160\n"
        "  ds_write_b32 v35, v22 offset:4224\n  ds_write_b32 v35, v23 offset:4288\n"
        ".Lwb_dn:\n"
        "  s_waitcnt lgkmcnt(0)\n  s_barrier\n");
    for (int ks = 0; ks < 4; ++ks) {
        int off = ks * 16;
        ops_sb_add(&s,
            "  ds_read_b32 v14, v8 offset:%d\n"
            "  ds_read_b32 v15, v8 offset:%d\n"
            "  ds_read_b32 v18, v9 offset:%d\n"
            "  ds_read_b32 v19, v9 offset:%d\n"
            "  s_waitcnt lgkmcnt(0)\n"
            "  v_mfma_f32_16x16x4_f32 a[0:3],   v18, v14, a[0:3]\n"
            "  v_mfma_f32_16x16x4_f32 a[4:7],   v19, v14, a[4:7]\n"
            "  v_mfma_f32_16x16x4_f32 a[8:11],  v18, v15, a[8:11]\n"
            "  v_mfma_f32_16x16x4_f32 a[12:15], v19, v15, a[12:15]\n",
            off, 1024 + off, off, 1024 + off);
    }
    ops_sb_add(&s,
        "  s_barrier\n  s_sub_u32 s24, s24, 1\n  s_branch .Lkloop\n"
        ".Lkdone:\n  s_nop 7\n"
        "  v_lshrrev_b32_e32 v1, 7, v0\n  v_lshlrev_b32_e32 v1, 5, v1\n"
        "  v_and_b32_e32 v2, 15, v0\n  v_add_u32_e32 v1, v1, v2\n"
        "  v_add_u32_e32 v1, s19, v1\n"
        "  v_lshrrev_b32_e32 v2, 6, v0\n  v_and_b32_e32 v2, 1, v2\n  v_lshlrev_b32_e32 v2, 5, v2\n"
        "  v_and_b32_e32 v3, 63, v0\n  v_lshrrev_b32_e32 v3, 4, v3\n  v_lshlrev_b32_e32 v3, 2, v3\n"
        "  v_add_u32_e32 v2, v2, v3\n  v_add_u32_e32 v2, s20, v2\n");
    for (int mi = 0; mi < 2; ++mi) {
        for (int ni = 0; ni < 2; ++ni) {
            int acc = (mi * 2 + ni) * 4;
            ops_sb_add(&s,
                "  v_add_u32_e32 v24, %d, v1\n  v_add_u32_e32 v25, %d, v2\n"
                "  v_mov_b32_e32 v26, s12\n  v_mul_lo_u32 v24, v24, v26\n"
                "  v_add_u32_e32 v24, v24, v25\n  v_lshlrev_b32_e32 v24, 2, v24\n"
                "  v_accvgpr_read_b32 v26, a%d\n  v_accvgpr_read_b32 v27, a%d\n"
                "  v_accvgpr_read_b32 v28, a%d\n  v_accvgpr_read_b32 v29, a%d\n"
                "  global_store_dwordx4 v24, v[26:29], s[8:9]\n",
                mi * 16, ni * 16, acc, acc + 1, acc + 2, acc + 3);
        }
    }
    ops_sb_add(&s, "  s_waitcnt vmcnt(0)\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

struct ka_gram_poly {
    uint64_t a_va, a2_va, b_va;
    uint32_t slices, dim;
    float ca, cb, cc;
};

static const char k_gram_poly_src[] =
    ".target gfx942\n.kernel ops_opt_gram_poly\n"
    "  .wave64\n  .workgroup_id x y z\n"
    "  .vgprs 12\n  .sgprs 32\n  .kernarg_size 48\n  .max_workgroup_size 256\n"
    "  s_mov_b32 s20, s2\n  s_mov_b32 s21, s3\n  s_mov_b32 s22, s4\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* A, A2 */
    "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* B, slices, dim */
    "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* ca, cb, cc */
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_mul_i32 s16, s11, s11\n  s_lshl_b32 s16, s16, 2\n"
    "  s_mul_i32 s17, s22, s16\n  s_mul_hi_u32 s18, s22, s16\n"
    "  s_add_u32 s4, s4, s17\n  s_addc_u32 s5, s5, s18\n"
    "  s_add_u32 s6, s6, s17\n  s_addc_u32 s7, s7, s18\n"
    "  s_add_u32 s8, s8, s17\n  s_addc_u32 s9, s9, s18\n"
    "  v_lshrrev_b32_e32 v1, 4, v0\n  v_and_b32_e32 v2, 15, v0\n"
    "  s_lshl_b32 s23, s21, 4\n  s_lshl_b32 s24, s20, 4\n"
    "  v_add_u32_e32 v1, s23, v1\n  v_add_u32_e32 v2, s24, v2\n"
    "  v_cmp_gt_u32_e32 vcc, s11, v1\n  s_and_saveexec_b64 s[26:27], vcc\n"
    "  v_cmp_gt_u32_e32 vcc, s11, v2\n  s_and_b64 exec, exec, vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  v_mov_b32_e32 v3, s11\n  v_mul_lo_u32 v3, v1, v3\n  v_add_u32_e32 v3, v3, v2\n"
    "  v_lshlrev_b32_e32 v3, 2, v3\n"
    "  global_load_dword v4, v3, s[4:5]\n  global_load_dword v5, v3, s[6:7]\n"
    "  s_waitcnt vmcnt(0)\n"
    "  ; B[i,j] = (i==j ? ca : 0) + cb*A[i,j] + cc*A2[i,j]\n"
    "  v_cmp_eq_u32_e32 vcc, v1, v2\n  v_mov_b32_e32 v6, s12\n"
    "  v_cndmask_b32_e32 v6, 0, v6, vcc\n"
    "  v_mul_f32_e32 v4, s13, v4\n  v_add_f32_e32 v6, v6, v4\n"
    "  v_mul_f32_e32 v5, s14, v5\n  v_add_f32_e32 v6, v6, v5\n"
    "  global_store_dword v3, v6, s[8:9]\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

struct ka_muon_apply {
    uint64_t param_va, upd_va, elem_offset, key0;
    uint32_t numel, flags; /* bit0: p_bf16, bit2: sr, bit16: cwd */
    float lr, wd, scale;   /* scale = rho * sqrt(max(R,C)/min(R,C)) or RMS scale */
    uint32_t pad;
};

static char *gen_opt_muon_apply(void) {
    struct ops_sb s = {0};
    ops_sb_add(&s,
        ".target gfx942\n.kernel ops_opt_muon_apply\n"
        "  .wave64\n  .workgroup_id x\n"
        "  .vgprs 28\n  .sgprs 44\n  .kernarg_size 56\n  .max_workgroup_size 64\n"
        "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* param, upd */
        "  s_load_dwordx4 s[8:11], s[0:1], 0x10\n"  /* elem_off, key0 */
        "  s_load_dwordx4 s[12:15], s[0:1], 0x20\n" /* numel=s12, flags=s13, lr=s14, wd=s15 */
        "  s_load_dword s16, s[0:1], 0x30\n"        /* scale=s16 */
        "  s_waitcnt lgkmcnt(0)\n"
        "  s_lshl_b32 s17, s2, 6\n  v_add_u32_e32 v1, s17, v0\n"
        "  v_cmp_gt_u32_e32 vcc, s12, v1\n  s_and_saveexec_b64 s[20:21], vcc\n"
        "  s_cbranch_execz .Ldone\n"
        "  v_lshlrev_b32_e32 v3, 2, v1\n  global_load_dword v4, v3, s[6:7]\n" /* upd */
        "  s_and_b32 s18, s13, 1\n  s_cmp_eq_u32 s18, 0\n  s_cbranch_scc0 .Lp16\n"
        "  global_load_dword v2, v3, s[4:5]\n  s_waitcnt vmcnt(0)\n  s_branch .Lok\n"
        ".Lp16:\n"
        "  v_lshlrev_b32_e32 v5, 1, v1\n  global_load_ushort v2, v5, s[4:5]\n"
        "  s_waitcnt vmcnt(0)\n  v_lshlrev_b32_e32 v2, 16, v2\n"
        ".Lok:\n"
        "  v_mul_f32_e32 v4, s16, v4\n  v_mul_f32_e32 v6, s14, v4\n");
    emit_apply_update_cwd(&s, 2, 4, 6, 14, 15, 13, 7, 8, "ma");
    ops_sb_add(&s,
        "  s_cmp_eq_u32 s18, 0\n  s_cbranch_scc0 .Lwb16\n"
        "  global_store_dword v3, v2, s[4:5]\n  s_branch .Lwt\n"
        ".Lwb16:\n"
        "  v_mov_b32_e32 v11, s9\n"
        "  v_add_co_u32_e32 v10, vcc, s8, v1\n  v_addc_co_u32_e32 v11, vcc, 0, v11, vcc\n");
    ops_emit_splitmix64_u32(&s, 10, 11, 10, 11, 12, 13, 14, 15, 16, 17, 18);
    emit_f32_to_bf16_opt(&s, 2, 12, 13, 13, 14, 15, "ma_sr");
    ops_sb_add(&s,
        "  global_store_short v5, v2, s[4:5]\n"
        ".Lwt:\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n");
    return s.err ? (ops_sb_free(&s), NULL) : s.buf;
}

/* Dion3 error-feedback momentum subtraction + column-wise normalization helper. */
struct ka_dion3_norm {
    uint64_t mom_va, lowrank_va;
    uint32_t numel;
    float feedback_scale; /* (1 - beta1) */
};

static const char k_dion3_norm_src[] =
    ".target gfx942\n.kernel ops_opt_dion3_norm\n"
    "  .wave64\n  .workgroup_id x\n"
    "  .vgprs 8\n  .sgprs 20\n  .kernarg_size 24\n  .max_workgroup_size 256\n"
    "  s_load_dwordx4 s[4:7], s[0:1], 0x0\n"    /* mom, lowrank */
    "  s_load_dwordx2 s[8:9], s[0:1], 0x10\n"   /* numel, feedback_scale */
    "  s_waitcnt lgkmcnt(0)\n"
    "  s_lshl_b32 s10, s2, 8\n  v_add_u32_e32 v1, s10, v0\n"
    "  v_cmp_gt_u32_e32 vcc, s8, v1\n  s_and_saveexec_b64 s[12:13], vcc\n"
    "  s_cbranch_execz .Ldone\n"
    "  v_lshlrev_b32_e32 v2, 2, v1\n"
    "  global_load_dword v3, v2, s[4:5]\n  global_load_dword v4, v2, s[6:7]\n"
    "  s_waitcnt vmcnt(0)\n"
    "  v_mul_f32_e32 v4, s9, v4\n  v_sub_f32_e32 v3, v3, v4\n"
    "  global_store_dword v2, v3, s[4:5]\n  s_waitcnt vmcnt(0)\n.Ldone:\n  s_endpgm\n.end_kernel\n";

/* ---- Module Lookup & Public Entry Point -------------------------------- */

const char *ops_opt_kernel_src(enum amdoss_ops_kid kid, char **owned_out) {
    *owned_out = NULL;
    switch (kid) {
    case OPS_KID_OPT_ADAMW:        *owned_out = gen_opt_adamw(); return *owned_out;
    case OPS_KID_OPT_ADAMW8BIT:    *owned_out = gen_opt_adamw8bit(); return *owned_out;
    case OPS_KID_OPT_ADAMW4BIT:    *owned_out = gen_opt_adamw4bit(); return *owned_out;
    case OPS_KID_OPT_LION_Q:       *owned_out = gen_opt_lion_q(); return *owned_out;
    case OPS_KID_OPT_MUON_MOM:     *owned_out = gen_opt_muon_mom(); return *owned_out;
    case OPS_KID_OPT_MAT_GEMM_F32: return k_mat_gemm_f32_src;
    case OPS_KID_OPT_MAT_GEMM_F32_MFMA: *owned_out = gen_mat_gemm_f32_mfma(); return *owned_out;
    case OPS_KID_OPT_GRAM_POLY:    return k_gram_poly_src;
    case OPS_KID_OPT_MUON_APPLY:   *owned_out = gen_opt_muon_apply(); return *owned_out;
    case OPS_KID_OPT_DION3_NORM:   return k_dion3_norm_src;
    default: return NULL;
    }
}

static int launch_mat_gemm_f32(amdoss_ops_ctx *ctx, const struct ka_mat_gemm_f32 *kg) {
    if ((kg->m % 64u == 0) && (kg->n % 64u == 0) && (kg->k % 16u == 0)) {
        return ops_launch(ctx, OPS_KID_OPT_MAT_GEMM_F32_MFMA, 256u, 1u, 1u,
                          kg->n / 64u, kg->m / 64u, kg->slices, kg, 1);
    }
    return ops_launch(ctx, OPS_KID_OPT_MAT_GEMM_F32, 256u, 1u, 1u,
                      (kg->n + 15u) / 16u, (kg->m + 15u) / 16u, kg->slices, kg, 1);
}

static int run_matrix_opt(amdoss_ops_ctx *ctx, const struct amdoss_ops_opt_desc *d) {
    if (!d->state_m || !d->scratch || !d->mat_rows || !d->mat_cols) return -EINVAL;
    uint32_t L = d->mat_slices ? d->mat_slices : 1u;
    uint32_t R = d->mat_rows, C = d->mat_cols;
    uint64_t slice_elems = (uint64_t)R * (uint64_t)C;
    if (slice_elems * L != d->numel) return -EINVAL;

    int tall = (R > C);
    uint32_t thin = tall ? C : R;
    uint64_t x_bytes = d->numel * sizeof(float);
    uint64_t g_bytes = (uint64_t)L * (uint64_t)thin * (uint64_t)thin * sizeof(float);
    uint64_t need_scratch = x_bytes * 2u + g_bytes * 3u;
    if (amdoss_gpu_buffer_size(d->scratch) < need_scratch) return -ENOSPC;

    uint64_t base = amdoss_gpu_buffer_address(d->scratch);
    uint64_t va_x0 = base;
    uint64_t va_x1 = va_x0 + x_bytes;
    uint64_t va_a  = va_x1 + x_bytes;
    uint64_t va_a2 = va_a + g_bytes;
    uint64_t va_b  = va_a2 + g_bytes;

    /* 1. Momentum update + Frobenius normalization -> va_x0 */
    struct ka_muon_mom km = {
        .grad_va = amdoss_gpu_buffer_address(d->grad),
        .mom_va = amdoss_gpu_buffer_address(d->state_m),
        .x_va = va_x0,
        .slices = L, .slice_elems = (uint32_t)slice_elems,
        .flags = (d->grad_dtype == AMDOSS_DTYPE_BF16 ? 1u : 0u) |
                 (d->rule == AMDOSS_OPT_NORMUON ? 2u : 0u),
        .beta1 = d->beta1,
    };
    int r = ops_launch(ctx, OPS_KID_OPT_MUON_MOM, 64u, 1u, 1u, L, 1u, 1u, &km, 1);
    if (r != 0) return r;

    /* 2. Polar Express / quintic Gram Newton-Schulz iterations (5 for Muon, 7 for Dion3!) */
    int n_steps = (d->rule == AMDOSS_OPT_DION3) ? AMDOSS_OPT_DION3_GRAM_STEPS : AMDOSS_OPT_NS_STEPS;
    int use_pe = d->polar_express || (d->rule == AMDOSS_OPT_DION3);
    uint64_t cur_x = va_x0, nxt_x = va_x1;

    for (int st = 0; st < n_steps; ++st) {
        float ca = AMDOSS_OPT_NS_A, cb = AMDOSS_OPT_NS_B, cc = AMDOSS_OPT_NS_C;
        if (use_pe) amdoss_opt_polar_express_coeffs(st, &ca, &cb, &cc);

        /* A = X @ X^T (if R <= C) or X^T @ X (if R > C) */
        struct ka_mat_gemm_f32 kg1 = {
            .a_va = cur_x, .b_va = cur_x, .c_va = va_a,
            .slices = L, .m = thin, .n = thin, .k = tall ? R : C,
            .flags = tall ? 1u : 2u,
        };
        uint32_t g_thin = (thin + 15u) / 16u;
        r = launch_mat_gemm_f32(ctx, &kg1);
        if (r != 0) return r;

        /* A2 = A @ A */
        struct ka_mat_gemm_f32 kg2 = {
            .a_va = va_a, .b_va = va_a, .c_va = va_a2,
            .slices = L, .m = thin, .n = thin, .k = thin, .flags = 0u,
        };
        r = launch_mat_gemm_f32(ctx, &kg2);
        if (r != 0) return r;

        /* B = ca*I + cb*A + cc*A2 */
        struct ka_gram_poly kp = {
            .a_va = va_a, .a2_va = va_a2, .b_va = va_b,
            .slices = L, .dim = thin, .ca = ca, .cb = cb, .cc = cc,
        };
        r = ops_launch(ctx, OPS_KID_OPT_GRAM_POLY, 256u, 1u, 1u, g_thin, g_thin, L, &kp, 1);
        if (r != 0) return r;

        /* X_next = B @ X (if R <= C) or X @ B (if R > C) */
        struct ka_mat_gemm_f32 kg3 = {
            .a_va = tall ? cur_x : va_b,
            .b_va = tall ? va_b : cur_x,
            .c_va = nxt_x,
            .slices = L, .m = R, .n = C, .k = thin, .flags = 0u,
        };
        r = launch_mat_gemm_f32(ctx, &kg3);
        if (r != 0) return r;

        uint64_t tmp = cur_x; cur_x = nxt_x; nxt_x = tmp;
    }

    /* 3. For Dion3, apply error-feedback residual update on state_m */
    if (d->rule == AMDOSS_OPT_DION3) {
        struct ka_dion3_norm kd = {
            .mom_va = amdoss_gpu_buffer_address(d->state_m),
            .lowrank_va = cur_x,
            .numel = (uint32_t)d->numel,
            .feedback_scale = 1.0f - d->beta1,
        };
        r = ops_launch(ctx, OPS_KID_OPT_DION3_NORM, 256u, 1u, 1u,
                       ((uint32_t)d->numel + 255u) / 256u, 1u, 1u, &kd, 1);
        if (r != 0) return r;
    }

    /* 4. Apply scaled orthogonalized update + CWD + BF16+SR to param */
    float rho = (d->rho == 0.0f) ? 0.2f : d->rho;
    float aspect = sqrtf((float)(R > C ? R : C) / (float)(R < C ? R : C));
    struct ka_muon_apply ka = {
        .param_va = amdoss_gpu_buffer_address(d->param),
        .upd_va = cur_x,
        .elem_offset = d->elem_offset,
        .key0 = opt_stream_key(d->seed, d->salt, d->step, 0u),
        .numel = (uint32_t)d->numel,
        .flags = (d->param_dtype == AMDOSS_DTYPE_BF16 ? 1u : 0u) |
                 (d->round_mode == AMDOSS_OPT_ROUND_STOCHASTIC ? 4u : 0u) |
                 (d->cwd ? 0x10000u : 0u),
        .lr = d->lr, .wd = d->weight_decay, .scale = rho * aspect, .pad = 0,
    };
    return ops_launch(ctx, OPS_KID_OPT_MUON_APPLY, 64u, 1u, 1u,
                      ((uint32_t)d->numel + 63u) / 64u, 1u, 1u, &ka, 1);
}

int amdoss_ops_opt_step_ex(amdoss_ops_ctx *ctx, const struct amdoss_ops_opt_desc *d) {
    if (!ctx || !d || !d->param || !d->grad || !d->numel || d->numel > (UINT32_MAX / 4u))
        return -EINVAL;
    if (d->param_dtype != AMDOSS_DTYPE_F32 && d->param_dtype != AMDOSS_DTYPE_BF16)
        return -EINVAL;
    if (d->grad_dtype != AMDOSS_DTYPE_F32 && d->grad_dtype != AMDOSS_DTYPE_BF16)
        return -EINVAL;
    uint64_t p_bytes = d->numel * (d->param_dtype == AMDOSS_DTYPE_BF16 ? 2u : 4u);
    uint64_t g_bytes = d->numel * (d->grad_dtype == AMDOSS_DTYPE_BF16 ? 2u : 4u);
    if (amdoss_gpu_buffer_size(d->param) < p_bytes || amdoss_gpu_buffer_size(d->grad) < g_bytes)
        return -ENOSPC;

    if (d->rule == AMDOSS_OPT_MEQMUON || d->rule == AMDOSS_OPT_NORMUON ||
        d->rule == AMDOSS_OPT_DION3) {
        return run_matrix_opt(ctx, d);
    }

    uint64_t num_blocks = (d->numel + 255u) / 256u;
    uint64_t scale_bytes = num_blocks * sizeof(float);
    uint64_t q4_bytes = (d->numel + 1u) / 2u;

    uint32_t step = d->step ? d->step : 1u;
    double bc1 = 1.0 - pow((double)d->beta1, (double)step);
    double bc2 = 1.0 - pow((double)d->beta2, (double)step);
    float b1h = (bc1 > 1e-30) ? (float)(1.0 / bc1) : 1.0f;
    float b2h = (bc2 > 1e-30) ? (float)(1.0 / bc2) : 1.0f;

    struct ka_opt_elem ka;
    memset(&ka, 0, sizeof(ka));
    ka.param_va = amdoss_gpu_buffer_address(d->param);
    ka.grad_va = amdoss_gpu_buffer_address(d->grad);
    ka.m_va = d->state_m ? amdoss_gpu_buffer_address(d->state_m) : 0ULL;
    ka.v_va = d->state_v ? amdoss_gpu_buffer_address(d->state_v) : 0ULL;
    ka.ms_va = d->state_ms ? amdoss_gpu_buffer_address(d->state_ms) : 0ULL;
    ka.vs_va = d->state_vs ? amdoss_gpu_buffer_address(d->state_vs) : 0ULL;
    ka.elem_offset = d->elem_offset;
    ka.key0 = opt_stream_key(d->seed, d->salt, step, 0u);
    ka.key1 = opt_stream_key(d->seed, d->salt, step, 1u);
    ka.key2 = opt_stream_key(d->seed, d->salt, step, 2u);
    ka.numel = (uint32_t)d->numel;
    ka.flags = (d->param_dtype == AMDOSS_DTYPE_BF16 ? 1u : 0u) |
               (d->grad_dtype == AMDOSS_DTYPE_BF16 ? 2u : 0u) |
               (d->round_mode == AMDOSS_OPT_ROUND_STOCHASTIC ? 4u : 0u) |
               (d->cautious ? 0x100u : 0u) |
               (d->cwd ? 0x10000u : 0u) |
               (d->rule == AMDOSS_OPT_LION4BIT ? 0x1000000u : 0u);
    ka.lr = d->lr;
    ka.beta1 = d->beta1;
    ka.beta2 = d->beta2;
    ka.eps = d->eps;
    ka.wd = d->weight_decay;
    ka.b1h = b1h;
    ka.b2h = b2h;
    ka.inv_sqrt_bc2 = sqrtf(b2h);

    switch (d->rule) {
    case AMDOSS_OPT_ADAMW:
        if (!d->state_m || !d->state_v) return -EINVAL;
        if (amdoss_gpu_buffer_size(d->state_m) < d->numel * sizeof(float) ||
            amdoss_gpu_buffer_size(d->state_v) < d->numel * sizeof(float))
            return -ENOSPC;
        return ops_launch(ctx, OPS_KID_OPT_ADAMW, 64u, 1u, 1u,
                          ((uint32_t)d->numel + 63u) / 64u, 1u, 1u, &ka, 1);
    case AMDOSS_OPT_ADAMW8BIT:
        if (!d->state_m || !d->state_v || !d->state_ms || !d->state_vs) return -EINVAL;
        if (amdoss_gpu_buffer_size(d->state_m) < d->numel ||
            amdoss_gpu_buffer_size(d->state_v) < d->numel ||
            amdoss_gpu_buffer_size(d->state_ms) < scale_bytes ||
            amdoss_gpu_buffer_size(d->state_vs) < scale_bytes)
            return -ENOSPC;
        return ops_launch(ctx, OPS_KID_OPT_ADAMW8BIT, 64u, 1u, 1u,
                          ((uint32_t)d->numel + 255u) / 256u, 1u, 1u, &ka, 1);
    case AMDOSS_OPT_ADAMW4BIT:
        if (!d->state_m || !d->state_v || !d->state_ms || !d->state_vs) return -EINVAL;
        if (amdoss_gpu_buffer_size(d->state_m) < q4_bytes ||
            amdoss_gpu_buffer_size(d->state_v) < q4_bytes ||
            amdoss_gpu_buffer_size(d->state_ms) < scale_bytes ||
            amdoss_gpu_buffer_size(d->state_vs) < scale_bytes)
            return -ENOSPC;
        return ops_launch(ctx, OPS_KID_OPT_ADAMW4BIT, 64u, 1u, 1u,
                          ((uint32_t)d->numel + 255u) / 256u, 1u, 1u, &ka, 1);
    case AMDOSS_OPT_LION8BIT:
    case AMDOSS_OPT_LION4BIT:
        if (!d->state_m || !d->state_ms) return -EINVAL;
        if (amdoss_gpu_buffer_size(d->state_m) <
                (d->rule == AMDOSS_OPT_LION4BIT ? q4_bytes : d->numel) ||
            amdoss_gpu_buffer_size(d->state_ms) < scale_bytes)
            return -ENOSPC;
        return ops_launch(ctx, OPS_KID_OPT_LION_Q, 64u, 1u, 1u,
                          ((uint32_t)d->numel + 255u) / 256u, 1u, 1u, &ka, 1);
    default:
        return -ENOTSUP;
    }
}
