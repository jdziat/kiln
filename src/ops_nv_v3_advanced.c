/* SPDX-License-Identifier: MIT */
/* libkiln_ops NVIDIA Blackwell (sm_121a) PTX 8.8 Module 6:
 * Phase 3 Advanced MoE RLVR, GSQ Codebook, Native MXFP4 Repack & MoE GEMM,
 * SmoothQuant Up/Down, LDLQ Col Update, RSPO/IcePop Mask, & SimKO Top-K Grad. */
#include "ops_nv_common.h"

#include <stdlib.h>

static char *gen_nv_v3_gspo(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_v3_gspo_seq_loss", 112u, 64u);
    ops_sb_puts(&s,
        "    .shared .align 4 .b8 _red[8];\n"
        "    .reg .pred %p<4>, %p_rt0;\n    .reg .u32 %r<12>, %r_rt<3>;\n"
        "    .reg .u64 %rd<12>;\n    .reg .f32 %f<14>, %f_rt0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* log_pi */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* old_logp */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* ref_logp */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* adv */
        "    ld.param.u64 %rd4, [ka+48];\n"  /* seq_off */
        "    ld.param.u64 %rd5, [ka+56];\n"  /* out_loss */
        "    ld.param.u64 %rd6, [ka+64];\n"  /* out_dlogp */
        "    ld.param.u64 %rd7, [ka+72];\n"  /* out_seq_ratio */
        "    ld.param.u32 %r0,  [ka+80];\n"  /* num_seqs */
        "    ld.param.u32 %r1,  [ka+88];\n"  /* mode */
        "    ld.param.u32 %r2,  [ka+92];\n"  /* flags */
        "    ld.param.f32 %f0,  [ka+96];\n"  /* eps_low */
        "    ld.param.f32 %f1,  [ka+100];\n" /* eps_high */
        "    ld.param.f32 %f2,  [ka+104];\n" /* default_kl_beta */
        "    ld.param.f32 %f3,  [ka+108];\n" /* inv_scale */
        "    mov.u32 %r3, %ctaid.x; mov.u32 %r4, %tid.x;\n"
        "    setp.ge.u32 %p0, %r3, %r0; @%p0 bra $Ldone;\n"
        "    mad.wide.u32 %rd8, %r3, 4, %rd4; ld.global.u32 %r5, [%rd8]; ld.global.u32 %r6, [%rd8+4];\n"
        "    sub.u32 %r7, %r6, %r5; setp.eq.u32 %p0, %r7, 0; @%p0 bra $Ldone;\n"
        "    mov.f32 %f4, 0F00000000; add.u32 %r8, %r5, %r4;\n"
        "$Ll:\n"
        "    setp.ge.u32 %p0, %r8, %r6; @%p0 bra $Lld;\n"
        "    mad.wide.u32 %rd9, %r8, 4, %rd0; ld.global.f32 %f5, [%rd9];\n"
        "    mad.wide.u32 %rd10, %r8, 4, %rd1; ld.global.f32 %f6, [%rd10];\n"
        "    sub.f32 %f5, %f5, %f6; add.f32 %f4, %f4, %f5; add.u32 %r8, %r8, 64; bra $Ll;\n"
        "$Lld:\n");
    ops_nv_emit_wg64_sum_f32(&s, "%f4", "gspo");
    ops_sb_puts(&s,
        "    cvt.rn.f32.u32 %f7, %r7; div.approx.f32 %f4, %f4, %f7;\n"
        "    mul.f32 %f8, %f4, 0F3fb8aa3b; ex2.approx.f32 %f8, %f8;\n" /* seq_ratio */
        "    sub.f32 %f9, 0F3f800000, %f0; add.f32 %f10, 0F3f800000, %f1;\n"
        "    max.f32 %f11, %f8, %f9; min.f32 %f11, %f11, %f10;\n"
        "    mad.wide.u32 %rd9, %r5, 4, %rd3; ld.global.f32 %f12, [%rd9];\n" /* adv */
        "    setp.ne.u32 %p1, %r4, 0; @%p1 bra $Ldl;\n"
        "    setp.eq.u64 %p2, %rd7, 0; @%p2 bra $Lnr;\n"
        "    mad.wide.u32 %rd10, %r3, 4, %rd7; st.global.f32 [%rd10], %f8;\n"
        "$Lnr:\n"
        "    mul.f32 %f13, %f11, %f12; neg.f32 %f13, %f13; mul.f32 %f13, %f13, %f3;\n"
        "    mad.wide.u32 %rd10, %r3, 4, %rd5; st.global.f32 [%rd10], %f13;\n"
        "$Ldl:\n"
        "    setp.eq.u64 %p2, %rd6, 0; @%p2 bra $Ldone;\n"
        "    mul.f32 %f13, %f11, %f12; neg.f32 %f13, %f13; mul.f32 %f13, %f13, %f3; div.approx.f32 %f13, %f13, %f7;\n"
        "    add.u32 %r8, %r5, %r4;\n"
        "$Lwl:\n"
        "    setp.ge.u32 %p0, %r8, %r6; @%p0 bra $Ldone;\n"
        "    mad.wide.u32 %rd11, %r8, 4, %rd6; st.global.f32 [%rd11], %f13; add.u32 %r8, %r8, 64; bra $Lwl;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_v3_tiled_vocab_bwd(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_v3_tiled_vocab_bwd", 64u, 64u);
    ops_sb_puts(&s,
        "    .reg .pred %p<3>;\n    .reg .b16 %h<2>;\n    .reg .u32 %r<14>;\n    .reg .u64 %rd<10>;\n    .reg .f32 %f<8>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* hidden */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* lm_head */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* targets */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* lse */
        "    ld.param.u64 %rd4, [ka+32];\n"  /* dlogp */
        "    ld.param.u64 %rd5, [ka+40];\n"  /* dhidden */
        "    ld.param.u32 %r0,  [ka+48];\n"  /* T */
        "    ld.param.u32 %r1,  [ka+52];\n"  /* D */
        "    ld.param.u32 %r2,  [ka+56];\n"  /* V */
        "    ld.param.u32 %r3,  [ka+60];\n"  /* is_bf16 */
        "    mov.u32 %r4, %ctaid.x; mov.u32 %r5, %tid.x;\n"
        "    setp.ge.u32 %p0, %r4, %r0; @%p0 bra $Ldone;\n"
        "    setp.ne.u32 %p1, %r3, 0;\n"
        "    mad.wide.u32 %rd6, %r4, 4, %rd2; ld.global.u32 %r6, [%rd6];\n"
        "    mad.wide.u32 %rd6, %r4, 4, %rd3; ld.global.f32 %f0, [%rd6];\n"
        "    mad.wide.u32 %rd6, %r4, 4, %rd4; ld.global.f32 %f1, [%rd6];\n"
        "    mov.u32 %r7, %r5;\n"
        "$Ldl:\n"
        "    setp.ge.u32 %p0, %r7, %r1; @%p0 bra $Ldone;\n"
        "    mov.f32 %f2, 0F00000000; mov.u32 %r8, 0;\n"
        "$Lvl:\n"
        "    setp.ge.u32 %p0, %r8, %r2; @%p0 bra $Lvld;\n"
        "    mov.f32 %f3, 0F00000000; mov.u32 %r9, 0;\n"
        "$Lkl:\n"
        "    setp.ge.u32 %p0, %r9, %r1; @%p0 bra $Lkld;\n"
        "    mad.lo.u32 %r10, %r4, %r1, %r9; mad.lo.u32 %r11, %r8, %r1, %r9;\n"
        "    @%p1 bra $Lbf;\n"
        "    mad.wide.u32 %rd7, %r10, 4, %rd0; ld.global.f32 %f4, [%rd7];\n"
        "    mad.wide.u32 %rd8, %r11, 4, %rd1; ld.global.f32 %f5, [%rd8]; bra $Ldp;\n"
        "$Lbf:\n"
        "    mad.wide.u32 %rd7, %r10, 2, %rd0; ld.global.u16 %h0, [%rd7]; cvt.u32.u16 %r12, %h0; shl.b32 %r12, %r12, 16; mov.b32 %f4, %r12;\n"
        "    mad.wide.u32 %rd8, %r11, 2, %rd1; ld.global.u16 %h1, [%rd8]; cvt.u32.u16 %r13, %h1; shl.b32 %r13, %r13, 16; mov.b32 %f5, %r13;\n"
        "$Ldp:\n    fma.rn.f32 %f3, %f4, %f5, %f3; add.u32 %r9, %r9, 1; bra $Lkl;\n"
        "$Lkld:\n"
        "    sub.f32 %f3, %f3, %f0; mul.f32 %f3, %f3, 0F3fb8aa3b; ex2.approx.f32 %f3, %f3;\n"
        "    neg.f32 %f3, %f3; setp.eq.u32 %p2, %r8, %r6; @%p2 add.f32 %f3, %f3, 0F3f800000;\n"
        "    mul.f32 %f3, %f3, %f1;\n"
        "    mad.lo.u32 %r11, %r8, %r1, %r7;\n"
        "    @%p1 bra $Lwbf;\n"
        "    mad.wide.u32 %rd8, %r11, 4, %rd1; ld.global.f32 %f6, [%rd8]; bra $Lwd;\n"
        "$Lwbf:\n"
        "    mad.wide.u32 %rd8, %r11, 2, %rd1; ld.global.u16 %h1, [%rd8]; cvt.u32.u16 %r13, %h1; shl.b32 %r13, %r13, 16; mov.b32 %f6, %r13;\n"
        "$Lwd:\n    fma.rn.f32 %f2, %f3, %f6, %f2; add.u32 %r8, %r8, 1; bra $Lvl;\n"
        "$Lvld:\n"
        "    mad.lo.u32 %r10, %r4, %r1, %r7; mad.wide.u32 %rd9, %r10, 4, %rd5; st.global.f32 [%rd9], %f2;\n"
        "    add.u32 %r7, %r7, 64; bra $Ldl;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_v3_hessian(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_v3_hessian_accum", 40u, 64u);
    ops_sb_puts(&s,
        "    .reg .pred %p<2>;\n    .reg .u32 %r<12>;\n    .reg .u64 %rd<7>;\n    .reg .f32 %f<4>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* x */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* off */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* out_h */
        "    ld.param.u32 %r0,  [ka+24];\n"  /* E */
        "    ld.param.u32 %r1,  [ka+28];\n"  /* dim */
        "    ld.param.f32 %f0,  [ka+32];\n"  /* damp */
        "    mov.u32 %r2, %ctaid.x; shl.b32 %r2, %r2, 6; mov.u32 %r3, %tid.x; add.u32 %r2, %r2, %r3;\n" /* j */
        "    mov.u32 %r4, %ctaid.y; mov.u32 %r5, %ctaid.z;\n" /* i, e */
        "    setp.ge.u32 %p0, %r2, %r1; @%p0 bra $Ldone;\n"
        "    setp.ge.u32 %p0, %r4, %r1; @%p0 bra $Ldone;\n"
        "    setp.ge.u32 %p0, %r5, %r0; @%p0 bra $Ldone;\n"
        "    mad.wide.u32 %rd3, %r5, 4, %rd1; ld.global.u32 %r6, [%rd3]; ld.global.u32 %r7, [%rd3+4];\n"
        "    mov.f32 %f1, 0F00000000; mov.u32 %r8, %r6;\n"
        "$Ll:\n"
        "    setp.ge.u32 %p0, %r8, %r7; @%p0 bra $Lld;\n"
        "    mad.lo.u32 %r9, %r8, %r1, %r4; mad.wide.u32 %rd4, %r9, 4, %rd0; ld.global.f32 %f2, [%rd4];\n"
        "    mad.lo.u32 %r10, %r8, %r1, %r2; mad.wide.u32 %rd5, %r10, 4, %rd0; ld.global.f32 %f3, [%rd5];\n"
        "    fma.rn.f32 %f1, %f2, %f3, %f1; add.u32 %r8, %r8, 1; bra $Ll;\n"
        "$Lld:\n"
        "    setp.eq.u32 %p1, %r4, %r2; @%p1 add.f32 %f1, %f1, %f0;\n"
        "    mul.lo.u32 %r11, %r5, %r1; add.u32 %r11, %r11, %r4; mad.lo.u32 %r11, %r11, %r1, %r2;\n"
        "    mad.wide.u32 %rd6, %r11, 4, %rd2; st.global.f32 [%rd6], %f1;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_v3_gsq_codebook(int is_bwd) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, is_bwd ? "ops_v3_gsq_cb_bwd" : "ops_v3_gsq_cb_fwd", 80u, 64u);
    ops_sb_puts(&s,
        "    .reg .pred %p<3>;\n    .reg .u32 %r<16>;\n    .reg .u64 %rd<12>;\n    .reg .f32 %f<10>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* a */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* b */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* c */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* d */
        "    ld.param.u64 %rd4, [ka+32];\n"  /* e */
        "    ld.param.u64 %rd5, [ka+40];\n"  /* f */
        "    ld.param.u32 %r0,  [ka+48];\n"  /* n_groups */
        "    ld.param.u32 %r1,  [ka+52];\n"  /* top_k */
        "    ld.param.u32 %r2,  [ka+56];\n"  /* vec_dim */
        "    ld.param.u32 %r3,  [ka+60];\n"  /* groups_per_sb */
        "    ld.param.f32 %f0,  [ka+64];\n"  /* inv_tau */
        "    mov.u32 %r4, %ctaid.x; shl.b32 %r4, %r4, 6; mov.u32 %r5, %tid.x; add.u32 %r4, %r4, %r5;\n"
        "    setp.ge.u32 %p0, %r4, %r0; @%p0 bra $Ldone;\n"
        "    div.u32 %r6, %r4, %r3;\n");
    if (!is_bwd) {
        ops_sb_puts(&s,
            "    mad.wide.u32 %rd6, %r6, 4, %rd2; ld.global.f32 %f1, [%rd6];\n" /* scale */
            "    mov.f32 %f2, 0Fff7fffff; mov.u32 %r7, 0;\n"
            "$Lm:\n"
            "    setp.ge.u32 %p0, %r7, %r1; @%p0 bra $Lmd;\n"
            "    mad.lo.u32 %r8, %r4, %r1, %r7; mad.wide.u32 %rd7, %r8, 4, %rd0; ld.global.f32 %f3, [%rd7];\n"
            "    mul.f32 %f3, %f3, %f0; max.f32 %f2, %f2, %f3; add.u32 %r7, %r7, 1; bra $Lm;\n"
            "$Lmd:\n    mov.f32 %f4, 0F00000000; mov.u32 %r7, 0;\n"
            "$Ls:\n"
            "    setp.ge.u32 %p0, %r7, %r1; @%p0 bra $Lsd;\n"
            "    mad.lo.u32 %r8, %r4, %r1, %r7; mad.wide.u32 %rd7, %r8, 4, %rd0; ld.global.f32 %f3, [%rd7];\n"
            "    mul.f32 %f3, %f3, %f0; sub.f32 %f3, %f3, %f2; mul.f32 %f3, %f3, 0F3fb8aa3b; ex2.approx.f32 %f3, %f3;\n"
            "    mad.wide.u32 %rd8, %r8, 4, %rd3; st.global.f32 [%rd8], %f3;\n"
            "    add.f32 %f4, %f4, %f3; add.u32 %r7, %r7, 1; bra $Ls;\n"
            "$Lsd:\n    rcp.approx.f32 %f5, %f4; mov.u32 %r7, 0;\n"
            "$Ln:\n"
            "    setp.ge.u32 %p0, %r7, %r1; @%p0 bra $Lwq;\n"
            "    mad.lo.u32 %r8, %r4, %r1, %r7; mad.wide.u32 %rd8, %r8, 4, %rd3; ld.global.f32 %f3, [%rd8];\n"
            "    mul.f32 %f3, %f3, %f5; st.global.f32 [%rd8], %f3; add.u32 %r7, %r7, 1; bra $Ln;\n"
            "$Lwq:\n    mov.u32 %r9, 0;\n"
            "$Ldl:\n"
            "    setp.ge.u32 %p0, %r9, %r2; @%p0 bra $Ldone;\n"
            "    mov.f32 %f6, 0F00000000; mov.u32 %r7, 0;\n"
            "$Lkl:\n"
            "    setp.ge.u32 %p0, %r7, %r1; @%p0 bra $Lkld;\n"
            "    mad.lo.u32 %r8, %r4, %r1, %r7; mad.wide.u32 %rd8, %r8, 4, %rd3; ld.global.f32 %f7, [%rd8];\n"
            "    mad.lo.u32 %r10, %r8, %r2, %r9; mad.wide.u32 %rd9, %r10, 4, %rd1; ld.global.f32 %f8, [%rd9];\n"
            "    fma.rn.f32 %f6, %f7, %f8, %f6; add.u32 %r7, %r7, 1; bra $Lkl;\n"
            "$Lkld:\n"
            "    mul.f32 %f6, %f6, %f1; mad.lo.u32 %r11, %r4, %r2, %r9;\n"
            "    mad.wide.u32 %rd10, %r11, 4, %rd4; st.global.f32 [%rd10], %f6;\n"
            "    add.u32 %r9, %r9, 1; bra $Ldl;\n");
    } else {
        ops_sb_puts(&s,
            "    mad.wide.u32 %rd6, %r6, 4, %rd3; ld.global.f32 %f1, [%rd6];\n" /* scale */
            "    mov.f32 %f2, 0F00000000; mov.f32 %f9, 0F00000000; mov.u32 %r7, 0;\n"
            "$Lk1:\n"
            "    setp.ge.u32 %p0, %r7, %r1; @%p0 bra $Lk2;\n"
            "    mad.lo.u32 %r8, %r4, %r1, %r7; mad.wide.u32 %rd7, %r8, 4, %rd1; ld.global.f32 %f3, [%rd7];\n"
            "    mov.f32 %f4, 0F00000000; mov.u32 %r9, 0;\n"
            "$Ld1:\n"
            "    setp.ge.u32 %p0, %r9, %r2; @%p0 bra $Ld1d;\n"
            "    mad.lo.u32 %r10, %r4, %r2, %r9; mad.wide.u32 %rd8, %r10, 4, %rd0; ld.global.f32 %f5, [%rd8];\n"
            "    mad.lo.u32 %r11, %r8, %r2, %r9; mad.wide.u32 %rd9, %r11, 4, %rd2; ld.global.f32 %f6, [%rd9];\n"
            "    fma.rn.f32 %f4, %f5, %f6, %f4; add.u32 %r9, %r9, 1; bra $Ld1;\n"
            "$Ld1d:\n"
            "    fma.rn.f32 %f9, %f3, %f4, %f9;\n"
            "    mul.f32 %f4, %f4, %f1; fma.rn.f32 %f2, %f3, %f4, %f2;\n"
            "    mad.wide.u32 %rd10, %r8, 4, %rd4; st.global.f32 [%rd10], %f4;\n"
            "    add.u32 %r7, %r7, 1; bra $Lk1;\n"
            "$Lk2:\n"
            "    mad.wide.u32 %rd11, %r4, 4, %rd5; st.global.f32 [%rd11], %f9;\n"
            "    mov.u32 %r7, 0;\n"
            "$Lk3:\n"
            "    setp.ge.u32 %p0, %r7, %r1; @%p0 bra $Ldone;\n"
            "    mad.lo.u32 %r8, %r4, %r1, %r7; mad.wide.u32 %rd7, %r8, 4, %rd1; ld.global.f32 %f3, [%rd7];\n"
            "    mad.wide.u32 %rd10, %r8, 4, %rd4; ld.global.f32 %f4, [%rd10];\n"
            "    sub.f32 %f4, %f4, %f2; mul.f32 %f4, %f4, %f3; mul.f32 %f4, %f4, %f0;\n"
            "    st.global.f32 [%rd10], %f4; add.u32 %r7, %r7, 1; bra $Lk3;\n");
    }
    ops_sb_puts(&s, "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_v3_repack_mxfp4(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_v3_repack_mxfp4", 32u, 64u);
    ops_sb_puts(&s,
        "    .reg .pred %p<3>;\n    .reg .b8 %q0;\n    .reg .b16 %h0;\n    .reg .u32 %r<16>;\n    .reg .u64 %rd<6>;\n    .reg .f32 %f<8>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* src */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* q (16 bytes/blk) */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* s (1 UE8M0 byte/blk) */
        "    ld.param.u32 %r0,  [ka+24];\n"  /* total_blocks */
        "    ld.param.u32 %r1,  [ka+28];\n"  /* is_bf16 */
        "    mov.u32 %r2, %ctaid.x; shl.b32 %r2, %r2, 6; mov.u32 %r3, %tid.x; add.u32 %r2, %r2, %r3;\n" /* blk */
        "    setp.ge.u32 %p0, %r2, %r0; @%p0 bra $Ldone;\n"
        "    setp.ne.u32 %p1, %r1, 0;\n"
        "    shl.b32 %r4, %r2, 5;\n"
        "    mov.f32 %f0, 0F00000000; mov.u32 %r5, 0;\n"
        "$Lm:\n"
        "    setp.ge.u32 %p0, %r5, 32; @%p0 bra $Lmd;\n"
        "    add.u32 %r6, %r4, %r5;\n"
        "    @%p1 bra $Lbf1;\n"
        "    mad.wide.u32 %rd3, %r6, 4, %rd0; ld.global.f32 %f1, [%rd3]; bra $Lm1;\n"
        "$Lbf1:\n"
        "    mad.wide.u32 %rd3, %r6, 2, %rd0; ld.global.u16 %h0, [%rd3]; cvt.u32.u16 %r7, %h0; shl.b32 %r7, %r7, 16; mov.b32 %f1, %r7;\n"
        "$Lm1:\n    abs.f32 %f1, %f1; max.f32 %f0, %f0, %f1; add.u32 %r5, %r5, 1; bra $Lm;\n"
        "$Lmd:\n"
        "    /* UE8M0 exponent = ceil(log2(amax / 6.0)) + 127 */\n"
        "    div.approx.f32 %f2, %f0, 0F40c00000; max.f32 %f2, %f2, 0F00800000;\n"
        "    mov.b32 %r8, %f2; shr.u32 %r8, %r8, 23; and.b32 %r8, %r8, 255;\n"
        "    cvt.u64.u32 %rd4, %r2; add.u64 %rd4, %rd2, %rd4; st.global.u8 [%rd4], %r8;\n"
        "    shl.b32 %r9, %r8, 23; mov.b32 %f3, %r9; rcp.approx.f32 %f4, %f3;\n"
        "    mov.u32 %r5, 0;\n"
        "$Lp:\n"
        "    setp.ge.u32 %p0, %r5, 16; @%p0 bra $Ldone;\n"
        "    shl.b32 %r10, %r5, 1; add.u32 %r6, %r4, %r10;\n"
        "    @%p1 bra $Lbf2;\n"
        "    mad.wide.u32 %rd3, %r6, 4, %rd0; ld.global.f32 %f5, [%rd3]; ld.global.f32 %f6, [%rd3+4]; bra $Lq2;\n"
        "$Lbf2:\n"
        "    mad.wide.u32 %rd3, %r6, 2, %rd0;\n"
        "    ld.global.u16 %h0, [%rd3]; cvt.u32.u16 %r7, %h0; shl.b32 %r7, %r7, 16; mov.b32 %f5, %r7;\n"
        "    ld.global.u16 %h0, [%rd3+2]; cvt.u32.u16 %r7, %h0; shl.b32 %r7, %r7, 16; mov.b32 %f6, %r7;\n"
        "$Lq2:\n"
        "    mul.f32 %f5, %f5, %f4; mul.f32 %f6, %f6, %f4;\n"
        "    cvt.rn.satfinite.e2m1x2.f32 %q0, %f6, %f5;\n"
        "    shl.b32 %r12, %r2, 4; add.u32 %r12, %r12, %r5;\n"
        "    cvt.u64.u32 %rd5, %r12; add.u64 %rd5, %rd1, %rd5; st.global.b8 [%rd5], %q0;\n"
        "    add.u32 %r5, %r5, 1; bra $Lp;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_v3_mxfp4_moe(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_v3_mxfp4_moe_gemm", 64u, 64u);
    ops_sb_puts(&s,
        "    .reg .pred %p<2>;\n    .reg .b8 %q0;\n    .reg .b16 %h<2>;\n    .reg .b32 %b0;\n    .reg .u32 %r<18>;\n    .reg .u64 %rd<10>;\n    .reg .f32 %f<8>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* x */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* wq */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* ws */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* off */
        "    ld.param.u64 %rd4, [ka+32];\n"  /* y */
        "    ld.param.u32 %r0,  [ka+40];\n"  /* E */
        "    ld.param.u32 %r1,  [ka+44];\n"  /* N */
        "    ld.param.u32 %r2,  [ka+48];\n"  /* K */
        "    mov.u32 %r3, %ctaid.x; shl.b32 %r3, %r3, 6; mov.u32 %r4, %tid.x; add.u32 %r3, %r3, %r4;\n" /* n */
        "    mov.u32 %r5, %ctaid.y;\n" /* e */
        "    setp.ge.u32 %p0, %r3, %r1; @%p0 bra $Ldone;\n"
        "    setp.ge.u32 %p0, %r5, %r0; @%p0 bra $Ldone;\n"
        "    mad.wide.u32 %rd5, %r5, 4, %rd3; ld.global.u32 %r6, [%rd5]; ld.global.u32 %r7, [%rd5+4];\n"
        "    shr.u32 %r8, %r2, 5;\n" /* k_blks */
        "    mad.lo.u32 %r9, %r5, %r1, %r3; mul.lo.u32 %r9, %r9, %r8;\n" /* blk_base */
        "    mov.u32 %r10, %r6;\n" /* slot */
        "$Lsl:\n"
        "    setp.ge.u32 %p0, %r10, %r7; @%p0 bra $Ldone;\n"
        "    mov.f32 %f0, 0F00000000; mov.u32 %r11, 0;\n"
        "$Lbl:\n"
        "    setp.ge.u32 %p0, %r11, %r8; @%p0 bra $Lbld;\n"
        "    add.u32 %r12, %r9, %r11;\n"
        "    cvt.u64.u32 %rd6, %r12; add.u64 %rd6, %rd2, %rd6; ld.global.u8 %r13, [%rd6];\n"
        "    shl.b32 %r13, %r13, 23; mov.b32 %f1, %r13;\n" /* UE8M0 scale */
        "    mov.f32 %f2, 0F00000000; mov.u32 %r14, 0;\n"
        "$Lpl:\n"
        "    setp.ge.u32 %p0, %r14, 16; @%p0 bra $Lpld;\n"
        "    shl.b32 %r15, %r12, 4; add.u32 %r15, %r15, %r14;\n"
        "    cvt.u64.u32 %rd7, %r15; add.u64 %rd7, %rd1, %rd7; ld.global.b8 %q0, [%rd7];\n"
        "    /* Native Blackwell PTX 8.8 E2M1x2 -> F16x2 hardware decode! */\n"
        "    cvt.rn.f16x2.e2m1x2 %b0, %q0;\n"
        "    mov.b32 {%h0, %h1}, %b0;\n"
        "    cvt.f32.f16 %f3, %h0; cvt.f32.f16 %f4, %h1;\n"
        "    shl.b32 %r17, %r11, 5; shl.b32 %r15, %r14, 1; add.u32 %r17, %r17, %r15;\n"
        "    mad.lo.u32 %r17, %r10, %r2, %r17; mad.wide.u32 %rd8, %r17, 4, %rd0;\n"
        "    ld.global.f32 %f5, [%rd8]; ld.global.f32 %f6, [%rd8+4];\n"
        "    fma.rn.f32 %f2, %f3, %f5, %f2; fma.rn.f32 %f2, %f4, %f6, %f2;\n"
        "    add.u32 %r14, %r14, 1; bra $Lpl;\n"
        "$Lpld:\n    fma.rn.f32 %f0, %f2, %f1, %f0; add.u32 %r11, %r11, 1; bra $Lbl;\n"
        "$Lbld:\n"
        "    mad.lo.u32 %r17, %r10, %r1, %r3; mad.wide.u32 %rd9, %r17, 4, %rd4; st.global.f32 [%rd9], %f0;\n"
        "    add.u32 %r10, %r10, 1; bra $Lsl;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_v3_bundle2(enum kiln_ops_kid kid) {
    struct ops_sb s = {0};
    if (kid == OPS_KID_V3_SMOOTH_UP_DOWN) {
        ops_nv_ptx_header(&s, "ops_v3_smooth_up_down", 32u, 64u);
        ops_sb_puts(&s,
            "    .reg .pred %p0;\n    .reg .u32 %r<7>;\n    .reg .u64 %rd<6>;\n    .reg .f32 %f<4>;\n"
            "    ld.param.u64 %rd0, [ka+0]; ld.param.u64 %rd1, [ka+8]; ld.param.u64 %rd2, [ka+16];\n"
            "    ld.param.u32 %r0, [ka+24]; ld.param.u32 %r1, [ka+28];\n"
            "    mov.u32 %r2, %ctaid.x; shl.b32 %r2, %r2, 6; mov.u32 %r3, %tid.x; add.u32 %r2, %r2, %r3;\n"
            "    mov.u32 %r4, %ctaid.y;\n"
            "    setp.ge.u32 %p0, %r2, %r0; @%p0 bra $Ldone;\n"
            "    setp.ge.u32 %p0, %r4, %r1; @%p0 bra $Ldone;\n"
            "    mad.wide.u32 %rd3, %r4, 4, %rd2; ld.global.f32 %f0, [%rd3]; rcp.approx.f32 %f1, %f0;\n"
            "    mad.lo.u32 %r5, %r4, %r0, %r2; mad.wide.u32 %rd4, %r5, 4, %rd0; ld.global.f32 %f2, [%rd4];\n"
            "    mul.f32 %f2, %f2, %f0; st.global.f32 [%rd4], %f2;\n"
            "    mad.lo.u32 %r6, %r2, %r1, %r4; mad.wide.u32 %rd5, %r6, 4, %rd1; ld.global.f32 %f3, [%rd5];\n"
            "    mul.f32 %f3, %f3, %f1; st.global.f32 [%rd5], %f3;\n"
            "$Ldone:\n    ret;\n}\n");
    } else if (kid == OPS_KID_V3_LDLQ_COL_UPDATE) {
        ops_nv_ptx_header(&s, "ops_v3_ldlq_col_update", 40u, 64u);
        ops_sb_puts(&s,
            "    .reg .pred %p0;\n    .reg .u32 %r<8>;\n    .reg .u64 %rd<6>;\n    .reg .f32 %f<4>;\n"
            "    ld.param.u64 %rd0, [ka+0]; ld.param.u64 %rd1, [ka+8]; ld.param.u64 %rd2, [ka+16];\n"
            "    ld.param.u32 %r0, [ka+24]; ld.param.u32 %r1, [ka+28]; ld.param.u32 %r2, [ka+32];\n"
            "    mov.u32 %r3, %ctaid.x; shl.b32 %r3, %r3, 6; mov.u32 %r4, %tid.x; add.u32 %r3, %r3, %r4;\n"
            "    add.u32 %r5, %r2, 1; add.u32 %r5, %r5, %r3; mov.u32 %r6, %ctaid.y;\n"
            "    setp.ge.u32 %p0, %r5, %r1; @%p0 bra $Ldone;\n"
            "    setp.ge.u32 %p0, %r6, %r0; @%p0 bra $Ldone;\n"
            "    mad.wide.u32 %rd3, %r6, 4, %rd1; ld.global.f32 %f0, [%rd3];\n"
            "    mad.wide.u32 %rd4, %r3, 4, %rd2; ld.global.f32 %f1, [%rd4];\n"
            "    mad.lo.u32 %r7, %r6, %r1, %r5; mad.wide.u32 %rd5, %r7, 4, %rd0; ld.global.f32 %f2, [%rd5];\n"
            "    neg.f32 %f0, %f0; fma.rn.f32 %f2, %f0, %f1, %f2; st.global.f32 [%rd5], %f2;\n"
            "$Ldone:\n    ret;\n}\n");
    } else if (kid == OPS_KID_V3_RSPO_ICEPOP_MASK) {
        ops_nv_ptx_header(&s, "ops_v3_rspo_icepop_mask", 72u, 64u);
        ops_sb_puts(&s,
            "    .reg .pred %p<4>;\n    .reg .u32 %r<4>;\n    .reg .u64 %rd<8>;\n    .reg .f32 %f<12>;\n"
            "    ld.param.u64 %rd0, [ka+0]; ld.param.u64 %rd1, [ka+8]; ld.param.u64 %rd2, [ka+16];\n"
            "    ld.param.u64 %rd3, [ka+24]; ld.param.u64 %rd4, [ka+32];\n"
            "    ld.param.u32 %r0, [ka+40]; ld.param.f32 %f0, [ka+44]; ld.param.f32 %f1, [ka+48];\n"
            "    ld.param.f32 %f2, [ka+56]; ld.param.f32 %f3, [ka+60]; ld.param.f32 %f4, [ka+64];\n"
            "    mov.u32 %r1, %ctaid.x; shl.b32 %r1, %r1, 6; mov.u32 %r2, %tid.x; add.u32 %r1, %r1, %r2;\n"
            "    setp.ge.u32 %p0, %r1, %r0; @%p0 bra $Ldone;\n"
            "    mad.wide.u32 %rd5, %r1, 4, %rd0; ld.global.f32 %f5, [%rd5];\n"
            "    mad.wide.u32 %rd5, %r1, 4, %rd1; ld.global.f32 %f6, [%rd5];\n"
            "    mad.wide.u32 %rd5, %r1, 4, %rd2; ld.global.f32 %f7, [%rd5];\n"
            "    setp.ge.f32 %p1, %f7, %f0; setp.le.f32 %p2, %f7, %f1; and.pred %p1, %p1, %p2;\n"
            "    sub.f32 %f8, %f5, %f6; mul.f32 %f8, %f8, 0F3fb8aa3b; ex2.approx.f32 %f8, %f8;\n"
            "    max.f32 %f9, %f8, %f2; max.f32 %f9, %f9, %f3; min.f32 %f9, %f9, %f4;\n"
            "    selp.f32 %f10, %f9, 0F00000000, %p1;\n"
            "    selp.u32 %r3, 1, 0, %p1;\n"
            "    mad.wide.u32 %rd6, %r1, 4, %rd3; st.global.f32 [%rd6], %f10;\n"
            "    mad.wide.u32 %rd7, %r1, 4, %rd4; st.global.u32 [%rd7], %r3;\n"
            "$Ldone:\n    ret;\n}\n");
    } else {
        ops_nv_ptx_header(&s, "ops_v3_simko_topk_grad", 56u, 64u);
        ops_sb_puts(&s,
            "    .reg .pred %p<3>;\n    .reg .u32 %r<7>;\n    .reg .u64 %rd<7>;\n    .reg .f32 %f<8>;\n"
            "    ld.param.u64 %rd0, [ka+0]; ld.param.u64 %rd1, [ka+8]; ld.param.u64 %rd2, [ka+16]; ld.param.u64 %rd3, [ka+24];\n"
            "    ld.param.u32 %r0, [ka+32]; ld.param.u32 %r1, [ka+36];\n"
            "    ld.param.f32 %f0, [ka+40]; ld.param.f32 %f1, [ka+44]; ld.param.f32 %f2, [ka+48];\n"
            "    mov.u32 %r2, %ctaid.x; shl.b32 %r2, %r2, 6; mov.u32 %r3, %tid.x; add.u32 %r2, %r2, %r3;\n"
            "    setp.ge.u32 %p0, %r2, %r0; @%p0 bra $Ldone;\n"
            "    mad.wide.u32 %rd4, %r2, 4, %rd1; ld.global.f32 %f3, [%rd4];\n"
            "    mad.wide.u32 %rd4, %r2, 4, %rd2; ld.global.f32 %f4, [%rd4];\n"
            "    setp.lt.f32 %p1, %f4, 0F00000000; setp.gt.f32 %p2, %f3, %f0; and.pred %p1, %p1, %p2;\n"
            "    mov.u32 %r4, 0;\n"
            "$Lk:\n"
            "    setp.ge.u32 %p0, %r4, %r1; @%p0 bra $Ldone;\n"
            "    mad.lo.u32 %r5, %r2, %r1, %r4; mad.wide.u32 %rd5, %r5, 4, %rd0; ld.global.f32 %f5, [%rd5];\n"
            "    mul.f32 %f6, %f5, %f4; mul.f32 %f6, %f6, %f2;\n"
            "    setp.eq.u32 %p2, %r4, 0; and.pred %p2, %p2, %p1; @%p2 mul.f32 %f6, %f6, %f1;\n"
            "    mad.wide.u32 %rd6, %r5, 4, %rd3; st.global.f32 [%rd6], %f6;\n"
            "    add.u32 %r4, %r4, 1; bra $Lk;\n"
            "$Ldone:\n    ret;\n}\n");
    }
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_v3_gdn_hh_fwd(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_v3_gdn_hh_fwd", 96u, 64u);
    ops_sb_puts(&s,
        "    .shared .align 16 .b8 sh_s[32768];\n"
        "    .reg .pred %p<5>;\n"
        "    .reg .u32  %r<24>;\n"
        "    .reg .u64  %rd<20>;\n"
        "    .reg .f32  %f<10>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* q */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* k */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* v */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* g */
        "    ld.param.u64 %rd4, [ka+32];\n"  /* beta */
        "    ld.param.u64 %rd5, [ka+40];\n"  /* init */
        "    ld.param.u64 %rd6, [ka+48];\n"  /* out */
        "    ld.param.u64 %rd7, [ka+56];\n"  /* final */
        "    ld.param.u64 %rd8, [ka+64];\n"  /* shist */
        "    ld.param.u32 %r0,  [ka+72];\n"  /* T */
        "    ld.param.u32 %r1,  [ka+76];\n"  /* r */
        "    ld.param.u32 %r2,  [ka+80];\n"  /* d_k */
        "    ld.param.u32 %r3,  [ka+84];\n"  /* d_v */
        "    ld.param.u32 %r4,  [ka+88];\n"  /* flags */
        "    mov.u32 %r5, %ctaid.x; mov.u32 %r6, %tid.x;\n" /* bh, lane */
        "    setp.lt.u32 %p1, %r6, %r3;\n"   /* lane < d_v */
        "    shl.b32 %r7, %r6, 2; cvt.u64.u32 %rd19, %r7;\n" /* lane * 4 */
        "    shl.b32 %r8,  %r2, 2;\n"        /* dk4 */
        "    shl.b32 %r9,  %r3, 2;\n"        /* dv4 */
        "    mul.lo.u32 %r10, %r1, %r8;\n"   /* rdk4 */
        "    mul.lo.u32 %r11, %r1, %r9;\n"   /* rdv4 */
        "    mul.lo.u32 %r12, %r2, %r9;\n"   /* dkdv4 */
        "    shl.b32 %r13, %r1, 2;\n"        /* r4 */
        "    mul.wide.u32 %rd9, %r5, %r0;\n" /* bh * T */
        "    cvt.u64.u32 %rd10, %r8;  mul.lo.u64 %rd11, %rd9, %rd10; add.u64 %rd0, %rd0, %rd11;\n"
        "    cvt.u64.u32 %rd10, %r10; mul.lo.u64 %rd11, %rd9, %rd10; add.u64 %rd1, %rd1, %rd11;\n"
        "    cvt.u64.u32 %rd10, %r11; mul.lo.u64 %rd11, %rd9, %rd10; add.u64 %rd2, %rd2, %rd11;\n"
        "    shl.b64 %rd11, %rd9, 2;  add.u64 %rd3, %rd3, %rd11;\n"
        "    cvt.u64.u32 %rd10, %r13; mul.lo.u64 %rd11, %rd9, %rd10; add.u64 %rd4, %rd4, %rd11;\n"
        "    mul.wide.u32 %rd11, %r5, %r12; add.u64 %rd5, %rd5, %rd11; add.u64 %rd7, %rd7, %rd11;\n"
        "    cvt.u64.u32 %rd10, %r9;  mul.lo.u64 %rd11, %rd9, %rd10; add.u64 %rd6, %rd6, %rd11;\n"
        "    cvt.u64.u32 %rd10, %r12; mul.lo.u64 %rd11, %rd9, %rd10; add.u64 %rd8, %rd8, %rd11;\n"
        "    cvt.u64.u32 %rd12, %r8; cvt.u64.u32 %rd13, %r9;\n" /* dk4, dv4 u64 */
        "    and.b32 %r14, %r4, 1; setp.ne.u32 %p2, %r14, 0;\n"
        "    mov.u32 %r15, 0; mov.u32 %r22, sh_s; add.u32 %r22, %r22, %r7;\n"
        "$Lin_lp:\n"
        "    setp.ge.u32 %p0, %r15, %r2; @%p0 bra $Lin_dn;\n"
        "    mov.f32 %f0, 0F00000000;\n"
        "    @!%p2 bra $Lin_st;\n"
        "    @%p1 add.u64 %rd14, %rd5, %rd19;\n"
        "    @%p1 ld.global.f32 %f0, [%rd14];\n"
        "    add.u64 %rd5, %rd5, %rd13;\n"
        "$Lin_st:\n"
        "    shl.b32 %r16, %r15, 8; add.u32 %r17, %r22, %r16;\n"
        "    st.shared.f32 [%r17], %f0;\n"
        "    add.u32 %r15, %r15, 1; bra $Lin_lp;\n"
        "$Lin_dn:\n"
        "    and.b32 %r14, %r4, 4; setp.ne.u32 %p3, %r14, 0;\n"
        "    mov.u32 %r18, 0;\n"
        "$Lt_lp:\n"
        "    setp.ge.u32 %p0, %r18, %r0; @%p0 bra $Lt_dn;\n"
        "    ld.global.f32 %f1, [%rd3]; add.u64 %rd3, %rd3, 4;\n"
        "    max.f32 %f1, %f1, 0Fc2a00000; min.f32 %f1, %f1, 0F00000000;\n"
        "    mul.f32 %f1, %f1, 0F3fb8aa3b; ex2.approx.f32 %f1, %f1;\n"
        "    mov.u32 %r15, 0;\n"
        "$Ld_lp:\n"
        "    setp.ge.u32 %p0, %r15, %r2; @%p0 bra $Ld_dn;\n"
        "    shl.b32 %r16, %r15, 8; add.u32 %r17, %r22, %r16;\n"
        "    ld.shared.f32 %f0, [%r17]; mul.f32 %f0, %f0, %f1; st.shared.f32 [%r17], %f0;\n"
        "    @!%p3 bra $Ld_nx;\n"
        "    @%p1 add.u64 %rd14, %rd8, %rd19;\n"
        "    @%p1 st.global.f32 [%rd14], %f0;\n"
        "    add.u64 %rd8, %rd8, %rd13;\n"
        "$Ld_nx:\n"
        "    add.u32 %r15, %r15, 1; bra $Ld_lp;\n"
        "$Ld_dn:\n"
        "    mov.u32 %r19, 0;\n");
    ops_sb_puts(&s,
        "$Lu_lp:\n"
        "    setp.ge.u32 %p0, %r19, %r1; @%p0 bra $Lu_dn;\n"
        "    mov.f32 %f2, 0F00000000; mov.u32 %r15, 0;\n"
        "$Lp_lp:\n"
        "    setp.ge.u32 %p0, %r15, %r2; @%p0 bra $Lp_dn;\n"
        "    mad.wide.u32 %rd14, %r15, 4, %rd1; ld.global.f32 %f3, [%rd14];\n"
        "    shl.b32 %r16, %r15, 8; add.u32 %r17, %r22, %r16; ld.shared.f32 %f0, [%r17];\n"
        "    fma.rn.f32 %f2, %f3, %f0, %f2;\n"
        "    add.u32 %r15, %r15, 1; bra $Lp_lp;\n"
        "$Lp_dn:\n"
        "    ld.global.f32 %f4, [%rd4]; mov.f32 %f5, 0F00000000;\n"
        "    @%p1 add.u64 %rd14, %rd2, %rd19;\n"
        "    @%p1 ld.global.f32 %f5, [%rd14];\n"
        "    sub.f32 %f5, %f5, %f2; mul.f32 %f5, %f5, %f4;\n"
        "    mov.u32 %r15, 0;\n"
        "$Lr_lp:\n"
        "    setp.ge.u32 %p0, %r15, %r2; @%p0 bra $Lr_dn;\n"
        "    mad.wide.u32 %rd14, %r15, 4, %rd1; ld.global.f32 %f3, [%rd14];\n"
        "    shl.b32 %r16, %r15, 8; add.u32 %r17, %r22, %r16;\n"
        "    ld.shared.f32 %f0, [%r17]; fma.rn.f32 %f0, %f3, %f5, %f0; st.shared.f32 [%r17], %f0;\n"
        "    add.u32 %r15, %r15, 1; bra $Lr_lp;\n"
        "$Lr_dn:\n"
        "    add.u64 %rd1, %rd1, %rd12; add.u64 %rd2, %rd2, %rd13; add.u64 %rd4, %rd4, 4;\n"
        "    add.u32 %r19, %r19, 1; bra $Lu_lp;\n"
        "$Lu_dn:\n"
        "    mov.f32 %f2, 0F00000000; mov.u32 %r15, 0;\n"
        "$Lo_lp:\n"
        "    setp.ge.u32 %p0, %r15, %r2; @%p0 bra $Lo_dn;\n"
        "    mad.wide.u32 %rd14, %r15, 4, %rd0; ld.global.f32 %f3, [%rd14];\n"
        "    shl.b32 %r16, %r15, 8; add.u32 %r17, %r22, %r16; ld.shared.f32 %f0, [%r17];\n"
        "    fma.rn.f32 %f2, %f3, %f0, %f2;\n"
        "    add.u32 %r15, %r15, 1; bra $Lo_lp;\n"
        "$Lo_dn:\n"
        "    @%p1 add.u64 %rd14, %rd6, %rd19;\n"
        "    @%p1 st.global.f32 [%rd14], %f2;\n"
        "    add.u64 %rd0, %rd0, %rd12; add.u64 %rd6, %rd6, %rd13;\n"
        "    add.u32 %r18, %r18, 1; bra $Lt_lp;\n"
        "$Lt_dn:\n"
        "    and.b32 %r14, %r4, 2; setp.eq.u32 %p4, %r14, 0; @%p4 bra $Ldone;\n"
        "    mov.u32 %r15, 0;\n"
        "$Lf_lp:\n"
        "    setp.ge.u32 %p0, %r15, %r2; @%p0 bra $Ldone;\n"
        "    shl.b32 %r16, %r15, 8; add.u32 %r17, %r22, %r16; ld.shared.f32 %f0, [%r17];\n"
        "    @%p1 add.u64 %rd14, %rd7, %rd19;\n"
        "    @%p1 st.global.f32 [%rd14], %f0;\n"
        "    add.u64 %rd7, %rd7, %rd13; add.u32 %r15, %r15, 1; bra $Lf_lp;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_v3_gdn_hh_bwd(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_v3_gdn_hh_bwd", 136u, 64u);
    ops_sb_puts(&s,
        "    .shared .align 16 .b8 sh_s[32768];\n"
        "    .shared .align 16 .b8 sh_ds[32768];\n"
        "    .shared .align 4  .b8 _red[8];\n"
        "    .reg .pred %p<6>, %p_rt0;\n"
        "    .reg .u32  %r<26>, %r_rt<3>;\n"
        "    .reg .s32  %rs<4>;\n"
        "    .reg .u64  %rd<28>;\n"
        "    .reg .f32  %f<18>, %e<4>, %f_rt0;\n"
        "    ld.param.u64 %rd0,  [ka+0];\n"   /* q */
        "    ld.param.u64 %rd1,  [ka+8];\n"   /* k */
        "    ld.param.u64 %rd2,  [ka+16];\n"  /* v */
        "    ld.param.u64 %rd3,  [ka+24];\n"  /* g */
        "    ld.param.u64 %rd4,  [ka+32];\n"  /* beta */
        "    ld.param.u64 %rd5,  [ka+40];\n"  /* shist */
        "    ld.param.u64 %rd6,  [ka+48];\n"  /* dout */
        "    ld.param.u64 %rd7,  [ka+56];\n"  /* dfinal */
        "    ld.param.u64 %rd8,  [ka+64];\n"  /* dq */
        "    ld.param.u64 %rd9,  [ka+72];\n"  /* dk */
        "    ld.param.u64 %rd10, [ka+80];\n"  /* dv */
        "    ld.param.u64 %rd11, [ka+88];\n"  /* dg */
        "    ld.param.u64 %rd12, [ka+96];\n"  /* dbeta */
        "    ld.param.u64 %rd13, [ka+104];\n" /* dinit */
        "    ld.param.u32 %r0,   [ka+112];\n" /* T */
        "    ld.param.u32 %r1,   [ka+116];\n" /* r */
        "    ld.param.u32 %r2,   [ka+120];\n" /* d_k */
        "    ld.param.u32 %r3,   [ka+124];\n" /* d_v */
        "    ld.param.u32 %r4,   [ka+128];\n" /* flags */
        "    mov.u32 %r5, %ctaid.x; mov.u32 %r6, %tid.x;\n"
        "    setp.lt.u32 %p1, %r6, %r3;\n"    /* lane < d_v */
        "    setp.eq.u32 %p2, %r6, 0;\n"      /* lane == 0 */
        "    shl.b32 %r7, %r6, 2; cvt.u64.u32 %rd14, %r7;\n"
        "    shl.b32 %r8,  %r2, 2; shl.b32 %r9,  %r3, 2;\n"
        "    mul.lo.u32 %r10, %r1, %r8; mul.lo.u32 %r11, %r1, %r9;\n"
        "    mul.lo.u32 %r12, %r2, %r9; shl.b32 %r13, %r1, 2;\n"
        "    mul.wide.u32 %rd15, %r5, %r0;\n" /* bh * T */
        "    cvt.u64.u32 %rd16, %r8;  mul.lo.u64 %rd17, %rd15, %rd16; add.u64 %rd0,  %rd0,  %rd17; add.u64 %rd8,  %rd8,  %rd17;\n"
        "    cvt.u64.u32 %rd16, %r10; mul.lo.u64 %rd17, %rd15, %rd16; add.u64 %rd1,  %rd1,  %rd17; add.u64 %rd9,  %rd9,  %rd17;\n"
        "    cvt.u64.u32 %rd16, %r11; mul.lo.u64 %rd17, %rd15, %rd16; add.u64 %rd2,  %rd2,  %rd17; add.u64 %rd10, %rd10, %rd17;\n"
        "    shl.b64 %rd17, %rd15, 2; add.u64 %rd3, %rd3, %rd17; add.u64 %rd11, %rd11, %rd17;\n"
        "    cvt.u64.u32 %rd16, %r13; mul.lo.u64 %rd17, %rd15, %rd16; add.u64 %rd4,  %rd4,  %rd17; add.u64 %rd12, %rd12, %rd17;\n"
        "    cvt.u64.u32 %rd16, %r12; mul.lo.u64 %rd17, %rd15, %rd16; add.u64 %rd5,  %rd5,  %rd17;\n"
        "    cvt.u64.u32 %rd16, %r9;  mul.lo.u64 %rd17, %rd15, %rd16; add.u64 %rd6,  %rd6,  %rd17;\n"
        "    mul.wide.u32 %rd17, %r5, %r12; add.u64 %rd7, %rd7, %rd17; add.u64 %rd13, %rd13, %rd17;\n"
        "    cvt.u64.u32 %rd18, %r8; cvt.u64.u32 %rd19, %r9;\n"
        "    mov.u32 %r22, sh_s;  add.u32 %r22, %r22, %r7;\n"
        "    mov.u32 %r23, sh_ds; add.u32 %r23, %r23, %r7;\n"
        "    and.b32 %r14, %r4, 1; setp.ne.u32 %p3, %r14, 0;\n"
        "    mov.u32 %r15, 0;\n"
        "$Lbi_lp:\n"
        "    setp.ge.u32 %p0, %r15, %r2; @%p0 bra $Lbi_dn;\n"
        "    mov.f32 %f0, 0F00000000;\n"
        "    @!%p3 bra $Lbi_st;\n"
        "    @%p1 add.u64 %rd16, %rd7, %rd14; @%p1 ld.global.f32 %f0, [%rd16];\n"
        "    add.u64 %rd7, %rd7, %rd19;\n"
        "$Lbi_st:\n"
        "    shl.b32 %r16, %r15, 8; add.u32 %r17, %r23, %r16; st.shared.f32 [%r17], %f0;\n"
        "    add.u32 %r15, %r15, 1; bra $Lbi_lp;\n"
        "$Lbi_dn:\n"
        "    sub.s32 %rs0, %r0, 1;\n");
    ops_sb_puts(&s,
        "$Lbt_lp:\n"
        "    setp.lt.s32 %p0, %rs0, 0; @%p0 bra $Lbt_dn;\n"
        "    mul.wide.u32 %rd20, %rs0, %r12; add.u64 %rd20, %rd5, %rd20;\n" /* shist_t */
        "    mov.u32 %r15, 0;\n"
        "$Lls_lp:\n"
        "    setp.ge.u32 %p0, %r15, %r2; @%p0 bra $Lls_dn;\n"
        "    mov.f32 %f0, 0F00000000;\n"
        "    @%p1 add.u64 %rd16, %rd20, %rd14; @%p1 ld.global.f32 %f0, [%rd16];\n"
        "    shl.b32 %r16, %r15, 8; add.u32 %r17, %r22, %r16; st.shared.f32 [%r17], %f0;\n"
        "    add.u64 %rd20, %rd20, %rd19; add.u32 %r15, %r15, 1; bra $Lls_lp;\n"
        "$Lls_dn:\n"
        "    mul.wide.u32 %rd21, %rs0, %r10; add.u64 %rd21, %rd1, %rd21;\n" /* k_t */
        "    mul.wide.u32 %rd22, %rs0, %r11; add.u64 %rd22, %rd2, %rd22;\n" /* v_t */
        "    mul.wide.u32 %rd23, %rs0, %r13; add.u64 %rd23, %rd4, %rd23;\n" /* beta_t */
        "    mov.u32 %r19, 0;\n"
        "$Lrf_lp:\n"
        "    setp.ge.u32 %p0, %r19, %r1; @%p0 bra $Lrf_dn;\n"
        "    mov.f32 %f2, 0F00000000; mov.u32 %r15, 0;\n"
        "$Lrp_lp:\n"
        "    setp.ge.u32 %p0, %r15, %r2; @%p0 bra $Lrp_dn;\n"
        "    mad.wide.u32 %rd16, %r15, 4, %rd21; ld.global.f32 %f3, [%rd16];\n"
        "    shl.b32 %r16, %r15, 8; add.u32 %r17, %r22, %r16; ld.shared.f32 %f0, [%r17];\n"
        "    fma.rn.f32 %f2, %f3, %f0, %f2; add.u32 %r15, %r15, 1; bra $Lrp_lp;\n"
        "$Lrp_dn:\n"
        "    ld.global.f32 %f4, [%rd23]; mov.f32 %f5, 0F00000000;\n"
        "    @%p1 add.u64 %rd16, %rd22, %rd14; @%p1 ld.global.f32 %f5, [%rd16];\n"
        "    sub.f32 %f6, %f5, %f2; selp.f32 %f6, %f6, 0F00000000, %p1;\n"
        "    setp.eq.u32 %p4, %r19, 0; @%p4 mov.f32 %e0, %f6;\n"
        "    setp.eq.u32 %p4, %r19, 1; @%p4 mov.f32 %e1, %f6;\n"
        "    setp.eq.u32 %p4, %r19, 2; @%p4 mov.f32 %e2, %f6;\n"
        "    setp.eq.u32 %p4, %r19, 3; @%p4 mov.f32 %e3, %f6;\n"
        "    mul.f32 %f5, %f4, %f6; mov.u32 %r15, 0;\n"
        "$Lru_lp:\n"
        "    setp.ge.u32 %p0, %r15, %r2; @%p0 bra $Lru_dn;\n"
        "    mad.wide.u32 %rd16, %r15, 4, %rd21; ld.global.f32 %f3, [%rd16];\n"
        "    shl.b32 %r16, %r15, 8; add.u32 %r17, %r22, %r16;\n"
        "    ld.shared.f32 %f0, [%r17]; fma.rn.f32 %f0, %f3, %f5, %f0; st.shared.f32 [%r17], %f0;\n"
        "    add.u32 %r15, %r15, 1; bra $Lru_lp;\n"
        "$Lru_dn:\n"
        "    add.u64 %rd21, %rd21, %rd18; add.u64 %rd22, %rd22, %rd19; add.u64 %rd23, %rd23, 4;\n"
        "    add.u32 %r19, %r19, 1; bra $Lrf_lp;\n"
        "$Lrf_dn:\n"
        "    mul.wide.u32 %rd16, %rs0, %r9; add.u64 %rd16, %rd6, %rd16;\n"
        "    mov.f32 %f7, 0F00000000; @%p1 add.u64 %rd16, %rd16, %rd14; @%p1 ld.global.f32 %f7, [%rd16];\n"
        "    mul.wide.u32 %rd24, %rs0, %r8; add.u64 %rd25, %rd8, %rd24; add.u64 %rd24, %rd0, %rd24;\n"
        "    mov.u32 %r15, 0;\n"
        "$Ldq_lp:\n"
        "    setp.ge.u32 %p0, %r15, %r2; @%p0 bra $Ldq_dn;\n"
        "    mad.wide.u32 %rd16, %r15, 4, %rd24; ld.global.f32 %f3, [%rd16];\n"
        "    shl.b32 %r16, %r15, 8; add.u32 %r17, %r22, %r16; add.u32 %r20, %r23, %r16;\n"
        "    ld.shared.f32 %f0, [%r17]; ld.shared.f32 %f8, [%r20];\n"
        "    mul.f32 %f9, %f0, %f7;\n");
    ops_nv_emit_wg64_sum_f32(&s, "%f9", "gdq");
    ops_sb_puts(&s,
        "    @%p2 mad.wide.u32 %rd16, %r15, 4, %rd25; @%p2 st.global.f32 [%rd16], %f9;\n"
        "    fma.rn.f32 %f8, %f3, %f7, %f8; st.shared.f32 [%r20], %f8;\n"
        "    add.u32 %r15, %r15, 1; bra $Ldq_lp;\n"
        "$Ldq_dn:\n"
        "    add.u32 %r21, %rs0, 1;\n"
        "    mul.wide.u32 %rd24, %r21, %r10; add.u64 %rd24, %rd9,  %rd24;\n" /* dk_end */
        "    mul.wide.u32 %rd25, %r21, %r11; add.u64 %rd25, %rd10, %rd25;\n" /* dv_end */
        "    mul.wide.u32 %rd26, %r21, %r13; add.u64 %rd26, %rd12, %rd26;\n" /* dbeta_end */
        "    sub.s32 %rs1, %r1, 1;\n"
        "$Lbu_lp:\n"
        "    setp.lt.s32 %p0, %rs1, 0; @%p0 bra $Lbu_dn;\n"
        "    sub.u64 %rd21, %rd21, %rd18; sub.u64 %rd22, %rd22, %rd19; sub.u64 %rd23, %rd23, 4;\n"
        "    sub.u64 %rd24, %rd24, %rd18; sub.u64 %rd25, %rd25, %rd19; sub.u64 %rd26, %rd26, 4;\n"
        "    mov.f32 %f6, %e0;\n"
        "    setp.eq.s32 %p4, %rs1, 1; @%p4 mov.f32 %f6, %e1;\n"
        "    setp.eq.s32 %p4, %rs1, 2; @%p4 mov.f32 %f6, %e2;\n"
        "    setp.eq.s32 %p4, %rs1, 3; @%p4 mov.f32 %f6, %e3;\n"
        "    ld.global.f32 %f4, [%rd23]; mul.f32 %f5, %f4, %f6;\n" /* beta_u, delta_u */
        "    mov.f32 %f10, 0F00000000; mov.u32 %r15, 0;\n"
        "$Ldd_lp:\n"
        "    setp.ge.u32 %p0, %r15, %r2; @%p0 bra $Ldd_dn;\n"
        "    mad.wide.u32 %rd16, %r15, 4, %rd21; ld.global.f32 %f3, [%rd16];\n"
        "    shl.b32 %r16, %r15, 8; add.u32 %r20, %r23, %r16; ld.shared.f32 %f8, [%r20];\n"
        "    fma.rn.f32 %f10, %f3, %f8, %f10; add.u32 %r15, %r15, 1; bra $Ldd_lp;\n"
        "$Ldd_dn:\n"
        "    selp.f32 %f10, %f10, 0F00000000, %p1;\n"
        "    mul.f32 %f11, %f4, %f10;\n" /* dv */
        "    @%p1 add.u64 %rd16, %rd25, %rd14; @%p1 st.global.f32 [%rd16], %f11;\n"
        "    mul.f32 %f12, %f10, %f6;\n");
    ops_nv_emit_wg64_sum_f32(&s, "%f12", "gdb");
    ops_sb_puts(&s,
        "    @%p2 st.global.f32 [%rd26], %f12;\n"
        "    neg.f32 %f13, %f11;\n" /* d_pred = -dv */
        "    mov.u32 %r15, 0;\n"
        "$Ldk_lp:\n"
        "    setp.ge.u32 %p0, %r15, %r2; @%p0 bra $Ldk_dn;\n"
        "    mad.wide.u32 %rd16, %r15, 4, %rd21; ld.global.f32 %f3, [%rd16];\n"
        "    shl.b32 %r16, %r15, 8; add.u32 %r17, %r22, %r16; add.u32 %r20, %r23, %r16;\n"
        "    ld.shared.f32 %f0, [%r17]; ld.shared.f32 %f8, [%r20];\n"
        "    neg.f32 %f14, %f3; fma.rn.f32 %f0, %f14, %f5, %f0; st.shared.f32 [%r17], %f0;\n"
        "    mul.f32 %f9, %f8, %f5; fma.rn.f32 %f9, %f0, %f13, %f9;\n");
    ops_nv_emit_wg64_sum_f32(&s, "%f9", "gdk");
    ops_sb_puts(&s,
        "    @%p2 mad.wide.u32 %rd16, %r15, 4, %rd24; @%p2 st.global.f32 [%rd16], %f9;\n"
        "    fma.rn.f32 %f8, %f3, %f13, %f8; st.shared.f32 [%r20], %f8;\n"
        "    add.u32 %r15, %r15, 1; bra $Ldk_lp;\n"
        "$Ldk_dn:\n"
        "    sub.s32 %rs1, %rs1, 1; bra $Lbu_lp;\n"
        "$Lbu_dn:\n"
        "    mad.wide.u32 %rd16, %rs0, 4, %rd3; ld.global.f32 %f1, [%rd16];\n"
        "    max.f32 %f1, %f1, 0Fc2a00000; min.f32 %f1, %f1, 0F00000000;\n"
        "    mul.f32 %f1, %f1, 0F3fb8aa3b; ex2.approx.f32 %f1, %f1;\n"
        "    mov.f32 %f15, 0F00000000; mov.u32 %r15, 0;\n"
        "$Ldg_lp:\n"
        "    setp.ge.u32 %p0, %r15, %r2; @%p0 bra $Ldg_dn;\n"
        "    shl.b32 %r16, %r15, 8; add.u32 %r17, %r22, %r16; add.u32 %r20, %r23, %r16;\n"
        "    ld.shared.f32 %f0, [%r17]; ld.shared.f32 %f8, [%r20];\n"
        "    fma.rn.f32 %f15, %f8, %f0, %f15;\n"
        "    mul.f32 %f8, %f8, %f1; st.shared.f32 [%r20], %f8;\n"
        "    add.u32 %r15, %r15, 1; bra $Ldg_lp;\n"
        "$Ldg_dn:\n"
        "    selp.f32 %f15, %f15, 0F00000000, %p1;\n");
    ops_nv_emit_wg64_sum_f32(&s, "%f15", "gdg");
    ops_sb_puts(&s,
        "    @%p2 mad.wide.u32 %rd16, %rs0, 4, %rd11; @%p2 st.global.f32 [%rd16], %f15;\n"
        "    sub.s32 %rs0, %rs0, 1; bra $Lbt_lp;\n"
        "$Lbt_dn:\n"
        "    and.b32 %r14, %r4, 2; setp.eq.u32 %p5, %r14, 0; @%p5 bra $Ldone;\n"
        "    mov.u32 %r15, 0;\n"
        "$Lbf_lp:\n"
        "    setp.ge.u32 %p0, %r15, %r2; @%p0 bra $Ldone;\n"
        "    shl.b32 %r16, %r15, 8; add.u32 %r20, %r23, %r16; ld.shared.f32 %f8, [%r20];\n"
        "    @%p1 add.u64 %rd16, %rd13, %rd14; @%p1 st.global.f32 [%rd16], %f8;\n"
        "    add.u64 %rd13, %rd13, %rd19; add.u32 %r15, %r15, 1; bra $Lbf_lp;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

const char *ops_nv_v3_advanced_kernel_src(enum kiln_ops_kid kid, char **owned_out) {
    *owned_out = NULL;
    char *s = NULL;
    switch (kid) {
    case OPS_KID_V3_GSPO_SEQ_LOSS:    s = gen_nv_v3_gspo(); break;
    case OPS_KID_V3_TILED_VOCAB_BWD:  s = gen_nv_v3_tiled_vocab_bwd(); break;
    case OPS_KID_V3_HESSIAN_ACCUM:    s = gen_nv_v3_hessian(); break;
    case OPS_KID_V3_GSQ_CODEBOOK_FWD: s = gen_nv_v3_gsq_codebook(0); break;
    case OPS_KID_V3_GSQ_CODEBOOK_BWD: s = gen_nv_v3_gsq_codebook(1); break;
    case OPS_KID_V3_REPACK_MXFP4:     s = gen_nv_v3_repack_mxfp4(); break;
    case OPS_KID_V3_MXFP4_MOE_GEMM:   s = gen_nv_v3_mxfp4_moe(); break;
    case OPS_KID_V3_SMOOTH_UP_DOWN:
    case OPS_KID_V3_LDLQ_COL_UPDATE:
    case OPS_KID_V3_RSPO_ICEPOP_MASK:
    case OPS_KID_V3_SIMKO_TOPK_GRAD:  s = gen_nv_v3_bundle2(kid); break;
    case OPS_KID_V3_GDN_HH_FWD:       s = gen_nv_v3_gdn_hh_fwd(); break;
    case OPS_KID_V3_GDN_HH_BWD:       s = gen_nv_v3_gdn_hh_bwd(); break;
    default: return NULL;
    }
    *owned_out = s;
    return s;
}
