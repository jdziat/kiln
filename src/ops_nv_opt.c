/* SPDX-License-Identifier: MIT */
/* libkiln_ops NVIDIA Blackwell (sm_121a) PTX 8.8 Module 4:
 * Bit-exact SplitMix64 BF16+SR AdamW, 8-bit AdamW, 4-bit ZIP-SR AdamW,
 * 8/4-bit Lion, Polar Express Muon (Momentum, Mat GEMM F32, Gram Poly,
 * Apply), and Dion3 Low-Rank Error Feedback Normalization. */
#include "ops_nv_common.h"

#include <stdio.h>
#include <stdlib.h>

/* Emit BF16 stochastic rounding (when sr_pred is true) or RN into %h0 from fval
 * using SplitMix64 RNG key64 + idx64, matching kiln_opt_f32_to_bf16_sr() bit-for-bit
 * including the Inf/NaN overflow guard.
 * Scratch: %rd_rt0, %rd_rt1, %r_rt0, %r_rt1, %r_rt2, %p_rt0. */
static void emit_bf16_sr_store(struct ops_sb *s, const char *fval,
                               const char *key64, const char *idx64,
                               const char *sr_pred, const char *dst_ptr,
                               const char *lbl) {
    ops_sb_add(s, "    @!%s bra $L%s_rn;\n", sr_pred, lbl);
    ops_nv_emit_splitmix64_u32(s, key64, idx64, "%r_rt0");
    ops_sb_add(s,
        "    mov.b32 %%r_rt1, %s;\n"
        "    and.b32 %%r_rt2, %%r_rt1, 0x7fffffff;\n"
        "    setp.ge.u32 %%p_rt0, %%r_rt2, 0x7f800000;\n"
        "    @%%p_rt0 bra $L%s_rn;\n"
        "    and.b32 %%r_rt0, %%r_rt0, 0xffff;\n"
        "    add.u32 %%r_rt1, %%r_rt1, %%r_rt0;\n"
        "    and.b32 %%r_rt2, %%r_rt1, 0x7fffffff;\n"
        "    setp.ge.u32 %%p_rt0, %%r_rt2, 0x7f800000;\n"
        "    @%%p_rt0 bra $L%s_rn;\n"
        "    shr.u32 %%r_rt1, %%r_rt1, 16;\n"
        "    cvt.u16.u32 %%h0, %%r_rt1;\n"
        "    bra $L%s_st;\n"
        "$L%s_rn:\n"
        "    cvt.rn.bf16.f32 %%h0, %s;\n"
        "$L%s_st:\n"
        "    st.global.u16 [%s], %%h0;\n",
        fval, lbl, lbl, lbl, lbl, fval, lbl, dst_ptr);
}

/* Emit decoupled weight decay or Cautious Weight Decay (CWD, flags & 0x10000)
 * matching kiln_opt_apply_update() and CDNA3 emit_apply_update_cwd().
 * Scratch: %f14, %f15, %f16, %p5, %p_rt0. */
static void emit_nv_apply_update_cwd(struct ops_sb *s, const char *w_reg,
                                     const char *upd_reg, const char *lr_reg,
                                     const char *wd_reg, const char *cwd_pred,
                                     const char *lbl) {
    ops_sb_add(s,
        "    mul.f32 %%f14, %s, %s;\n"
        "    @%s bra $L%s_cwd;\n"
        "    mul.f32 %%f15, %s, %s;\n"
        "    sub.f32 %%f15, 0F3f800000, %%f15;\n"
        "    mul.f32 %s, %s, %%f15;\n"
        "    sub.f32 %s, %s, %%f14;\n"
        "    bra $L%s_wup;\n"
        "$L%s_cwd:\n"
        "    mul.f32 %%f15, %s, %s;\n"
        "    setp.ge.f32 %%p5, %%f15, 0F00000000;\n"
        "    setp.gt.f32 %%p_rt0, %s, 0F00000000;\n"
        "    and.pred %%p5, %%p5, %%p_rt0;\n"
        "    mul.f32 %%f16, %s, %s;\n"
        "    mul.f32 %%f16, %%f16, %s;\n"
        "    selp.f32 %%f16, %%f16, 0F00000000, %%p5;\n"
        "    sub.f32 %s, %s, %%f16;\n"
        "    sub.f32 %s, %s, %%f14;\n"
        "$L%s_wup:\n",
        lr_reg, upd_reg,
        cwd_pred, lbl,
        lr_reg, wd_reg,
        w_reg, w_reg,
        w_reg, w_reg,
        lbl,
        lbl,
        upd_reg, w_reg,
        wd_reg,
        lr_reg, wd_reg,
        w_reg,
        w_reg, w_reg,
        w_reg, w_reg,
        lbl);
}

/* Emit thread-0 initialization of exact 16-entry NF4 float32 codebook in
 * .shared nf4_lut[64] + bar.sync 0, matching emit_init_nf4_lds() bit-for-bit. */
static void emit_nv_init_nf4_smem(struct ops_sb *s, const char *tid_reg,
                                  const char *lut_rd) {
    static const uint32_t nf4_bits[16] = {
        0xbf800000u, 0xbf323980u, 0xbf066b0bu, 0xbeca3186u,
        0xbe91a209u, 0xbe3d3247u, 0xbdba7961u, 0x00000000u,
        0x3da2fa60u, 0x3e24cab3u, 0x3e7c0472u, 0x3ead0280u,
        0x3ee1a5c1u, 0x3f10076au, 0x3f391378u, 0x3f800000u
    };
    ops_sb_add(s,
        "    setp.eq.u32 %%p0, %s, 0;\n"
        "    @!%%p0 bra $Lnf4_init_dn;\n",
        tid_reg);
    for (int i = 0; i < 16; ++i) {
        ops_sb_add(s,
            "    mov.u32 %%r_rt0, 0x%08x; st.shared.u32 [nf4_lut+%d], %%r_rt0;\n",
            nf4_bits[i], i * 4);
    }
    ops_sb_add(s,
        "$Lnf4_init_dn:\n"
        "    bar.sync 0;\n"
        "    mov.u64 %s, nf4_lut;\n",
        lut_rd);
}

/* Emit branchless 4-step binary-search NF4 encode matching kiln_opt_nf4_encode()
 * and CDNA3 emit_nf4_encode() bit-for-bit (upper index chosen on exact tie,
 * code 7 when absmax <= 0x0d800000).
 * Scratch: %r10, %r11, %r12, %rd11, %f14, %f15, %f16, %p5. */
static void emit_nv_nf4_encode(struct ops_sb *s, const char *fm_reg,
                               const char *ms_reg, const char *ims_reg,
                               const char *lut_rd, const char *dst_u32) {
    ops_sb_add(s,
        "    mul.f32 %%f14, %s, %s;\n"
        "    max.f32 %%f14, %%f14, 0Fbf800000;\n"
        "    min.f32 %%f14, %%f14, 0F3f800000;\n"
        "    mov.u32 %%r10, 0; mov.u32 %%r11, 15;\n",
        fm_reg, ims_reg);
    for (int step = 0; step < 4; ++step) {
        ops_sb_add(s,
            "    add.u32 %%r12, %%r10, %%r11; shr.u32 %%r12, %%r12, 1;\n"
            "    mad.wide.u32 %%rd11, %%r12, 4, %s; ld.shared.f32 %%f15, [%%rd11];\n"
            "    setp.le.f32 %%p5, %%f15, %%f14;\n"
            "    selp.u32 %%r10, %%r12, %%r10, %%p5;\n"
            "    selp.u32 %%r11, %%r11, %%r12, %%p5;\n",
            lut_rd);
    }
    ops_sb_add(s,
        "    mad.wide.u32 %%rd11, %%r10, 4, %s; ld.shared.f32 %%f15, [%%rd11];\n"
        "    mad.wide.u32 %%rd11, %%r11, 4, %s; ld.shared.f32 %%f16, [%%rd11];\n"
        "    sub.f32 %%f15, %%f14, %%f15;\n"
        "    sub.f32 %%f16, %%f16, %%f14;\n"
        "    setp.ge.f32 %%p5, %%f15, %%f16;\n"
        "    selp.u32 %s, %%r11, %%r10, %%p5;\n"
        "    setp.le.f32 %%p5, %s, 0F0d800000;\n"
        "    selp.u32 %s, 7, %s, %%p5;\n",
        lut_rd, lut_rd, dst_u32, ms_reg, dst_u32, dst_u32);
}

static char *gen_nv_opt_adamw(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_opt_adamw", 120u, 64u);
    ops_sb_puts(&s,
        "    .shared .align 4 .b8 _red[8];\n"
        "    .reg .pred %p<7>, %p_rt0;\n    .reg .b16 %h<2>;\n"
        "    .reg .u32 %r<10>, %r_rt<3>;\n    .reg .u64 %rd<12>, %rd_rt<2>;\n    .reg .f32 %f<18>, %f_rt0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* param */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* grad */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* m */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* v */
        "    ld.param.u64 %rd4, [ka+48];\n"  /* elem_offset */
        "    ld.param.u64 %rd5, [ka+56];\n"  /* key0 */
        "    ld.param.u32 %r0,  [ka+80];\n"  /* numel */
        "    ld.param.u32 %r1,  [ka+84];\n"  /* flags */
        "    ld.param.f32 %f0,  [ka+88];\n"  /* lr */
        "    ld.param.f32 %f1,  [ka+92];\n"  /* beta1 */
        "    ld.param.f32 %f2,  [ka+96];\n"  /* beta2 */
        "    ld.param.f32 %f3,  [ka+100];\n" /* eps */
        "    ld.param.f32 %f4,  [ka+104];\n" /* wd */
        "    ld.param.f32 %f5,  [ka+108];\n" /* b1h */
        "    ld.param.f32 %f6,  [ka+112];\n" /* b2h */
        "    mov.u32 %r2, %ctaid.x; shl.b32 %r2, %r2, 6; mov.u32 %r3, %tid.x; add.u32 %r2, %r2, %r3;\n"
        "    setp.lt.u32 %p0, %r2, %r0;\n"
        "    and.b32 %r4, %r1, 1; setp.ne.u32 %p1, %r4, 0;\n"     /* p_bf16 */
        "    and.b32 %r4, %r1, 2; setp.ne.u32 %p2, %r4, 0;\n"     /* g_bf16 */
        "    and.b32 %r4, %r1, 4; setp.ne.u32 %p3, %r4, 0;\n"     /* sr */
        "    and.b32 %r4, %r1, 65536; setp.ne.u32 %p6, %r4, 0;\n" /* cwd */
        "    mov.f32 %f7, 0F00000000; mov.f32 %f8, 0F00000000; mov.f32 %f13, 0F00000000;\n"
        "    mov.f32 %f16, 0F00000000; mov.f32 %f17, 0F00000000;\n"
        "    @!%p0 bra $Lskip_ld;\n"
        "    @%p1 bra $Lpbf;\n"
        "    mad.wide.u32 %rd6, %r2, 4, %rd0; ld.global.f32 %f7, [%rd6]; bra $Lpd;\n"
        "$Lpbf:\n"
        "    mad.wide.u32 %rd6, %r2, 2, %rd0; ld.global.u16 %h0, [%rd6]; cvt.u32.u16 %r5, %h0; shl.b32 %r5, %r5, 16; mov.b32 %f7, %r5;\n"
        "$Lpd:\n"
        "    @%p2 bra $Lgbf;\n"
        "    mad.wide.u32 %rd7, %r2, 4, %rd1; ld.global.f32 %f8, [%rd7]; bra $Lgd;\n"
        "$Lgbf:\n"
        "    mad.wide.u32 %rd7, %r2, 2, %rd1; ld.global.u16 %h1, [%rd7]; cvt.u32.u16 %r5, %h1; shl.b32 %r5, %r5, 16; mov.b32 %f8, %r5;\n"
        "$Lgd:\n"
        "    mad.wide.u32 %rd8, %r2, 4, %rd2; ld.global.f32 %f9,  [%rd8];\n" /* m */
        "    mad.wide.u32 %rd9, %r2, 4, %rd3; ld.global.f32 %f10, [%rd9];\n" /* v */
        "    sub.f32 %f11, 0F3f800000, %f1; mul.f32 %f9, %f9, %f1; fma.rn.f32 %f9, %f11, %f8, %f9;\n"
        "    sub.f32 %f12, 0F3f800000, %f2; mul.f32 %f10, %f10, %f2; mul.f32 %f13, %f8, %f8; fma.rn.f32 %f10, %f12, %f13, %f10;\n"
        "    st.global.f32 [%rd8], %f9; st.global.f32 [%rd9], %f10;\n"
        "    mul.f32 %f11, %f9, %f5;\n"  /* m_hat */
        "    mul.f32 %f12, %f10, %f6; sqrt.rn.f32 %f12, %f12; add.f32 %f12, %f12, %f3;\n"
        "    div.rn.f32 %f13, %f11, %f12;\n" /* upd */
        "    mul.f32 %f14, %f13, %f8; setp.gt.f32 %p5, %f14, 0F00000000;\n"
        "    selp.f32 %f16, 0F3f800000, 0F00000000, %p5;\n" /* mask */
        "    mov.f32 %f17, 0F3f800000;\n"                   /* active */
        "$Lskip_ld:\n"
        "    and.b32 %r6, %r1, 256; setp.eq.u32 %p4, %r6, 0; @%p4 bra.uni $Lncaut;\n");
    ops_nv_emit_wg64_sum_f32(&s, "%f16", "awcm");
    ops_nv_emit_wg64_sum_f32(&s, "%f17", "awcn");
    ops_sb_puts(&s,
        "    max.f32 %f17, %f17, 0F3f800000; div.rn.f32 %f16, %f16, %f17;\n"
        "    max.f32 %f16, %f16, 0F322bcc77; rcp.rn.f32 %f16, %f16;\n"
        "    mul.f32 %f14, %f13, %f8; setp.gt.f32 %p5, %f14, 0F00000000;\n"
        "    mul.f32 %f15, %f13, %f16; selp.f32 %f13, %f15, 0F00000000, %p5;\n"
        "$Lncaut:\n"
        "    @!%p0 bra $Ldone;\n");
    emit_nv_apply_update_cwd(&s, "%f7", "%f13", "%f0", "%f4", "%p6", "aw");
    ops_sb_puts(&s,
        "    @%p1 bra $Lsbf;\n"
        "    st.global.f32 [%rd6], %f7; bra $Ldone;\n"
        "$Lsbf:\n"
        "    cvt.u64.u32 %rd10, %r2; add.u64 %rd10, %rd4, %rd10;\n");
    emit_bf16_sr_store(&s, "%f7", "%rd5", "%rd10", "%p3", "%rd6", "adamw");
    ops_sb_puts(&s, "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_opt_quant(enum kiln_ops_kid kid) {
    struct ops_sb s = {0};
    const char *name = (kid == OPS_KID_OPT_ADAMW8BIT) ? "ops_opt_adamw8bit" :
                       (kid == OPS_KID_OPT_ADAMW4BIT) ? "ops_opt_adamw4bit" : "ops_opt_lion_q";
    int is_lion = (kid == OPS_KID_OPT_LION_Q);
    int fixed_4bit = (kid == OPS_KID_OPT_ADAMW4BIT);
    int need_nf4 = is_lion || fixed_4bit;
    ops_nv_ptx_header(&s, name, 120u, 64u);
    ops_sb_puts(&s, "    .shared .align 4 .b8 _red[8];\n");
    if (need_nf4) ops_sb_puts(&s, "    .shared .align 4 .b8 nf4_lut[64];\n");
    ops_sb_puts(&s,
        "    .reg .pred %p<9>, %p_rt0;\n    .reg .b16 %h<2>;\n    .reg .s32 %rs0;\n"
        "    .reg .u32 %r<20>, %rm<2>, %rv<2>, %r_rt<3>;\n"
        "    .reg .u64 %rd<16>, %rd_rt<2>;\n"
        "    .reg .f32 %f<20>, %fp<4>, %fg<4>, %fm<4>, %fv<4>, %fu<4>, %f_ms, %f_vs, %f_cm, %f_ac, %f_ims, %f_ivs, %f_cscale, %f_ibc2, %f_rt0;\n"
        "    ld.param.u64 %rd0,  [ka+0];\n"   /* param */
        "    ld.param.u64 %rd1,  [ka+8];\n"   /* grad */
        "    ld.param.u64 %rd2,  [ka+16];\n"  /* m_q */
        "    ld.param.u64 %rd3,  [ka+24];\n"  /* v_q */
        "    ld.param.u64 %rd4,  [ka+32];\n"  /* ms */
        "    ld.param.u64 %rd5,  [ka+40];\n"  /* vs */
        "    ld.param.u64 %rd6,  [ka+48];\n"  /* elem_offset */
        "    ld.param.u64 %rd7,  [ka+56];\n"  /* key0 (param SR) */
        "    ld.param.u64 %rd12, [ka+64];\n"  /* key1 (m SR) */
        "    ld.param.u64 %rd13, [ka+72];\n"  /* key2 (v SR / ZIP-SR) */
        "    ld.param.u32 %r0,   [ka+80];\n"  /* numel */
        "    ld.param.u32 %r1,   [ka+84];\n"  /* flags */
        "    ld.param.f32 %f0,   [ka+88];\n"  /* lr */
        "    ld.param.f32 %f1,   [ka+92];\n"  /* beta1 */
        "    ld.param.f32 %f2,   [ka+96];\n"  /* beta2 */
        "    ld.param.f32 %f3,   [ka+100];\n" /* eps */
        "    ld.param.f32 %f4,   [ka+104];\n" /* wd */
        "    ld.param.f32 %f5,   [ka+108];\n" /* b1h */
        "    ld.param.f32 %f6,   [ka+112];\n" /* b2h */
        "    ld.param.f32 %f_ibc2, [ka+116];\n" /* inv_sqrt_bc2 */
        "    mov.u32 %r2, %ctaid.x;\n"        /* block of 256 elems */
        "    mov.u32 %r3, %tid.x;\n"          /* 0..63, owns 4 consecutive elems */
        "    shl.b32 %r14, %r2, 8; shl.b32 %r15, %r3, 2; add.u32 %r14, %r14, %r15;\n"
        "    and.b32 %r4, %r1, 1; setp.ne.u32 %p1, %r4, 0;\n"      /* p_bf16 */
        "    and.b32 %r4, %r1, 2; setp.ne.u32 %p2, %r4, 0;\n"      /* g_bf16 */
        "    and.b32 %r4, %r1, 4; setp.ne.u32 %p3, %r4, 0;\n"      /* sr */
        "    and.b32 %r4, %r1, 256; setp.ne.u32 %p7, %r4, 0;\n"    /* cautious */
        "    and.b32 %r4, %r1, 65536; setp.ne.u32 %p8, %r4, 0;\n"  /* cwd */
        "    mad.wide.u32 %rd8, %r2, 4, %rd4; ld.global.f32 %f7, [%rd8];\n" /* m_scale */
        "    mov.f32 %f8, 0F00000000;\n"
        "    setp.eq.u64 %p4, %rd5, 0; @%p4 bra $Lnvs;\n"
        "    mad.wide.u32 %rd9, %r2, 4, %rd5; ld.global.f32 %f8, [%rd9];\n" /* v_scale */
        "$Lnvs:\n");
    if (need_nf4) emit_nv_init_nf4_smem(&s, "%r3", "%rd14");
    if (is_lion) {
        ops_sb_puts(&s, "    shr.u32 %r16, %r1, 24; and.b32 %r16, %r16, 1; setp.ne.u32 %p6, %r16, 0;\n");
    }
    ops_sb_puts(&s,
        "    mov.f32 %f_ms, 0F00000000; mov.f32 %f_vs, 0F00000000;\n"
        "    mov.f32 %f_cm, 0F00000000; mov.f32 %f_ac, 0F00000000;\n"
        "    mov.f32 %fp0, 0F00000000; mov.f32 %fp1, 0F00000000; mov.f32 %fp2, 0F00000000; mov.f32 %fp3, 0F00000000;\n"
        "    mov.f32 %fg0, 0F00000000; mov.f32 %fg1, 0F00000000; mov.f32 %fg2, 0F00000000; mov.f32 %fg3, 0F00000000;\n"
        "    mov.f32 %fm0, 0F00000000; mov.f32 %fm1, 0F00000000; mov.f32 %fm2, 0F00000000; mov.f32 %fm3, 0F00000000;\n"
        "    mov.f32 %fv0, 0F00000000; mov.f32 %fv1, 0F00000000; mov.f32 %fv2, 0F00000000; mov.f32 %fv3, 0F00000000;\n"
        "    mov.f32 %fu0, 0F00000000; mov.f32 %fu1, 0F00000000; mov.f32 %fu2, 0F00000000; mov.f32 %fu3, 0F00000000;\n");

    /* Pass 1: load param/grad, decode m/v, update moments, compute raw upd,
     * and accumulate block absmax(m), max(v), cautious mask sum, active count. */
    for (int k = 0; k < 4; ++k) {
        ops_sb_add(&s,
            "    add.u32 %%r6, %%r14, %d;\n"
            "    setp.ge.u32 %%p0, %%r6, %%r0; @%%p0 bra $Lp1_%d;\n"
            "    @%%p1 bra $Lpbf_%d;\n"
            "    mad.wide.u32 %%rd10, %%r6, 4, %%rd0; ld.global.f32 %%fp%d, [%%rd10]; bra $Lpd_%d;\n"
            "$Lpbf_%d:\n"
            "    mad.wide.u32 %%rd10, %%r6, 2, %%rd0; ld.global.u16 %%h0, [%%rd10]; cvt.u32.u16 %%r8, %%h0; shl.b32 %%r8, %%r8, 16; mov.b32 %%fp%d, %%r8;\n"
            "$Lpd_%d:\n"
            "    @%%p2 bra $Lgbf_%d;\n"
            "    mad.wide.u32 %%rd11, %%r6, 4, %%rd1; ld.global.f32 %%fg%d, [%%rd11]; bra $Lgd_%d;\n"
            "$Lgbf_%d:\n"
            "    mad.wide.u32 %%rd11, %%r6, 2, %%rd1; ld.global.u16 %%h1, [%%rd11]; cvt.u32.u16 %%r8, %%h1; shl.b32 %%r8, %%r8, 16; mov.b32 %%fg%d, %%r8;\n"
            "$Lgd_%d:\n",
            k, k, k, k, k, k, k, k, k, k, k, k, k, k);
        if (is_lion) {
            ops_sb_add(&s,
                "    @%%p6 bra $Lm4_%d;\n"
                "    cvt.u64.u32 %%rd11, %%r6; add.u64 %%rd11, %%rd2, %%rd11; ld.global.s8 %%rs0, [%%rd11];\n"
                "    cvt.rn.f32.s32 %%f11, %%rs0; mul.f32 %%f11, %%f11, 0F3c010204;\n"
                "    abs.f32 %%f17, %%f11; mul.f32 %%f11, %%f11, %%f17; mul.f32 %%f11, %%f11, %%f7; bra $Lmd_%d;\n"
                "$Lm4_%d:\n"
                "    shr.u32 %%r17, %%r6, 1; cvt.u64.u32 %%rd11, %%r17; add.u64 %%rd11, %%rd2, %%rd11; ld.global.u8 %%r9, [%%rd11];\n"
                "    %s\n"
                "    mad.wide.u32 %%rd11, %%r9, 4, %%rd14; ld.shared.f32 %%f11, [%%rd11];\n"
                "    mul.f32 %%f11, %%f11, %%f7;\n"
                "$Lmd_%d:\n"
                "    sub.f32 %%f13, 0F3f800000, %%f1; mul.f32 %%f14, %%f1, %%f11; fma.rn.f32 %%f14, %%f13, %%fg%d, %%f14;\n"
                "    setp.gt.f32 %%p5, %%f14, 0F00000000; selp.f32 %%fu%d, 0F3f800000, 0F00000000, %%p5;\n"
                "    setp.lt.f32 %%p5, %%f14, 0F00000000; selp.f32 %%fu%d, 0Fbf800000, %%fu%d, %%p5;\n"
                "    sub.f32 %%f13, 0F3f800000, %%f2; mul.f32 %%f11, %%f2, %%f11; fma.rn.f32 %%fm%d, %%f13, %%fg%d, %%f11;\n",
                k, k, k,
                (k & 1) ? "shr.u32 %r9, %r9, 4; and.b32 %r9, %r9, 15;" : "and.b32 %r9, %r9, 15;",
                k, k, k, k, k, k, k);
        } else if (fixed_4bit) {
            ops_sb_add(&s,
                "    shr.u32 %%r17, %%r6, 1; cvt.u64.u32 %%rd11, %%r17;\n"
                "    add.u64 %%rd10, %%rd2, %%rd11; ld.global.u8 %%r9, [%%rd10];\n"
                "    add.u64 %%rd10, %%rd3, %%rd11; ld.global.u8 %%r10, [%%rd10];\n"
                "    %s\n"
                "    mad.wide.u32 %%rd11, %%r9, 4, %%rd14; ld.shared.f32 %%f11, [%%rd11];\n"
                "    mul.f32 %%f11, %%f11, %%f7;\n"
                "    cvt.rn.f32.u32 %%f12, %%r10; mul.f32 %%f12, %%f12, 0F3d888889;\n"
                "    mul.f32 %%f12, %%f12, %%f12; mul.f32 %%f12, %%f12, %%f8;\n"
                "    sub.f32 %%f13, 0F3f800000, %%f1; mul.f32 %%f11, %%f11, %%f1; fma.rn.f32 %%fm%d, %%f13, %%fg%d, %%f11;\n"
                "    sub.f32 %%f13, 0F3f800000, %%f2; mul.f32 %%f12, %%f12, %%f2; mul.f32 %%f14, %%fg%d, %%fg%d; fma.rn.f32 %%fv%d, %%f13, %%f14, %%f12;\n"
                "    max.f32 %%f_vs, %%f_vs, %%fv%d;\n"
                "    mul.f32 %%f13, %%fm%d, %%f5; mul.f32 %%f14, %%fv%d, %%f6; sqrt.rn.f32 %%f14, %%f14; add.f32 %%f14, %%f14, %%f3;\n"
                "    div.rn.f32 %%fu%d, %%f13, %%f14;\n",
                (k & 1) ? "shr.u32 %r9, %r9, 4; and.b32 %r9, %r9, 15; shr.u32 %r10, %r10, 4; and.b32 %r10, %r10, 15;"
                        : "and.b32 %r9, %r9, 15; and.b32 %r10, %r10, 15;",
                k, k, k, k, k, k, k, k, k);
        } else {
            ops_sb_add(&s,
                "    cvt.u64.u32 %%rd11, %%r6;\n"
                "    add.u64 %%rd10, %%rd2, %%rd11; ld.global.s8 %%rs0, [%%rd10];\n"
                "    add.u64 %%rd10, %%rd3, %%rd11; ld.global.u8 %%r10, [%%rd10];\n"
                "    cvt.rn.f32.s32 %%f11, %%rs0; mul.f32 %%f11, %%f11, 0F3c010204;\n"
                "    abs.f32 %%f17, %%f11; mul.f32 %%f11, %%f11, %%f17; mul.f32 %%f11, %%f11, %%f7;\n"
                "    cvt.rn.f32.u32 %%f12, %%r10; mul.f32 %%f12, %%f12, 0F3b808081;\n"
                "    mul.f32 %%f12, %%f12, %%f12; max.f32 %%f12, %%f12, 0F36810205; mul.f32 %%f12, %%f12, %%f8;\n"
                "    sub.f32 %%f13, 0F3f800000, %%f1; mul.f32 %%f11, %%f11, %%f1; fma.rn.f32 %%fm%d, %%f13, %%fg%d, %%f11;\n"
                "    sub.f32 %%f13, 0F3f800000, %%f2; mul.f32 %%f12, %%f12, %%f2; mul.f32 %%f14, %%fg%d, %%fg%d; fma.rn.f32 %%fv%d, %%f13, %%f14, %%f12;\n"
                "    max.f32 %%f_vs, %%f_vs, %%fv%d;\n"
                "    mul.f32 %%f13, %%fm%d, %%f5; mul.f32 %%f14, %%fv%d, %%f6; sqrt.rn.f32 %%f14, %%f14; add.f32 %%f14, %%f14, %%f3;\n"
                "    div.rn.f32 %%fu%d, %%f13, %%f14;\n",
                k, k, k, k, k, k, k, k, k);
        }
        ops_sb_add(&s,
            "    abs.f32 %%f17, %%fm%d; max.f32 %%f_ms, %%f_ms, %%f17;\n"
            "    mul.f32 %%f17, %%fu%d, %%fg%d; setp.gt.f32 %%p5, %%f17, 0F00000000;\n"
            "    selp.f32 %%f18, 0F3f800000, 0F00000000, %%p5;\n"
            "    add.f32 %%f_cm, %%f_cm, %%f18;\n"
            "    add.f32 %%f_ac, %%f_ac, 0F3f800000;\n"
            "$Lp1_%d:\n",
            k, k, k, k);
    }

    /* Block-wide reductions (256 elements across 64 threads) */
    ops_nv_emit_wg64_max_f32(&s, "%f_ms", "qom");
    if (!is_lion) ops_nv_emit_wg64_max_f32(&s, "%f_vs", "qov");
    ops_nv_emit_wg64_sum_f32(&s, "%f_cm", "qocm");
    ops_nv_emit_wg64_sum_f32(&s, "%f_ac", "qoac");
    ops_sb_puts(&s,
        "    setp.eq.u32 %p0, %r3, 0;\n"
        "    @%p0 st.global.f32 [%rd8], %f_ms;\n");
    if (!is_lion) {
        ops_sb_puts(&s,
            "    not.pred %p5, %p4; and.pred %p5, %p0, %p5;\n"
            "    @%p5 st.global.f32 [%rd9], %f_vs;\n");
    }
    ops_sb_puts(&s,
        "    max.f32 %f_ims, %f_ms, 0F0d800000; rcp.rn.f32 %f_ims, %f_ims;\n"
        "    max.f32 %f_ivs, %f_vs, 0F0d800000; rcp.rn.f32 %f_ivs, %f_ivs;\n"
        "    max.f32 %f_ac, %f_ac, 0F3f800000; div.rn.f32 %f_cscale, %f_cm, %f_ac;\n"
        "    max.f32 %f_cscale, %f_cscale, 0F322bcc77; rcp.rn.f32 %f_cscale, %f_cscale;\n");

    /* Pass 2: Cautious mask + CWD + BF16/F32 param writeback + quantized state writeback */
    for (int k = 0; k < 4; ++k) {
        char fp_reg[8], fu_reg[8], fm_reg[8], lbl[24], nib_m[8], nib_v[8];
        snprintf(fp_reg, sizeof(fp_reg), "%%fp%d", k);
        snprintf(fu_reg, sizeof(fu_reg), "%%fu%d", k);
        snprintf(fm_reg, sizeof(fm_reg), "%%fm%d", k);
        snprintf(lbl, sizeof(lbl), "qo%d", k);
        snprintf(nib_m, sizeof(nib_m), "%%rm%d", k & 1);
        snprintf(nib_v, sizeof(nib_v), "%%rv%d", k & 1);
        ops_sb_add(&s,
            "    add.u32 %%r6, %%r14, %d;\n"
            "    mov.u32 %s, 7; mov.u32 %s, 0;\n"
            "    setp.ge.u32 %%p0, %%r6, %%r0; @%%p0 bra $Lp2_%d;\n"
            "    @!%%p7 bra $Lnc_%d;\n"
            "    mul.f32 %%f14, %%fu%d, %%fg%d; setp.gt.f32 %%p5, %%f14, 0F00000000;\n"
            "    mul.f32 %%f15, %%fu%d, %%f_cscale;\n"
            "    selp.f32 %%fu%d, %%f15, 0F00000000, %%p5;\n"
            "$Lnc_%d:\n",
            k, nib_m, nib_v, k, k, k, k, k, k, k);
        emit_nv_apply_update_cwd(&s, fp_reg, fu_reg, "%f0", "%f4", "%p8", lbl);
        ops_sb_add(&s,
            "    cvt.u64.u32 %%rd15, %%r6; add.u64 %%rd15, %%rd6, %%rd15;\n"
            "    @%%p1 bra $Lsbf_%d;\n"
            "    mad.wide.u32 %%rd10, %%r6, 4, %%rd0; st.global.f32 [%%rd10], %%fp%d; bra $Lqenc_%d;\n"
            "$Lsbf_%d:\n"
            "    mad.wide.u32 %%rd10, %%r6, 2, %%rd0;\n",
            k, k, k, k);
        emit_bf16_sr_store(&s, fp_reg, "%rd7", "%rd15", "%p3", "%rd10", lbl);
        ops_sb_add(&s, "$Lqenc_%d:\n", k);

        if (is_lion) {
            ops_sb_add(&s, "    @%%p6 bra $Llq4_%d;\n", k);
            /* 8-bit sqrt-companded SR m_q (stream 1) */
            ops_nv_emit_splitmix64_u32(&s, "%rd12", "%rd15", "%r9");
            ops_sb_add(&s,
                "    shr.u32 %%r9, %%r9, 8; cvt.rn.f32.u32 %%f14, %%r9; mul.f32 %%f14, %%f14, 0F33800000;\n"
                "    abs.f32 %%f15, %%fm%d; mul.f32 %%f15, %%f15, %%f_ims; sqrt.rn.f32 %%f15, %%f15;\n"
                "    mul.f32 %%f15, %%f15, 0F42fe0000; add.f32 %%f15, %%f15, %%f14;\n"
                "    max.f32 %%f15, %%f15, 0F00000000; min.f32 %%f15, %%f15, 0F42fe0000;\n"
                "    cvt.rzi.u32.f32 %%r10, %%f15; sub.u32 %%r11, 0, %%r10;\n"
                "    setp.lt.f32 %%p5, %%fm%d, 0F00000000; selp.u32 %%r10, %%r11, %%r10, %%p5;\n"
                "    cvt.u64.u32 %%rd11, %%r6; add.u64 %%rd11, %%rd2, %%rd11; st.global.u8 [%%rd11], %%r10;\n"
                "    bra $Lp2_%d;\n"
                "$Llq4_%d:\n",
                k, k, k, k);
            emit_nv_nf4_encode(&s, fm_reg, "%f_ms", "%f_ims", "%rd14", nib_m);
        } else if (fixed_4bit) {
            /* 4-bit NF4 m_q4 + exact ZIP-SR preconditioner-space SR v_q4 (stream 2) */
            emit_nv_nf4_encode(&s, fm_reg, "%f_ms", "%f_ims", "%rd14", nib_m);
            ops_nv_emit_splitmix64_u32(&s, "%rd13", "%rd15", "%r9");
            ops_sb_add(&s,
                "    shr.u32 %%r9, %%r9, 8; cvt.rn.f32.u32 %%f14, %%r9; mul.f32 %%f14, %%f14, 0F33800000;\n"
                "    max.f32 %%f15, %%fv%d, 0F00000000;\n"
                "    mul.f32 %%f16, %%f15, %%f_ivs; min.f32 %%f16, %%f16, 0F3f800000;\n"
                "    sqrt.rn.f32 %%f16, %%f16; mul.f32 %%f16, %%f16, 0F41700000;\n"
                "    cvt.rzi.u32.f32 %%r10, %%f16; min.u32 %%r10, %%r10, 14;\n"
                "    add.u32 %%r11, %%r10, 1;\n"
                "    sqrt.rn.f32 %%f17, %%f_vs; mul.f32 %%f17, %%f17, %%f_ibc2;\n"
                "    cvt.rn.f32.u32 %%f18, %%r10; mul.f32 %%f18, %%f18, 0F3d888889;\n"
                "    fma.rn.f32 %%f18, %%f18, %%f17, %%f3; rcp.rn.f32 %%f18, %%f18;\n"
                "    cvt.rn.f32.u32 %%f19, %%r11; mul.f32 %%f19, %%f19, 0F3d888889;\n"
                "    fma.rn.f32 %%f19, %%f19, %%f17, %%f3; rcp.rn.f32 %%f19, %%f19;\n"
                "    sqrt.rn.f32 %%f16, %%f15; fma.rn.f32 %%f16, %%f16, %%f_ibc2, %%f3; rcp.rn.f32 %%f16, %%f16;\n"
                "    sub.f32 %%f17, %%f18, %%f19; sub.f32 %%f18, %%f18, %%f16;\n"
                "    max.f32 %%f17, %%f17, 0F0d800000; div.rn.f32 %%f18, %%f18, %%f17;\n"
                "    max.f32 %%f18, %%f18, 0F00000000; min.f32 %%f18, %%f18, 0F3f800000;\n"
                "    setp.lt.f32 %%p5, %%f14, %%f18; selp.u32 %s, %%r11, %%r10, %%p5;\n"
                "    setp.le.f32 %%p5, %%fv%d, 0F00000000; selp.u32 %s, 0, %s, %%p5;\n"
                "    setp.ge.f32 %%p5, %%fv%d, %%f_vs; selp.u32 %s, 15, %s, %%p5;\n"
                "    setp.le.f32 %%p5, %%f_vs, 0F0d800000; selp.u32 %s, 0, %s, %%p5;\n",
                k, nib_v, k, nib_v, nib_v, k, nib_v, nib_v, nib_v, nib_v);
        } else {
            /* 8-bit sqrt-companded SR m_q (stream 1) and v_q (stream 2) */
            ops_nv_emit_splitmix64_u32(&s, "%rd12", "%rd15", "%r9");
            ops_sb_add(&s,
                "    shr.u32 %%r9, %%r9, 8; cvt.rn.f32.u32 %%f14, %%r9; mul.f32 %%f14, %%f14, 0F33800000;\n"
                "    abs.f32 %%f15, %%fm%d; mul.f32 %%f15, %%f15, %%f_ims; sqrt.rn.f32 %%f15, %%f15;\n"
                "    mul.f32 %%f15, %%f15, 0F42fe0000; add.f32 %%f15, %%f15, %%f14;\n"
                "    max.f32 %%f15, %%f15, 0F00000000; min.f32 %%f15, %%f15, 0F42fe0000;\n"
                "    cvt.rzi.u32.f32 %%r10, %%f15; sub.u32 %%r11, 0, %%r10;\n"
                "    setp.lt.f32 %%p5, %%fm%d, 0F00000000; selp.u32 %%r10, %%r11, %%r10, %%p5;\n"
                "    cvt.u64.u32 %%rd11, %%r6; add.u64 %%rd11, %%rd2, %%rd11; st.global.u8 [%%rd11], %%r10;\n",
                k, k);
            ops_nv_emit_splitmix64_u32(&s, "%rd13", "%rd15", "%r9");
            ops_sb_add(&s,
                "    shr.u32 %%r9, %%r9, 8; cvt.rn.f32.u32 %%f14, %%r9; mul.f32 %%f14, %%f14, 0F33800000;\n"
                "    max.f32 %%f15, %%fv%d, 0F00000000; mul.f32 %%f15, %%f15, %%f_ivs; sqrt.rn.f32 %%f15, %%f15;\n"
                "    mul.f32 %%f15, %%f15, 0F437f0000; add.f32 %%f15, %%f15, %%f14;\n"
                "    max.f32 %%f15, %%f15, 0F00000000; min.f32 %%f15, %%f15, 0F437f0000;\n"
                "    cvt.rzi.u32.f32 %%r10, %%f15;\n"
                "    cvt.u64.u32 %%rd11, %%r6; add.u64 %%rd11, %%rd3, %%rd11; st.global.u8 [%%rd11], %%r10;\n",
                k);
        }

        ops_sb_add(&s, "$Lp2_%d:\n", k);
        if ((k & 1) == 1 && need_nf4) {
            if (is_lion) ops_sb_add(&s, "    @!%%p6 bra $Lpk_%d;\n", k);
            ops_sb_add(&s,
                "    add.u32 %%r6, %%r14, %d; setp.ge.u32 %%p0, %%r6, %%r0; @%%p0 bra $Lpk_%d;\n"
                "    shl.b32 %%rm1, %%rm1, 4; or.b32 %%rm0, %%rm0, %%rm1;\n"
                "    shr.u32 %%r17, %%r6, 1; cvt.u64.u32 %%rd11, %%r17;\n"
                "    add.u64 %%rd10, %%rd2, %%rd11; st.global.u8 [%%rd10], %%rm0;\n",
                k - 1, k);
            if (!is_lion) {
                ops_sb_puts(&s,
                    "    shl.b32 %rv1, %rv1, 4; or.b32 %rv0, %rv0, %rv1;\n"
                    "    add.u64 %rd10, %rd3, %rd11; st.global.u8 [%rd10], %rv0;\n");
            }
            ops_sb_add(&s, "$Lpk_%d:\n", k);
        }
    }
    ops_sb_puts(&s, "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_opt_muon_mom(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_opt_muon_mom", 40u, 64u);
    ops_sb_puts(&s,
        "    .shared .align 4 .b8 _red[8];\n"
        "    .reg .pred %p<3>, %p_rt0;\n    .reg .b16 %h0;\n"
        "    .reg .u32 %r<8>, %r_rt<3>;\n    .reg .u64 %rd<7>;\n    .reg .f32 %f<8>, %f_rt0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* grad */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* mom */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* x */
        "    ld.param.u32 %r0,  [ka+24];\n"  /* slices */
        "    ld.param.u32 %r1,  [ka+28];\n"  /* slice_elems */
        "    ld.param.u32 %r2,  [ka+32];\n"  /* flags */
        "    ld.param.f32 %f0,  [ka+36];\n"  /* beta1 */
        "    mov.u32 %r3, %ctaid.x; mov.u32 %r4, %tid.x;\n"
        "    setp.ge.u32 %p0, %r3, %r0; @%p0 bra $Ldone;\n"
        "    and.b32 %r5, %r2, 1; setp.ne.u32 %p1, %r5, 0;\n"
        "    mul.lo.u32 %r6, %r3, %r1; mov.f32 %f1, 0F00000000; mov.u32 %r7, %r4;\n"
        "$Ll:\n"
        "    setp.ge.u32 %p0, %r7, %r1; @%p0 bra $Lld;\n"
        "    add.u32 %r5, %r6, %r7;\n"
        "    @%p1 bra $Lbf;\n"
        "    mad.wide.u32 %rd3, %r5, 4, %rd0; ld.global.f32 %f2, [%rd3]; bra $Lgd;\n"
        "$Lbf:\n"
        "    mad.wide.u32 %rd3, %r5, 2, %rd0; ld.global.u16 %h0, [%rd3]; cvt.u32.u16 %r5, %h0; shl.b32 %r5, %r5, 16; mov.b32 %f2, %r5;\n"
        "$Lgd:\n"
        "    add.u32 %r5, %r6, %r7; mad.wide.u32 %rd4, %r5, 4, %rd1; ld.global.f32 %f3, [%rd4];\n"
        "    sub.f32 %f4, 0F3f800000, %f0; mul.f32 %f3, %f3, %f0; fma.rn.f32 %f3, %f4, %f2, %f3;\n"
        "    st.global.f32 [%rd4], %f3; fma.rn.f32 %f1, %f3, %f3, %f1; add.u32 %r7, %r7, 64; bra $Ll;\n"
        "$Lld:\n");
    ops_nv_emit_wg64_sum_f32(&s, "%f1", "mmom");
    ops_sb_puts(&s,
        "    add.f32 %f1, %f1, 0F33d6bf95; rsqrt.approx.f32 %f5, %f1;\n"
        "    mov.u32 %r7, %r4;\n"
        "$Ln:\n"
        "    setp.ge.u32 %p0, %r7, %r1; @%p0 bra $Ldone;\n"
        "    add.u32 %r5, %r6, %r7;\n"
        "    mad.wide.u32 %rd4, %r5, 4, %rd1; ld.global.f32 %f3, [%rd4];\n"
        "    mul.f32 %f3, %f3, %f5; mad.wide.u32 %rd5, %r5, 4, %rd2; st.global.f32 [%rd5], %f3;\n"
        "    add.u32 %r7, %r7, 64; bra $Ln;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_opt_mat_gemm_f32(int is_fast) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, is_fast ? "ops_opt_mat_gemm_f32_mfma" : "ops_opt_mat_gemm_f32", 48u, 256u);
    ops_sb_puts(&s,
        "    .reg .pred %p<4>;\n    .reg .u32 %r<22>;\n    .reg .u64 %rd<7>;\n    .reg .f32 %f<4>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* a */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* b */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* c */
        "    ld.param.u32 %r0,  [ka+24];\n"  /* slices */
        "    ld.param.u32 %r1,  [ka+28];\n"  /* M */
        "    ld.param.u32 %r2,  [ka+32];\n"  /* N */
        "    ld.param.u32 %r3,  [ka+36];\n"  /* K */
        "    ld.param.u32 %r4,  [ka+40];\n"  /* flags: bit0=ta, bit1=tb */
        "    mov.u32 %r5, %ctaid.z; setp.ge.u32 %p0, %r5, %r0; @%p0 bra $Ldone;\n"
        "    mul.lo.u32 %r6, %r5, %r1; mul.lo.u32 %r6, %r6, %r3;\n" /* a_slice_off */
        "    mul.lo.u32 %r7, %r5, %r3; mul.lo.u32 %r7, %r7, %r2;\n" /* b_slice_off */
        "    mul.lo.u32 %r8, %r5, %r1; mul.lo.u32 %r8, %r8, %r2;\n" /* c_slice_off */
        "    and.b32 %r9, %r4, 1; setp.ne.u32 %p1, %r9, 0;\n"
        "    and.b32 %r9, %r4, 2; setp.ne.u32 %p2, %r9, 0;\n"
        "    mov.u32 %r10, %tid.x;\n");
    if (is_fast) {
        ops_sb_puts(&s,
            "    mov.u32 %r11, %ctaid.y; shl.b32 %r11, %r11, 6;\n"
            "    mov.u32 %r12, %ctaid.x; shl.b32 %r12, %r12, 6;\n"
            "    mov.u32 %r13, 0;\n"
            "$Lt:\n    setp.ge.u32 %p0, %r13, 16; @%p0 bra $Ldone;\n"
            "    shl.b32 %r14, %r13, 8; add.u32 %r14, %r14, %r10;\n"
            "    shr.u32 %r15, %r14, 6; add.u32 %r15, %r15, %r11;\n"
            "    and.b32 %r16, %r14, 63; add.u32 %r16, %r16, %r12;\n");
    } else {
        ops_sb_puts(&s,
            "    shr.u32 %r15, %r10, 4; mov.u32 %r11, %ctaid.y; shl.b32 %r11, %r11, 4; add.u32 %r15, %r15, %r11;\n"
            "    and.b32 %r16, %r10, 15; mov.u32 %r12, %ctaid.x; shl.b32 %r12, %r12, 4; add.u32 %r16, %r16, %r12;\n"
            "    setp.ge.u32 %p0, %r15, %r1; @%p0 bra $Ldone;\n"
            "    setp.ge.u32 %p0, %r16, %r2; @%p0 bra $Ldone;\n");
    }
    ops_sb_puts(&s,
        "    mov.f32 %f0, 0F00000000; mov.u32 %r17, 0;\n"
        "$Lk:\n"
        "    setp.ge.u32 %p0, %r17, %r3; @%p0 bra $Lkd;\n"
        "    @%p1 bra $Lta; mad.lo.u32 %r18, %r15, %r3, %r17; bra $Ltad;\n"
        "$Lta:\n    mad.lo.u32 %r18, %r17, %r1, %r15;\n"
        "$Ltad:\n   add.u32 %r18, %r18, %r6; mad.wide.u32 %rd3, %r18, 4, %rd0; ld.global.f32 %f1, [%rd3];\n"
        "    @%p2 bra $Ltb; mad.lo.u32 %r19, %r17, %r2, %r16; bra $Ltbd;\n"
        "$Ltb:\n    mad.lo.u32 %r19, %r16, %r3, %r17;\n"
        "$Ltbd:\n   add.u32 %r19, %r19, %r7; mad.wide.u32 %rd4, %r19, 4, %rd1; ld.global.f32 %f2, [%rd4];\n"
        "    fma.rn.f32 %f0, %f1, %f2, %f0; add.u32 %r17, %r17, 1; bra $Lk;\n"
        "$Lkd:\n"
        "    mad.lo.u32 %r20, %r15, %r2, %r16; add.u32 %r20, %r20, %r8;\n"
        "    mad.wide.u32 %rd5, %r20, 4, %rd2; st.global.f32 [%rd5], %f0;\n");
    if (is_fast) ops_sb_puts(&s, "    add.u32 %r13, %r13, 1; bra $Lt;\n");
    ops_sb_puts(&s, "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_opt_gram_poly(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_opt_gram_poly", 48u, 256u);
    ops_sb_puts(&s,
        "    .reg .pred %p<2>;\n    .reg .u32 %r<8>;\n    .reg .u64 %rd<7>;\n    .reg .f32 %f<6>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* a */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* a2 */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* b */
        "    ld.param.u32 %r0,  [ka+24];\n"  /* slices */
        "    ld.param.u32 %r1,  [ka+28];\n"  /* dim */
        "    ld.param.f32 %f0,  [ka+32];\n"  /* ca */
        "    ld.param.f32 %f1,  [ka+36];\n"  /* cb */
        "    ld.param.f32 %f2,  [ka+40];\n"  /* cc */
        "    mov.u32 %r2, %tid.x; shr.u32 %r3, %r2, 4; and.b32 %r4, %r2, 15;\n"
        "    mov.u32 %r5, %ctaid.y; shl.b32 %r5, %r5, 4; add.u32 %r3, %r3, %r5;\n"
        "    mov.u32 %r6, %ctaid.x; shl.b32 %r6, %r6, 4; add.u32 %r4, %r4, %r6;\n"
        "    mov.u32 %r7, %ctaid.z;\n"
        "    setp.ge.u32 %p0, %r3, %r1; @%p0 bra $Ldone;\n"
        "    setp.ge.u32 %p0, %r4, %r1; @%p0 bra $Ldone;\n"
        "    mul.lo.u32 %r5, %r7, %r1; mul.lo.u32 %r5, %r5, %r1; mad.lo.u32 %r6, %r3, %r1, %r4; add.u32 %r5, %r5, %r6;\n"
        "    mad.wide.u32 %rd3, %r5, 4, %rd0; ld.global.f32 %f3, [%rd3];\n"
        "    mad.wide.u32 %rd4, %r5, 4, %rd1; ld.global.f32 %f4, [%rd4];\n"
        "    mul.f32 %f5, %f1, %f3; fma.rn.f32 %f5, %f2, %f4, %f5;\n"
        "    setp.eq.u32 %p1, %r3, %r4; @%p1 add.f32 %f5, %f5, %f0;\n"
        "    mad.wide.u32 %rd5, %r5, 4, %rd2; st.global.f32 [%rd5], %f5;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_opt_muon_apply(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_opt_muon_apply", 56u, 64u);
    ops_sb_puts(&s,
        "    .reg .pred %p<5>, %p_rt0;\n    .reg .b16 %h0;\n"
        "    .reg .u32 %r<8>, %r_rt<3>;\n    .reg .u64 %rd<7>, %rd_rt<2>;\n    .reg .f32 %f<8>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* param */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* upd */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* elem_offset */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* key0 */
        "    ld.param.u32 %r0,  [ka+32];\n"  /* numel */
        "    ld.param.u32 %r1,  [ka+36];\n"  /* flags */
        "    ld.param.f32 %f0,  [ka+40];\n"  /* lr */
        "    ld.param.f32 %f1,  [ka+44];\n"  /* wd */
        "    ld.param.f32 %f2,  [ka+48];\n"  /* scale */
        "    mov.u32 %r2, %ctaid.x; shl.b32 %r2, %r2, 6; mov.u32 %r3, %tid.x; add.u32 %r2, %r2, %r3;\n"
        "    setp.ge.u32 %p0, %r2, %r0; @%p0 bra $Ldone;\n"
        "    and.b32 %r4, %r1, 1; setp.ne.u32 %p1, %r4, 0;\n"
        "    and.b32 %r4, %r1, 4; setp.ne.u32 %p2, %r4, 0;\n"
        "    @%p1 bra $Lbf;\n"
        "    mad.wide.u32 %rd4, %r2, 4, %rd0; ld.global.f32 %f3, [%rd4]; bra $Lpd;\n"
        "$Lbf:\n"
        "    mad.wide.u32 %rd4, %r2, 2, %rd0; ld.global.u16 %h0, [%rd4]; cvt.u32.u16 %r5, %h0; shl.b32 %r5, %r5, 16; mov.b32 %f3, %r5;\n"
        "$Lpd:\n"
        "    mad.wide.u32 %rd5, %r2, 4, %rd1; ld.global.f32 %f4, [%rd5]; mul.f32 %f4, %f4, %f2;\n"
        "    mul.f32 %f5, %f1, %f3;\n"
        "    and.b32 %r6, %r1, 65536; setp.eq.u32 %p3, %r6, 0; @%p3 bra $Lnc;\n"
        "    mul.f32 %f6, %f4, %f3; setp.lt.f32 %p3, %f6, 0F00000000; @%p3 mov.f32 %f5, 0F00000000;\n"
        "    setp.le.f32 %p3, %f1, 0F00000000; @%p3 mov.f32 %f5, 0F00000000;\n"
        "$Lnc:\n"
        "    add.f32 %f4, %f4, %f5; neg.f32 %f4, %f4; fma.rn.f32 %f3, %f0, %f4, %f3;\n"
        "    @%p1 bra $Lsbf;\n"
        "    st.global.f32 [%rd4], %f3; bra $Ldone;\n"
        "$Lsbf:\n"
        "    cvt.u64.u32 %rd6, %r2; add.u64 %rd6, %rd2, %rd6;\n");
    emit_bf16_sr_store(&s, "%f3", "%rd3", "%rd6", "%p2", "%rd4", "mapp");
    ops_sb_puts(&s, "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_opt_dion3_norm(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_opt_dion3_norm", 24u, 256u);
    ops_sb_puts(&s,
        "    .reg .pred %p0;\n    .reg .u32 %r<4>;\n    .reg .u64 %rd<4>;\n    .reg .f32 %f<4>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* mom */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* lowrank */
        "    ld.param.u32 %r0,  [ka+16];\n"  /* numel */
        "    ld.param.f32 %f0,  [ka+20];\n"  /* feedback_scale */
        "    mov.u32 %r1, %ctaid.x; shl.b32 %r1, %r1, 8; mov.u32 %r2, %tid.x; add.u32 %r1, %r1, %r2;\n"
        "    setp.ge.u32 %p0, %r1, %r0; @%p0 bra $Ldone;\n"
        "    mad.wide.u32 %rd2, %r1, 4, %rd0; ld.global.f32 %f1, [%rd2];\n"
        "    mad.wide.u32 %rd3, %r1, 4, %rd1; ld.global.f32 %f2, [%rd3];\n"
        "    neg.f32 %f3, %f0; fma.rn.f32 %f1, %f3, %f2, %f1; st.global.f32 [%rd2], %f1;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

const char *ops_nv_opt_kernel_src(enum kiln_ops_kid kid, char **owned_out) {
    *owned_out = NULL;
    char *s = NULL;
    switch (kid) {
    case OPS_KID_OPT_ADAMW:             s = gen_nv_opt_adamw(); break;
    case OPS_KID_OPT_ADAMW8BIT:
    case OPS_KID_OPT_ADAMW4BIT:
    case OPS_KID_OPT_LION_Q:            s = gen_nv_opt_quant(kid); break;
    case OPS_KID_OPT_MUON_MOM:          s = gen_nv_opt_muon_mom(); break;
    case OPS_KID_OPT_MAT_GEMM_F32:      s = gen_nv_opt_mat_gemm_f32(0); break;
    case OPS_KID_OPT_MAT_GEMM_F32_MFMA: s = gen_nv_opt_mat_gemm_f32(1); break;
    case OPS_KID_OPT_GRAM_POLY:         s = gen_nv_opt_gram_poly(); break;
    case OPS_KID_OPT_MUON_APPLY:        s = gen_nv_opt_muon_apply(); break;
    case OPS_KID_OPT_DION3_NORM:        s = gen_nv_opt_dion3_norm(); break;
    default: return NULL;
    }
    *owned_out = s;
    return s;
}
