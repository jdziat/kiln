/* SPDX-License-Identifier: MIT */
/* libkiln_ops NVIDIA Blackwell (sm_121a) PTX 8.8 Module 4:
 * Bit-exact SplitMix64 BF16+SR AdamW, 8-bit AdamW, 4-bit ZIP-SR AdamW,
 * 8/4-bit Lion, Polar Express Muon (Momentum, Mat GEMM F32, Gram Poly,
 * Apply), and Dion3 Low-Rank Error Feedback Normalization. */
#include "ops_nv_common.h"

#include <stdio.h>
#include <stdlib.h>

/* Emit BF16 stochastic rounding (when sr_pred is true) or RN into %h0 from %f_val
 * using SplitMix64 RNG key64 + idx64. Scratch: %rd_rt0, %rd_rt1, %r_rt0, %r_rt1. */
static void emit_bf16_sr_store(struct ops_sb *s, const char *fval,
                               const char *key64, const char *idx64,
                               const char *sr_pred, const char *dst_ptr,
                               const char *lbl) {
    ops_sb_add(s, "    @!%s bra $L%s_rn;\n", sr_pred, lbl);
    ops_nv_emit_splitmix64_u32(s, key64, idx64, "%r_rt0");
    ops_sb_add(s,
        "    mov.b32 %%r_rt1, %s;\n"
        "    and.b32 %%r_rt0, %%r_rt0, 0xffff;\n"
        "    add.u32 %%r_rt1, %%r_rt1, %%r_rt0;\n"
        "    shr.u32 %%r_rt1, %%r_rt1, 16;\n"
        "    cvt.u16.u32 %%h0, %%r_rt1;\n"
        "    bra $L%s_st;\n"
        "$L%s_rn:\n"
        "    cvt.rn.bf16.f32 %%h0, %s;\n"
        "$L%s_st:\n"
        "    st.global.u16 [%s], %%h0;\n",
        fval, lbl, lbl, fval, lbl, dst_ptr);
}

static char *gen_nv_opt_adamw(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_opt_adamw", 120u, 64u);
    ops_sb_puts(&s,
        "    .reg .pred %p<6>, %p_rt0;\n    .reg .b16 %h<2>;\n"
        "    .reg .u32 %r<10>, %r_rt<3>;\n    .reg .u64 %rd<12>, %rd_rt<2>;\n    .reg .f32 %f<16>, %f_rt0;\n"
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
        "    setp.ge.u32 %p0, %r2, %r0; @%p0 bra $Ldone;\n"
        "    and.b32 %r4, %r1, 1; setp.ne.u32 %p1, %r4, 0;\n" /* p_bf16 */
        "    and.b32 %r4, %r1, 2; setp.ne.u32 %p2, %r4, 0;\n" /* g_bf16 */
        "    and.b32 %r4, %r1, 4; setp.ne.u32 %p3, %r4, 0;\n" /* sr */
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
        "    mul.f32 %f12, %f10, %f6; sqrt.approx.f32 %f12, %f12; add.f32 %f12, %f12, %f3;\n"
        "    div.approx.f32 %f13, %f11, %f12;\n" /* upd */
        "    /* Optional Cautious (bit8) / CWD (bit16) */\n"
        "    and.b32 %r6, %r1, 256; setp.eq.u32 %p4, %r6, 0; @%p4 bra $Lncaut;\n"
        "    mul.f32 %f14, %f13, %f8; setp.le.f32 %p4, %f14, 0F00000000; @%p4 mov.f32 %f13, 0F00000000;\n"
        "$Lncaut:\n"
        "    mul.f32 %f14, %f4, %f7;\n" /* wd * p */
        "    and.b32 %r6, %r1, 65536; setp.eq.u32 %p5, %r6, 0; @%p5 bra $Lncwd;\n"
        "    mul.f32 %f15, %f13, %f7; setp.le.f32 %p5, %f15, 0F00000000; @%p5 mov.f32 %f14, 0F00000000;\n"
        "$Lncwd:\n"
        "    add.f32 %f13, %f13, %f14; neg.f32 %f13, %f13; fma.rn.f32 %f7, %f0, %f13, %f7;\n"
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
    ops_nv_ptx_header(&s, name, 120u, 64u);
    ops_sb_puts(&s,
        "    .shared .align 4 .b8 _red[8];\n"
        "    .reg .pred %p<7>, %p_rt0;\n    .reg .b16 %h<2>;\n"
        "    .reg .u32 %r<20>, %r_rt<3>;\n    .reg .u64 %rd<14>, %rd_rt<2>;\n"
        "    .reg .f32 %f<20>, %fm<4>, %fv<4>, %f_rt0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* param */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* grad */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* m_q */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* v_q */
        "    ld.param.u64 %rd4, [ka+32];\n"  /* ms */
        "    ld.param.u64 %rd5, [ka+40];\n"  /* vs */
        "    ld.param.u64 %rd6, [ka+48];\n"  /* elem_offset */
        "    ld.param.u64 %rd7, [ka+56];\n"  /* key0 */
        "    ld.param.u32 %r0,  [ka+80];\n"  /* numel */
        "    ld.param.u32 %r1,  [ka+84];\n"  /* flags */
        "    ld.param.f32 %f0,  [ka+88];\n"  /* lr */
        "    ld.param.f32 %f1,  [ka+92];\n"  /* beta1 */
        "    ld.param.f32 %f2,  [ka+96];\n"  /* beta2 */
        "    ld.param.f32 %f3,  [ka+100];\n" /* eps */
        "    ld.param.f32 %f4,  [ka+104];\n" /* wd */
        "    ld.param.f32 %f5,  [ka+108];\n" /* b1h */
        "    ld.param.f32 %f6,  [ka+112];\n" /* b2h */
        "    mov.u32 %r2, %ctaid.x;\n"       /* block of 256 elems */
        "    mov.u32 %r3, %tid.x;\n"         /* 0..63, owns 4 consecutive elems */
        "    shl.b32 %r14, %r2, 8; shl.b32 %r15, %r3, 2; add.u32 %r14, %r14, %r15;\n" /* base */
        "    and.b32 %r4, %r1, 1; setp.ne.u32 %p1, %r4, 0;\n" /* p_bf16 */
        "    and.b32 %r4, %r1, 2; setp.ne.u32 %p2, %r4, 0;\n" /* g_bf16 */
        "    and.b32 %r4, %r1, 4; setp.ne.u32 %p3, %r4, 0;\n" /* sr */
        "    mad.wide.u32 %rd8, %r2, 4, %rd4; ld.global.f32 %f7, [%rd8];\n" /* m_scale */
        "    mov.f32 %f8, 0F00000000;\n"
        "    setp.eq.u64 %p4, %rd5, 0; @%p4 bra $Lnvs;\n"
        "    mad.wide.u32 %rd9, %r2, 4, %rd5; ld.global.f32 %f8, [%rd9];\n" /* v_scale */
        "$Lnvs:\n");
    if (is_lion) {
        ops_sb_puts(&s, "    shr.u32 %r16, %r1, 24; and.b32 %r16, %r16, 1; setp.ne.u32 %p6, %r16, 0;\n");
    } else if (fixed_4bit) {
        ops_sb_puts(&s, "    setp.eq.u32 %p6, 1, 1;\n");
    } else {
        ops_sb_puts(&s, "    setp.eq.u32 %p6, 0, 1;\n");
    }
    ops_sb_puts(&s,
        "    mov.f32 %f15, 0F00000000; mov.f32 %f16, 0F00000000;\n"
        "    mov.f32 %fm0, 0F00000000; mov.f32 %fm1, 0F00000000; mov.f32 %fm2, 0F00000000; mov.f32 %fm3, 0F00000000;\n"
        "    mov.f32 %fv0, 0F00000000; mov.f32 %fv1, 0F00000000; mov.f32 %fv2, 0F00000000; mov.f32 %fv3, 0F00000000;\n");
    for (int k = 0; k < 4; ++k) {
        ops_sb_add(&s,
            "    add.u32 %%r6, %%r14, %d;\n"
            "    setp.ge.u32 %%p0, %%r6, %%r0; @%%p0 bra $Lp1_%d;\n"
            "    @%%p1 bra $Lpbf_%d;\n"
            "    mad.wide.u32 %%rd10, %%r6, 4, %%rd0; ld.global.f32 %%f9, [%%rd10]; bra $Lpd_%d;\n"
            "$Lpbf_%d:\n"
            "    mad.wide.u32 %%rd10, %%r6, 2, %%rd0; ld.global.u16 %%h0, [%%rd10]; cvt.u32.u16 %%r8, %%h0; shl.b32 %%r8, %%r8, 16; mov.b32 %%f9, %%r8;\n"
            "$Lpd_%d:\n"
            "    @%%p2 bra $Lgbf_%d;\n"
            "    mad.wide.u32 %%rd11, %%r6, 4, %%rd1; ld.global.f32 %%f10, [%%rd11]; bra $Lgd_%d;\n"
            "$Lgbf_%d:\n"
            "    mad.wide.u32 %%rd11, %%r6, 2, %%rd1; ld.global.u16 %%h1, [%%rd11]; cvt.u32.u16 %%r8, %%h1; shl.b32 %%r8, %%r8, 16; mov.b32 %%f10, %%r8;\n"
            "$Lgd_%d:\n"
            "    @%%p6 bra $Lm4_%d;\n"
            "    cvt.u64.u32 %%rd11, %%r6; add.u64 %%rd11, %%rd2, %%rd11; ld.global.s8 %%r9, [%%rd11];\n"
            "    cvt.rn.f32.s32 %%f11, %%r9; mul.f32 %%f11, %%f11, 0F3c010204;\n"
            "    abs.f32 %%f17, %%f11; mul.f32 %%f11, %%f11, %%f17; mul.f32 %%f11, %%f11, %%f7; bra $Lmd_%d;\n"
            "$Lm4_%d:\n"
            "    shr.u32 %%r17, %%r6, 1; cvt.u64.u32 %%rd11, %%r17; add.u64 %%rd11, %%rd2, %%rd11; ld.global.u8 %%r9, [%%rd11];\n"
            "    %s\n"
            "    sub.s32 %%r9, %%r9, 8; cvt.rn.f32.s32 %%f11, %%r9; mul.f32 %%f11, %%f11, 0F3e124925;\n"
            "    abs.f32 %%f17, %%f11; mul.f32 %%f11, %%f11, %%f17; mul.f32 %%f11, %%f11, %%f7;\n"
            "$Lmd_%d:\n",
            k, k, k, k, k, k, k, k, k, k, k, k, k,
            (k & 1) ? "shr.u32 %r9, %r9, 4; and.b32 %r9, %r9, 15;" : "and.b32 %r9, %r9, 15;",
            k);
        if (is_lion) {
            ops_sb_add(&s,
                "    sub.f32 %%f13, 0F3f800000, %%f1; mul.f32 %%f14, %%f1, %%f11; fma.rn.f32 %%f14, %%f13, %%f10, %%f14;\n"
                "    setp.gt.f32 %%p5, %%f14, 0F00000000; selp.f32 %%f12, 0F3f800000, 0Fbf800000, %%p5;\n"
                "    setp.eq.f32 %%p5, %%f14, 0F00000000; @%%p5 mov.f32 %%f12, 0F00000000;\n"
                "    sub.f32 %%f13, 0F3f800000, %%f2; mul.f32 %%f11, %%f2, %%f11; fma.rn.f32 %%f11, %%f13, %%f10, %%f11;\n"
                "    mov.f32 %%fm%d, %%f11;\n", k);
        } else {
            ops_sb_add(&s,
                "    @%%p6 bra $Lv4_%d;\n"
                "    cvt.u64.u32 %%rd11, %%r6; add.u64 %%rd11, %%rd3, %%rd11; ld.global.u8 %%r10, [%%rd11];\n"
                "    cvt.rn.f32.u32 %%f12, %%r10; mul.f32 %%f12, %%f12, 0F3b808081;\n"
                "    mul.f32 %%f12, %%f12, %%f12; max.f32 %%f12, %%f12, 0F36810205; mul.f32 %%f12, %%f12, %%f8; bra $Lvd_%d;\n"
                "$Lv4_%d:\n"
                "    shr.u32 %%r17, %%r6, 1; cvt.u64.u32 %%rd11, %%r17; add.u64 %%rd11, %%rd3, %%rd11; ld.global.u8 %%r10, [%%rd11];\n"
                "    %s\n"
                "    cvt.rn.f32.u32 %%f12, %%r10; mul.f32 %%f12, %%f12, 0F3d888889;\n"
                "    mul.f32 %%f12, %%f12, %%f12; max.f32 %%f12, %%f12, 0F3b91a2b4; mul.f32 %%f12, %%f12, %%f8;\n"
                "$Lvd_%d:\n"
                "    sub.f32 %%f13, 0F3f800000, %%f1; mul.f32 %%f11, %%f11, %%f1; fma.rn.f32 %%f11, %%f13, %%f10, %%f11;\n"
                "    sub.f32 %%f13, 0F3f800000, %%f2; mul.f32 %%f12, %%f12, %%f2; mul.f32 %%f14, %%f10, %%f10; fma.rn.f32 %%f12, %%f13, %%f14, %%f12;\n"
                "    mov.f32 %%fm%d, %%f11; mov.f32 %%fv%d, %%f12;\n"
                "    max.f32 %%f16, %%f16, %%f12;\n"
                "    mul.f32 %%f13, %%f11, %%f5; mul.f32 %%f14, %%f12, %%f6; sqrt.approx.f32 %%f14, %%f14; add.f32 %%f14, %%f14, %%f3;\n"
                "    div.approx.f32 %%f12, %%f13, %%f14;\n",
                k, k, k,
                (k & 1) ? "shr.u32 %r10, %r10, 4; and.b32 %r10, %r10, 15;" : "and.b32 %r10, %r10, 15;",
                k, k, k);
        }
        ops_sb_add(&s,
            "    abs.f32 %%f17, %%f11; max.f32 %%f15, %%f15, %%f17;\n"
            "    mul.f32 %%f18, %%f4, %%f9;\n"
            "    and.b32 %%r18, %%r1, 65536; setp.eq.u32 %%p5, %%r18, 0; @%%p5 bra $Lncwd_%d;\n"
            "    mul.f32 %%f19, %%f12, %%f9; setp.le.f32 %%p5, %%f19, 0F00000000; @%%p5 mov.f32 %%f18, 0F00000000;\n"
            "$Lncwd_%d:\n"
            "    add.f32 %%f12, %%f12, %%f18; neg.f32 %%f12, %%f12; fma.rn.f32 %%f9, %%f0, %%f12, %%f9;\n"
            "    @%%p1 bra $Lsbf_%d;\n"
            "    st.global.f32 [%%rd10], %%f9; bra $Lp1_%d;\n"
            "$Lsbf_%d:\n"
            "    cvt.u64.u32 %%rd11, %%r6; add.u64 %%rd11, %%rd6, %%rd11;\n",
            k, k, k, k, k);
        char lbl[16];
        snprintf(lbl, sizeof(lbl), "qo%d", k);
        emit_bf16_sr_store(&s, "%f9", "%rd7", "%rd11", "%p3", "%rd10", lbl);
        ops_sb_add(&s, "$Lp1_%d:\n", k);
    }
    ops_nv_emit_wg64_max_f32(&s, "%f15", "qom");
    ops_nv_emit_wg64_max_f32(&s, "%f16", "qov");
    ops_sb_puts(&s,
        "    setp.ne.u32 %p0, %r3, 0; @%p0 bra $Lwb;\n"
        "    st.global.f32 [%rd8], %f15;\n"
        "    @%p4 bra $Lwb; st.global.f32 [%rd9], %f16;\n"
        "$Lwb:\n"
        "    max.f32 %f15, %f15, 0F24800000; rcp.approx.f32 %f15, %f15;\n" /* inv_ms */
        "    max.f32 %f16, %f16, 0F24800000; rcp.approx.f32 %f16, %f16;\n" /* inv_vs */
        "    @%p6 bra $Lwb4;\n");
    /* 8-bit state writeback */
    for (int k = 0; k < 4; ++k) {
        ops_sb_add(&s,
            "    add.u32 %%r6, %%r14, %d; setp.ge.u32 %%p0, %%r6, %%r0; @%%p0 bra $Lw8_%d;\n"
            "    abs.f32 %%f17, %%fm%d; mul.f32 %%f17, %%f17, %%f15; min.f32 %%f17, %%f17, 0F3f800000;\n"
            "    sqrt.approx.f32 %%f17, %%f17; mul.f32 %%f17, %%f17, 0F42fe0000;\n" /* * 127 */
            "    setp.lt.f32 %%p5, %%fm%d, 0F00000000; neg.f32 %%f18, %%f17; selp.f32 %%f17, %%f18, %%f17, %%p5;\n"
            "    cvt.rni.s32.f32 %%r9, %%f17;\n"
            "    cvt.u64.u32 %%rd11, %%r6; add.u64 %%rd11, %%rd2, %%rd11; st.global.u8 [%%rd11], %%r9;\n",
            k, k, k, k);
        if (!is_lion) {
            ops_sb_add(&s,
                "    mul.f32 %%f17, %%fv%d, %%f16; min.f32 %%f17, %%f17, 0F3f800000; max.f32 %%f17, %%f17, 0F00000000;\n"
                "    sqrt.approx.f32 %%f17, %%f17; mul.f32 %%f17, %%f17, 0F437f0000; cvt.rni.u32.f32 %%r10, %%f17;\n"
                "    cvt.u64.u32 %%rd11, %%r6; add.u64 %%rd11, %%rd3, %%rd11; st.global.u8 [%%rd11], %%r10;\n",
                k);
        }
        ops_sb_add(&s, "$Lw8_%d:\n", k);
    }
    ops_sb_puts(&s, "    bra $Ldone;\n$Lwb4:\n");
    /* 4-bit packed state writeback: 2 pairs (k=0,1) and (k=2,3) -> 2 bytes per thread */
    for (int pair = 0; pair < 2; ++pair) {
        int k0 = pair * 2, k1 = pair * 2 + 1;
        ops_sb_add(&s,
            "    add.u32 %%r6, %%r14, %d; setp.ge.u32 %%p0, %%r6, %%r0; @%%p0 bra $Lw4_%d;\n"
            "    abs.f32 %%f17, %%fm%d; mul.f32 %%f17, %%f17, %%f15; min.f32 %%f17, %%f17, 0F3f800000;\n"
            "    sqrt.approx.f32 %%f17, %%f17; mul.f32 %%f17, %%f17, 0F40e00000;\n" /* * 7 */
            "    setp.lt.f32 %%p5, %%fm%d, 0F00000000; neg.f32 %%f18, %%f17; selp.f32 %%f17, %%f18, %%f17, %%p5;\n"
            "    add.f32 %%f17, %%f17, 0F41000000; max.f32 %%f17, %%f17, 0F3f800000; min.f32 %%f17, %%f17, 0F41700000;\n"
            "    cvt.rni.u32.f32 %%r9, %%f17;\n"
            "    abs.f32 %%f17, %%fm%d; mul.f32 %%f17, %%f17, %%f15; min.f32 %%f17, %%f17, 0F3f800000;\n"
            "    sqrt.approx.f32 %%f17, %%f17; mul.f32 %%f17, %%f17, 0F40e00000;\n"
            "    setp.lt.f32 %%p5, %%fm%d, 0F00000000; neg.f32 %%f18, %%f17; selp.f32 %%f17, %%f18, %%f17, %%p5;\n"
            "    add.f32 %%f17, %%f17, 0F41000000; max.f32 %%f17, %%f17, 0F3f800000; min.f32 %%f17, %%f17, 0F41700000;\n"
            "    cvt.rni.u32.f32 %%r10, %%f17; shl.b32 %%r10, %%r10, 4; or.b32 %%r9, %%r9, %%r10;\n"
            "    shr.u32 %%r17, %%r6, 1; cvt.u64.u32 %%rd11, %%r17; add.u64 %%rd11, %%rd2, %%rd11; st.global.u8 [%%rd11], %%r9;\n",
            k0, pair, k0, k0, k1, k1);
        if (!is_lion) {
            ops_sb_add(&s,
                "    mul.f32 %%f17, %%fv%d, %%f16; min.f32 %%f17, %%f17, 0F3f800000; max.f32 %%f17, %%f17, 0F00000000;\n"
                "    sqrt.approx.f32 %%f17, %%f17; mul.f32 %%f17, %%f17, 0F41700000; cvt.rni.u32.f32 %%r9, %%f17;\n"
                "    setp.gt.f32 %%p5, %%fv%d, 0F00000000; max.u32 %%r18, %%r9, 1; selp.u32 %%r9, %%r18, %%r9, %%p5;\n"
                "    mul.f32 %%f17, %%fv%d, %%f16; min.f32 %%f17, %%f17, 0F3f800000; max.f32 %%f17, %%f17, 0F00000000;\n"
                "    sqrt.approx.f32 %%f17, %%f17; mul.f32 %%f17, %%f17, 0F41700000; cvt.rni.u32.f32 %%r10, %%f17;\n"
                "    setp.gt.f32 %%p5, %%fv%d, 0F00000000; max.u32 %%r18, %%r10, 1; selp.u32 %%r10, %%r18, %%r10, %%p5;\n"
                "    shl.b32 %%r10, %%r10, 4; or.b32 %%r9, %%r9, %%r10;\n"
                "    cvt.u64.u32 %%rd11, %%r17; add.u64 %%rd11, %%rd3, %%rd11; st.global.u8 [%%rd11], %%r9;\n",
                k0, k0, k1, k1);
        }
        ops_sb_add(&s, "$Lw4_%d:\n", pair);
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
        "    mul.f32 %f6, %f4, %f3; setp.le.f32 %p3, %f6, 0F00000000; @%p3 mov.f32 %f5, 0F00000000;\n"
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
