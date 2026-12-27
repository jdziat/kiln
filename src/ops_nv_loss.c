/* SPDX-License-Identifier: MIT */
/* libkiln_ops NVIDIA Blackwell (sm_121a) PTX 8.8 Module 2:
 * Cut-Cross-Entropy (CCE LSE, dHidden, dWeight), CE BF16 Fwd+Bwd, Rho-1 Mask. */
#include "ops_nv_common.h"

#include <stdlib.h>

static char *gen_nv_cce_lse(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_cce_lse", 112u, 64u);
    ops_sb_puts(&s,
        "    .shared .align 4 .b8 _red[8];\n"
        "    .reg .pred %p<6>, %p_rt0;\n    .reg .b16 %h<2>;\n"
        "    .reg .s32 %rs0;\n"
        "    .reg .u32 %r<18>, %r_rt<3>;\n    .reg .u64 %rd<14>;\n    .reg .f32 %f<14>, %f_rt0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* hidden */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* lm_head */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* targets */
        "    ld.param.u64 %rd3, [ka+32];\n"  /* tea_ids */
        "    ld.param.u64 %rd12, [ka+40];\n" /* tea_probs */
        "    ld.param.u64 %rd4, [ka+48];\n"  /* out_loss */
        "    ld.param.u64 %rd5, [ka+56];\n"  /* out_lse */
        "    ld.param.u32 %r0,  [ka+80];\n"  /* num_tokens */
        "    ld.param.u32 %r1,  [ka+84];\n"  /* D */
        "    ld.param.u32 %r2,  [ka+88];\n"  /* V */
        "    ld.param.u32 %r15, [ka+92];\n"  /* kl_topk */
        "    ld.param.f32 %f10, [ka+96];\n"  /* kl_weight */
        "    ld.param.u32 %r3,  [ka+104];\n" /* flags: bit0=bf16 */
        "    mov.u32 %r4, %ctaid.x; mov.u32 %r5, %tid.x;\n"
        "    setp.ge.u32 %p0, %r4, %r0; @%p0 bra $Ldone;\n"
        "    mad.wide.u32 %rd6, %r4, 4, %rd2; ld.global.s32 %rs0, [%rd6];\n"
        "    setp.lt.s32 %p4, %rs0, 0; @!%p4 bra $Lact;\n"
        "    setp.ne.u32 %p0, %r5, 0; @%p0 bra $Ldone;\n"
        "    mad.wide.u32 %rd9, %r4, 4, %rd4; st.global.f32 [%rd9], 0F00000000;\n"
        "    mad.wide.u32 %rd9, %r4, 4, %rd5; st.global.f32 [%rd9], 0F00000000;\n"
        "    bra $Ldone;\n"
        "$Lact:\n"
        "    mov.b32 %r7, %rs0;\n"
        "    and.b32 %r6, %r3, 1; setp.ne.u32 %p1, %r6, 0;\n"
        "    mov.f32 %f1, 0Fff7fffff; mov.f32 %f2, 0F00000000; mov.f32 %f3, 0F00000000;\n"
        "    mov.u32 %r8, %r5;\n"
        "$Lvloop:\n"
        "    setp.ge.u32 %p0, %r8, %r2; @%p0 bra $Lvdone;\n"
        "    mov.f32 %f4, 0F00000000; mov.u32 %r9, 0;\n"
        "$Ldloop:\n"
        "    setp.ge.u32 %p0, %r9, %r1; @%p0 bra $Lddone;\n"
        "    mad.lo.u32 %r10, %r4, %r1, %r9; mad.lo.u32 %r11, %r8, %r1, %r9;\n"
        "    @%p1 bra $Lbf;\n"
        "    mad.wide.u32 %rd7, %r10, 4, %rd0; ld.global.f32 %f5, [%rd7];\n"
        "    mad.wide.u32 %rd8, %r11, 4, %rd1; ld.global.f32 %f6, [%rd8]; bra $Ldp;\n"
        "$Lbf:\n"
        "    mad.wide.u32 %rd7, %r10, 2, %rd0; ld.global.u16 %h0, [%rd7];\n"
        "    cvt.u32.u16 %r12, %h0; shl.b32 %r12, %r12, 16; mov.b32 %f5, %r12;\n"
        "    mad.wide.u32 %rd8, %r11, 2, %rd1; ld.global.u16 %h1, [%rd8];\n"
        "    cvt.u32.u16 %r13, %h1; shl.b32 %r13, %r13, 16; mov.b32 %f6, %r13;\n"
        "$Ldp:\n"
        "    fma.rn.f32 %f4, %f5, %f6, %f4; add.u32 %r9, %r9, 1; bra $Ldloop;\n"
        "$Lddone:\n"
        "    setp.eq.u32 %p2, %r8, %r7; @%p2 mov.f32 %f3, %f4;\n"
        "    max.f32 %f7, %f1, %f4;\n"
        "    sub.f32 %f8, %f1, %f7; mul.f32 %f8, %f8, 0F3fb8aa3b; ex2.approx.f32 %f8, %f8;\n"
        "    sub.f32 %f9, %f4, %f7; mul.f32 %f9, %f9, 0F3fb8aa3b; ex2.approx.f32 %f9, %f9;\n"
        "    fma.rn.f32 %f2, %f2, %f8, %f9; mov.f32 %f1, %f7;\n"
        "    add.u32 %r8, %r8, 64; bra $Lvloop;\n"
        "$Lvdone:\n"
        "    mov.f32 %f7, %f1;\n");
    ops_nv_emit_wg64_max_f32(&s, "%f7", "ccem");
    ops_sb_puts(&s,
        "    sub.f32 %f8, %f1, %f7; mul.f32 %f8, %f8, 0F3fb8aa3b; ex2.approx.f32 %f8, %f8;\n"
        "    mul.f32 %f2, %f2, %f8;\n");
    ops_nv_emit_wg64_sum_f32(&s, "%f2", "cces");
    ops_nv_emit_wg64_sum_f32(&s, "%f3", "ccet");
    ops_sb_puts(&s,
        "    lg2.approx.f32 %f8, %f2; mul.f32 %f8, %f8, 0F3f317218; add.f32 %f8, %f8, %f7;\n" /* lse */
        "    sub.f32 %f9, %f8, %f3;\n" /* ce = lse - z_tgt */
        "    setp.eq.u32 %p3, %r15, 0; @%p3 bra $Lst;\n"
        "    mov.f32 %f11, 0F00000000; mov.u32 %r16, 0;\n" /* kl_sum, k_idx */
        "$Lkll:\n"
        "    setp.ge.u32 %p0, %r16, %r15; @%p0 bra $Lkl_dn;\n"
        "    mad.lo.u32 %r14, %r4, %r15, %r16;\n"
        "    mad.wide.u32 %rd13, %r14, 4, %rd3; ld.global.u32 %r17, [%rd13];\n" /* tid */
        "    mad.wide.u32 %rd13, %r14, 4, %rd12; ld.global.f32 %f12, [%rd13];\n" /* p_tea */
        "    mov.f32 %f4, 0F00000000; mov.u32 %r9, %r5;\n"
        "$Lkld:\n"
        "    setp.ge.u32 %p0, %r9, %r1; @%p0 bra $Lkld_d;\n"
        "    mad.lo.u32 %r10, %r4, %r1, %r9; mad.lo.u32 %r11, %r17, %r1, %r9;\n"
        "    @%p1 bra $Lklbf;\n"
        "    mad.wide.u32 %rd7, %r10, 4, %rd0; ld.global.f32 %f5, [%rd7];\n"
        "    mad.wide.u32 %rd8, %r11, 4, %rd1; ld.global.f32 %f6, [%rd8]; bra $Lkldp;\n"
        "$Lklbf:\n"
        "    mad.wide.u32 %rd7, %r10, 2, %rd0; ld.global.u16 %h0, [%rd7];\n"
        "    cvt.u32.u16 %r12, %h0; shl.b32 %r12, %r12, 16; mov.b32 %f5, %r12;\n"
        "    mad.wide.u32 %rd8, %r11, 2, %rd1; ld.global.u16 %h1, [%rd8];\n"
        "    cvt.u32.u16 %r13, %h1; shl.b32 %r13, %r13, 16; mov.b32 %f6, %r13;\n"
        "$Lkldp:\n    fma.rn.f32 %f4, %f5, %f6, %f4; add.u32 %r9, %r9, 64; bra $Lkld;\n"
        "$Lkld_d:\n");
    ops_nv_emit_wg64_sum_f32(&s, "%f4", "ckl");
    ops_sb_puts(&s,
        "    sub.f32 %f13, %f8, %f4; fma.rn.f32 %f11, %f12, %f13, %f11;\n"
        "    add.u32 %r16, %r16, 1; bra $Lkll;\n"
        "$Lkl_dn:\n"
        "    sub.f32 %f13, 0F3f800000, %f10; mul.f32 %f9, %f9, %f13; fma.rn.f32 %f9, %f10, %f11, %f9;\n"
        "$Lst:\n"
        "    setp.ne.u32 %p0, %r5, 0; @%p0 bra $Ldone;\n"
        "    mad.wide.u32 %rd9, %r4, 4, %rd5; st.global.f32 [%rd9], %f8;\n"
        "    mad.wide.u32 %rd11, %r4, 4, %rd4; st.global.f32 [%rd11], %f9;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_cce_dhidden(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_cce_dhidden", 112u, 64u);
    ops_sb_puts(&s,
        "    .reg .pred %p<6>;\n    .reg .b16 %h<2>;\n"
        "    .reg .s32 %rs0;\n"
        "    .reg .u32 %r<20>;\n    .reg .u64 %rd<14>;\n    .reg .f32 %f<14>;\n"
        "    ld.param.u64 %rd0,  [ka+0];\n"   /* hidden */
        "    ld.param.u64 %rd1,  [ka+8];\n"   /* lm_head */
        "    ld.param.u64 %rd2,  [ka+16];\n"  /* targets */
        "    ld.param.u64 %rd3,  [ka+24];\n"  /* tok_w */
        "    ld.param.u64 %rd10, [ka+32];\n"  /* tea_ids */
        "    ld.param.u64 %rd11, [ka+40];\n"  /* tea_probs */
        "    ld.param.u64 %rd4,  [ka+56];\n"  /* out_lse */
        "    ld.param.u64 %rd5,  [ka+64];\n"  /* d_hidden */
        "    ld.param.u32 %r0,   [ka+80];\n"  /* T */
        "    ld.param.u32 %r1,   [ka+84];\n"  /* D */
        "    ld.param.u32 %r2,   [ka+88];\n"  /* V */
        "    ld.param.u32 %r16,  [ka+92];\n"  /* kl_topk */
        "    ld.param.f32 %f10,  [ka+96];\n"  /* kl_weight */
        "    ld.param.f32 %f0,   [ka+100];\n" /* inv_scale */
        "    ld.param.u32 %r3,   [ka+104];\n" /* flags */
        "    mov.u32 %r4, %ctaid.x; mov.u32 %r5, %tid.x;\n"
        "    setp.ge.u32 %p0, %r4, %r0; @%p0 bra $Ldone;\n"
        "    and.b32 %r6, %r3, 1; setp.ne.u32 %p1, %r6, 0;\n"
        "    mad.wide.u32 %rd6, %r4, 4, %rd2; ld.global.s32 %rs0, [%rd6];\n"
        "    mad.wide.u32 %rd6, %r4, 4, %rd4; ld.global.f32 %f1, [%rd6];\n"
        "    mov.f32 %f2, %f0;\n"
        "    and.b32 %r8, %r3, 2; setp.eq.u32 %p2, %r8, 0; @%p2 bra $Lnw;\n"
        "    mad.wide.u32 %rd6, %r4, 4, %rd3; ld.global.f32 %f2, [%rd6];\n" /* w_t = tok_w[t] */
        "$Lnw:\n"
        "    setp.lt.s32 %p4, %rs0, 0; setp.eq.f32 %p5, %f2, 0F00000000; or.pred %p4, %p4, %p5;\n"
        "    @!%p4 bra $Lact;\n"
        "    mov.u32 %r9, %r5;\n"
        "$Lz:\n"
        "    setp.ge.u32 %p0, %r9, %r1; @%p0 bra $Ldone;\n"
        "    mad.lo.u32 %r12, %r4, %r1, %r9; mad.wide.u32 %rd9, %r12, 4, %rd5; st.global.f32 [%rd9], 0F00000000;\n"
        "    add.u32 %r9, %r9, 64; bra $Lz;\n"
        "$Lact:\n"
        "    mov.b32 %r7, %rs0;\n"
        "    mov.f32 %f11, 0F3f800000; setp.ne.u32 %p4, %r16, 0; @%p4 sub.f32 %f11, %f11, %f10;\n" /* 1 - kl_w_eff */
        "    mov.u32 %r9, %r5;\n"
        "$Ldl:\n"
        "    setp.ge.u32 %p0, %r9, %r1; @%p0 bra $Ldone;\n"
        "    mov.f32 %f4, 0F00000000; mov.u32 %r10, 0;\n"
        "$Lvl:\n"
        "    setp.ge.u32 %p0, %r10, %r2; @%p0 bra $Lvld;\n"
        "    mov.f32 %f5, 0F00000000; mov.u32 %r11, 0;\n"
        "$Lkl:\n"
        "    setp.ge.u32 %p0, %r11, %r1; @%p0 bra $Lkld;\n"
        "    mad.lo.u32 %r12, %r4, %r1, %r11; mad.lo.u32 %r13, %r10, %r1, %r11;\n"
        "    @%p1 bra $Lbf;\n"
        "    mad.wide.u32 %rd7, %r12, 4, %rd0; ld.global.f32 %f6, [%rd7];\n"
        "    mad.wide.u32 %rd8, %r13, 4, %rd1; ld.global.f32 %f7, [%rd8]; bra $Ldp;\n"
        "$Lbf:\n"
        "    mad.wide.u32 %rd7, %r12, 2, %rd0; ld.global.u16 %h0, [%rd7];\n"
        "    cvt.u32.u16 %r14, %h0; shl.b32 %r14, %r14, 16; mov.b32 %f6, %r14;\n"
        "    mad.wide.u32 %rd8, %r13, 2, %rd1; ld.global.u16 %h1, [%rd8];\n"
        "    cvt.u32.u16 %r15, %h1; shl.b32 %r15, %r15, 16; mov.b32 %f7, %r15;\n"
        "$Ldp:\n    fma.rn.f32 %f5, %f6, %f7, %f5; add.u32 %r11, %r11, 1; bra $Lkl;\n"
        "$Lkld:\n"
        "    sub.f32 %f5, %f5, %f1; mul.f32 %f5, %f5, 0F3fb8aa3b; ex2.approx.f32 %f5, %f5;\n"
        "    setp.eq.u32 %p3, %r10, %r7; @%p3 sub.f32 %f5, %f5, %f11;\n"
        "    mul.f32 %f5, %f5, %f2;\n"
        "    mad.lo.u32 %r13, %r10, %r1, %r9;\n"
        "    @%p1 bra $Lwbf;\n"
        "    mad.wide.u32 %rd8, %r13, 4, %rd1; ld.global.f32 %f8, [%rd8]; bra $Lwd;\n"
        "$Lwbf:\n"
        "    mad.wide.u32 %rd8, %r13, 2, %rd1; ld.global.u16 %h1, [%rd8];\n"
        "    cvt.u32.u16 %r15, %h1; shl.b32 %r15, %r15, 16; mov.b32 %f8, %r15;\n"
        "$Lwd:\n    fma.rn.f32 %f4, %f5, %f8, %f4; add.u32 %r10, %r10, 1; bra $Lvl;\n"
        "$Lvld:\n"
        "    setp.eq.u32 %p4, %r16, 0; @%p4 bra $Ldh_st;\n"
        "    mov.u32 %r17, 0;\n"
        "$Lklb:\n"
        "    setp.ge.u32 %p0, %r17, %r16; @%p0 bra $Ldh_st;\n"
        "    mad.lo.u32 %r18, %r4, %r16, %r17;\n"
        "    mad.wide.u32 %rd12, %r18, 4, %rd10; ld.global.u32 %r19, [%rd12];\n"
        "    mad.wide.u32 %rd12, %r18, 4, %rd11; ld.global.f32 %f12, [%rd12];\n"
        "    mul.f32 %f12, %f12, %f10; mul.f32 %f12, %f12, %f2; neg.f32 %f12, %f12;\n"
        "    mad.lo.u32 %r13, %r19, %r1, %r9;\n"
        "    @%p1 bra $Lkwbf;\n"
        "    mad.wide.u32 %rd8, %r13, 4, %rd1; ld.global.f32 %f8, [%rd8]; bra $Lkwd;\n"
        "$Lkwbf:\n"
        "    mad.wide.u32 %rd8, %r13, 2, %rd1; ld.global.u16 %h1, [%rd8];\n"
        "    cvt.u32.u16 %r15, %h1; shl.b32 %r15, %r15, 16; mov.b32 %f8, %r15;\n"
        "$Lkwd:\n    fma.rn.f32 %f4, %f12, %f8, %f4; add.u32 %r17, %r17, 1; bra $Lklb;\n"
        "$Ldh_st:\n"
        "    mad.lo.u32 %r12, %r4, %r1, %r9; mad.wide.u32 %rd9, %r12, 4, %rd5; st.global.f32 [%rd9], %f4;\n"
        "    add.u32 %r9, %r9, 64; bra $Ldl;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_cce_dweight(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_cce_dweight", 112u, 64u);
    ops_sb_puts(&s,
        "    .reg .pred %p<7>;\n    .reg .b16 %h<2>;\n"
        "    .reg .s32 %rs0;\n"
        "    .reg .u32 %r<22>;\n    .reg .u64 %rd<14>;\n    .reg .f32 %f<14>;\n"
        "    ld.param.u64 %rd0,  [ka+0];\n"   /* hidden */
        "    ld.param.u64 %rd1,  [ka+8];\n"   /* lm_head */
        "    ld.param.u64 %rd2,  [ka+16];\n"  /* targets */
        "    ld.param.u64 %rd3,  [ka+24];\n"  /* tok_w */
        "    ld.param.u64 %rd10, [ka+32];\n"  /* tea_ids */
        "    ld.param.u64 %rd11, [ka+40];\n"  /* tea_probs */
        "    ld.param.u64 %rd4,  [ka+56];\n"  /* out_lse */
        "    ld.param.u64 %rd5,  [ka+72];\n"  /* d_lm_head */
        "    ld.param.u32 %r0,   [ka+80];\n"  /* T */
        "    ld.param.u32 %r1,   [ka+84];\n"  /* D */
        "    ld.param.u32 %r2,   [ka+88];\n"  /* V */
        "    ld.param.u32 %r16,  [ka+92];\n"  /* kl_topk */
        "    ld.param.f32 %f10,  [ka+96];\n"  /* kl_weight */
        "    ld.param.f32 %f0,   [ka+100];\n" /* inv_scale */
        "    ld.param.u32 %r3,   [ka+104];\n" /* flags */
        "    mov.u32 %r4, %ctaid.x; mov.u32 %r5, %tid.x;\n" /* v = ctaid.x */
        "    setp.ge.u32 %p0, %r4, %r2; @%p0 bra $Ldone;\n"
        "    and.b32 %r6, %r3, 1; setp.ne.u32 %p1, %r6, 0;\n"
        "    and.b32 %r7, %r3, 2; setp.ne.u32 %p2, %r7, 0;\n"
        "    mov.f32 %f11, 0F3f800000; setp.ne.u32 %p5, %r16, 0; @%p5 sub.f32 %f11, %f11, %f10;\n"
        "    mov.u32 %r8, %r5;\n"
        "$Ldl:\n"
        "    setp.ge.u32 %p0, %r8, %r1; @%p0 bra $Ldone;\n"
        "    mov.f32 %f1, 0F00000000; mov.u32 %r9, 0;\n" /* t */
        "$Ltl:\n"
        "    setp.ge.u32 %p0, %r9, %r0; @%p0 bra $Ltld;\n"
        "    mad.wide.u32 %rd8, %r9, 4, %rd2; ld.global.s32 %rs0, [%rd8];\n"
        "    setp.lt.s32 %p6, %rs0, 0; @%p6 bra $Ltn;\n"
        "    mov.f32 %f6, %f0;\n"
        "    @%p2 mad.wide.u32 %rd8, %r9, 4, %rd3; @%p2 ld.global.f32 %f6, [%rd8];\n"
        "    setp.eq.f32 %p6, %f6, 0F00000000; @%p6 bra $Ltn;\n"
        "    mov.b32 %r15, %rs0;\n"
        "    mov.f32 %f2, 0F00000000; mov.u32 %r10, 0;\n"
        "$Lkl:\n"
        "    setp.ge.u32 %p0, %r10, %r1; @%p0 bra $Lkld;\n"
        "    mad.lo.u32 %r11, %r9, %r1, %r10; mad.lo.u32 %r12, %r4, %r1, %r10;\n"
        "    @%p1 bra $Lbf;\n"
        "    mad.wide.u32 %rd6, %r11, 4, %rd0; ld.global.f32 %f3, [%rd6];\n"
        "    mad.wide.u32 %rd7, %r12, 4, %rd1; ld.global.f32 %f4, [%rd7]; bra $Ldp;\n"
        "$Lbf:\n"
        "    mad.wide.u32 %rd6, %r11, 2, %rd0; ld.global.u16 %h0, [%rd6];\n"
        "    cvt.u32.u16 %r13, %h0; shl.b32 %r13, %r13, 16; mov.b32 %f3, %r13;\n"
        "    mad.wide.u32 %rd7, %r12, 2, %rd1; ld.global.u16 %h1, [%rd7];\n"
        "    cvt.u32.u16 %r14, %h1; shl.b32 %r14, %r14, 16; mov.b32 %f4, %r14;\n"
        "$Ldp:\n    fma.rn.f32 %f2, %f3, %f4, %f2; add.u32 %r10, %r10, 1; bra $Lkl;\n"
        "$Lkld:\n"
        "    mad.wide.u32 %rd8, %r9, 4, %rd4; ld.global.f32 %f5, [%rd8];\n"
        "    sub.f32 %f2, %f2, %f5; mul.f32 %f2, %f2, 0F3fb8aa3b; ex2.approx.f32 %f2, %f2;\n"
        "    setp.eq.u32 %p3, %r4, %r15; @%p3 sub.f32 %f2, %f2, %f11;\n"
        "    @!%p5 bra $Ldw_sc;\n"
        "    mov.u32 %r17, 0;\n"
        "$Lklc:\n"
        "    setp.ge.u32 %p0, %r17, %r16; @%p0 bra $Ldw_sc;\n"
        "    mad.lo.u32 %r18, %r9, %r16, %r17;\n"
        "    mad.wide.u32 %rd12, %r18, 4, %rd10; ld.global.u32 %r19, [%rd12];\n"
        "    setp.ne.u32 %p6, %r19, %r4; @%p6 bra $Lklcn;\n"
        "    mad.wide.u32 %rd12, %r18, 4, %rd11; ld.global.f32 %f12, [%rd12];\n"
        "    mul.f32 %f12, %f12, %f10; sub.f32 %f2, %f2, %f12;\n"
        "$Lklcn:\n    add.u32 %r17, %r17, 1; bra $Lklc;\n"
        "$Ldw_sc:\n"
        "    mul.f32 %f2, %f2, %f6;\n"
        "    mad.lo.u32 %r11, %r9, %r1, %r8;\n"
        "    @%p1 bra $Lhbf;\n"
        "    mad.wide.u32 %rd6, %r11, 4, %rd0; ld.global.f32 %f7, [%rd6]; bra $Lhd;\n"
        "$Lhbf:\n"
        "    mad.wide.u32 %rd6, %r11, 2, %rd0; ld.global.u16 %h0, [%rd6];\n"
        "    cvt.u32.u16 %r13, %h0; shl.b32 %r13, %r13, 16; mov.b32 %f7, %r13;\n"
        "$Lhd:\n    fma.rn.f32 %f1, %f2, %f7, %f1;\n"
        "$Ltn:\n    add.u32 %r9, %r9, 1; bra $Ltl;\n"
        "$Ltld:\n"
        "    mad.lo.u32 %r12, %r4, %r1, %r8; mad.wide.u32 %rd9, %r12, 4, %rd5;\n"
        "    and.b32 %r20, %r3, 4; setp.ne.u32 %p4, %r20, 0; @%p4 bra $Lzw;\n"
        "    ld.global.f32 %f8, [%rd9]; add.f32 %f1, %f1, %f8;\n"
        "$Lzw:\n    st.global.f32 [%rd9], %f1; add.u32 %r8, %r8, 64; bra $Ldl;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_ce_bf16_fb(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_ce_bf16_fb", 64u, 64u);
    ops_sb_puts(&s,
        "    .shared .align 4 .b8 _red[8];\n"
        "    .reg .pred %p<5>, %p_rt0;\n    .reg .b16 %h<2>;\n"
        "    .reg .u32 %r<12>, %r_rt<3>;\n    .reg .u64 %rd<9>;\n    .reg .f32 %f<10>, %f_rt0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* logits (BF16) */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* targets */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* tok_w */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* out_loss */
        "    ld.param.u64 %rd4, [ka+32];\n"  /* d_logits (BF16) */
        "    ld.param.u32 %r0,  [ka+40];\n"  /* T */
        "    ld.param.u32 %r1,  [ka+44];\n"  /* V */
        "    ld.param.f32 %f0,  [ka+48];\n"  /* inv_scale */
        "    ld.param.u32 %r2,  [ka+52];\n"  /* has_tok_w */
        "    mov.u32 %r3, %ctaid.x; mov.u32 %r4, %tid.x;\n"
        "    setp.ge.u32 %p0, %r3, %r0; @%p0 bra $Ldone;\n"
        "    mad.wide.u32 %rd5, %r3, 4, %rd1; ld.global.u32 %r5, [%rd5];\n" /* target */
        "    mov.f32 %f1, 0Fff7fffff; mov.u32 %r6, %r4;\n"
        "$Lm:\n"
        "    setp.ge.u32 %p0, %r6, %r1; @%p0 bra $Lmd;\n"
        "    mad.lo.u32 %r7, %r3, %r1, %r6; mad.wide.u32 %rd6, %r7, 2, %rd0;\n"
        "    ld.global.u16 %h0, [%rd6]; cvt.u32.u16 %r8, %h0; shl.b32 %r8, %r8, 16; mov.b32 %f2, %r8;\n"
        "    max.f32 %f1, %f1, %f2; add.u32 %r6, %r6, 64; bra $Lm;\n"
        "$Lmd:\n");
    ops_nv_emit_wg64_max_f32(&s, "%f1", "cem");
    ops_sb_puts(&s,
        "    mov.f32 %f3, 0F00000000; mov.f32 %f4, 0F00000000; mov.u32 %r6, %r4;\n"
        "$Ls:\n"
        "    setp.ge.u32 %p0, %r6, %r1; @%p0 bra $Lsd;\n"
        "    mad.lo.u32 %r7, %r3, %r1, %r6; mad.wide.u32 %rd6, %r7, 2, %rd0;\n"
        "    ld.global.u16 %h0, [%rd6]; cvt.u32.u16 %r8, %h0; shl.b32 %r8, %r8, 16; mov.b32 %f2, %r8;\n"
        "    setp.eq.u32 %p1, %r6, %r5; @%p1 mov.f32 %f4, %f2;\n"
        "    sub.f32 %f5, %f2, %f1; mul.f32 %f5, %f5, 0F3fb8aa3b; ex2.approx.f32 %f5, %f5;\n"
        "    add.f32 %f3, %f3, %f5; add.u32 %r6, %r6, 64; bra $Ls;\n"
        "$Lsd:\n");
    ops_nv_emit_wg64_sum_f32(&s, "%f3", "ces");
    ops_nv_emit_wg64_sum_f32(&s, "%f4", "cet");
    ops_sb_puts(&s,
        "    lg2.approx.f32 %f6, %f3; mul.f32 %f6, %f6, 0F3f317218; add.f32 %f6, %f6, %f1;\n" /* lse */
        "    mov.f32 %f7, %f0;\n"
        "    setp.eq.u32 %p2, %r2, 0; @%p2 bra $Lnw;\n"
        "    mad.wide.u32 %rd7, %r3, 4, %rd2; ld.global.f32 %f8, [%rd7]; mul.f32 %f7, %f7, %f8;\n"
        "$Lnw:\n"
        "    setp.ne.u32 %p0, %r4, 0; @%p0 bra $Lg;\n"
        "    sub.f32 %f9, %f6, %f4; mul.f32 %f9, %f9, %f7;\n"
        "    mad.wide.u32 %rd7, %r3, 4, %rd3; st.global.f32 [%rd7], %f9;\n"
        "$Lg:\n"
        "    setp.eq.u64 %p3, %rd4, 0; @%p3 bra $Ldone;\n"
        "    mov.u32 %r6, %r4;\n"
        "$Lgl:\n"
        "    setp.ge.u32 %p0, %r6, %r1; @%p0 bra $Ldone;\n"
        "    mad.lo.u32 %r7, %r3, %r1, %r6; mad.wide.u32 %rd6, %r7, 2, %rd0;\n"
        "    ld.global.u16 %h0, [%rd6]; cvt.u32.u16 %r8, %h0; shl.b32 %r8, %r8, 16; mov.b32 %f2, %r8;\n"
        "    sub.f32 %f5, %f2, %f6; mul.f32 %f5, %f5, 0F3fb8aa3b; ex2.approx.f32 %f5, %f5;\n"
        "    setp.eq.u32 %p1, %r6, %r5; @%p1 sub.f32 %f5, %f5, 0F3f800000;\n"
        "    mul.f32 %f5, %f5, %f7; cvt.rn.bf16.f32 %h1, %f5;\n"
        "    mad.wide.u32 %rd8, %r7, 2, %rd4; st.global.u16 [%rd8], %h1;\n"
        "    add.u32 %r6, %r6, 64; bra $Lgl;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_rho1_mask(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_rho1_mask", 40u, 256u);
    ops_sb_puts(&s,
        "    .reg .pred %p<2>;\n    .reg .u32 %r<4>;\n    .reg .u64 %rd<6>;\n    .reg .f32 %f<6>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* loss */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* ref_loss */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* out_w */
        "    ld.param.u32 %r0,  [ka+24];\n"  /* num_tokens */
        "    ld.param.f32 %f0,  [ka+28];\n"  /* threshold */
        "    ld.param.f32 %f1,  [ka+32];\n"  /* kept_scale */
        "    mov.u32 %r1, %ctaid.x; shl.b32 %r1, %r1, 8; mov.u32 %r2, %tid.x; add.u32 %r1, %r1, %r2;\n"
        "    setp.ge.u32 %p0, %r1, %r0; @%p0 bra $Ldone;\n"
        "    mad.wide.u32 %rd3, %r1, 4, %rd0; ld.global.f32 %f2, [%rd3];\n"
        "    mad.wide.u32 %rd4, %r1, 4, %rd1; ld.global.f32 %f3, [%rd4];\n"
        "    sub.f32 %f4, %f2, %f3;\n"
        "    setp.ge.f32 %p1, %f4, %f0;\n"
        "    selp.f32 %f5, %f1, 0F00000000, %p1;\n"
        "    mad.wide.u32 %rd5, %r1, 4, %rd2; st.global.f32 [%rd5], %f5;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

const char *ops_nv_loss_kernel_src(enum kiln_ops_kid kid, char **owned_out) {
    *owned_out = NULL;
    char *s = NULL;
    switch (kid) {
    case OPS_KID_CCE_LSE:     s = gen_nv_cce_lse(); break;
    case OPS_KID_CCE_DHIDDEN: s = gen_nv_cce_dhidden(); break;
    case OPS_KID_CCE_DWEIGHT: s = gen_nv_cce_dweight(); break;
    case OPS_KID_CE_BF16_FB:  s = gen_nv_ce_bf16_fb(); break;
    case OPS_KID_RHO1_MASK:   s = gen_nv_rho1_mask(); break;
    default: return NULL;
    }
    *owned_out = s;
    return s;
}
