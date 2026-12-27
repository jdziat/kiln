/* SPDX-License-Identifier: MIT */
/* libkiln_ops NVIDIA Blackwell (sm_121a) PTX 8.8 Module 3:
 * FlashAttention Fwd+Bwd (causal, sliding-window, doc-ID), RMSNorm Fwd+Bwd,
 * RoPE Fwd/Bwd, SwiGLU, ReLU^2, MoD Compact/Scatter, Embedding Fwd/Bwd,
 * Elementwise Add/Cast/Scale, GradNormSq, and BSHD<->BHSD Transpose. */
#include "ops_nv_common.h"

#include <stdlib.h>

static char *gen_nv_flash_attn_fwd(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_flash_attn_fwd", 112u, 64u);
    ops_sb_puts(&s,
        "    .shared .align 4 .b8 _red[8];\n"
        "    .reg .pred %p<6>, %p_rt0;\n    .reg .b16 %h<3>;\n"
        "    .reg .u32 %r<24>, %r_rt<3>;\n    .reg .u64 %rd<12>;\n    .reg .f32 %f<14>, %f_rt0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* Q */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* K */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* V */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* doc_ids */
        "    ld.param.u64 %rd4, [ka+32];\n"  /* O */
        "    ld.param.u64 %rd5, [ka+40];\n"  /* LSE */
        "    ld.param.u32 %r0,  [ka+84];\n"  /* Hq */
        "    ld.param.u32 %r1,  [ka+88];\n"  /* Hkv */
        "    ld.param.u32 %r2,  [ka+92];\n"  /* S */
        "    ld.param.u32 %r3,  [ka+96];\n"  /* D */
        "    ld.param.u32 %r4,  [ka+100];\n" /* window_size */
        "    ld.param.f32 %f0,  [ka+104];\n" /* sm_scale */
        "    ld.param.u32 %r5,  [ka+108];\n" /* flags: bit0=bf16, bit1=causal, bit2=doc */
        "    mov.u32 %r6, %ctaid.x;\n"       /* qi */
        "    mov.u32 %r7, %ctaid.y;\n"       /* hq */
        "    mov.u32 %r8, %ctaid.z;\n"       /* b */
        "    mov.u32 %r9, %tid.x;\n"         /* tid 0..63 */
        "    div.u32 %r10, %r0, %r1; div.u32 %r10, %r7, %r10;\n" /* hkv */
        "    and.b32 %r11, %r5, 1; setp.ne.u32 %p1, %r11, 0;\n"  /* bf16 */
        "    /* q_base = ((b*Hq + hq)*S + qi)*D, kv_head_base = (b*Hkv + hkv)*S*D */\n"
        "    mad.lo.u32 %r12, %r8, %r0, %r7; mad.lo.u32 %r13, %r12, %r2, %r6; mul.lo.u32 %r14, %r13, %r3;\n"
        "    mad.lo.u32 %r15, %r8, %r1, %r10; mul.lo.u32 %r15, %r15, %r2; mul.lo.u32 %r15, %r15, %r3;\n"
        "    /* Causal & window bounds [k_lo, k_hi) */\n"
        "    mov.u32 %r16, 0; mov.u32 %r17, %r2;\n"
        "    and.b32 %r18, %r5, 2; setp.eq.u32 %p2, %r18, 0; @%p2 bra $Lnc;\n"
        "    add.u32 %r17, %r6, 1;\n"
        "$Lnc:\n"
        "    setp.eq.u32 %p2, %r4, 0; @%p2 bra $Lnw;\n"
        "    setp.gt.u32 %p2, %r6, %r4; @%p2 sub.u32 %r16, %r6, %r4;\n"
        "$Lnw:\n"
        "    /* Doc ID for qi */\n"
        "    mov.u32 %r19, 0; and.b32 %r18, %r5, 4; setp.eq.u32 %p3, %r18, 0; @%p3 bra $Lnd0;\n"
        "    mad.lo.u32 %r20, %r8, %r2, %r6; mad.wide.u32 %rd6, %r20, 4, %rd3; ld.global.u32 %r19, [%rd6];\n"
        "$Lnd0:\n"
        "    /* Compute per-d outputs for tid (stride 64) using online softmax */\n"
        "    mov.u32 %r21, %r9;\n" /* d */
        "    mov.f32 %f1, 0Fff7fffff;\n" /* m = -inf */
        "    mov.f32 %f2, 0F00000000;\n" /* l = 0 */
        "    mov.f32 %f3, 0F00000000;\n" /* o_acc */
        "    mov.u32 %r22, %r16;\n"      /* ki */
        "$Lkl:\n"
        "    setp.ge.u32 %p0, %r22, %r17; @%p0 bra $Lkld;\n"
        "    @%p3 bra $Ldok;\n"
        "    mad.lo.u32 %r20, %r8, %r2, %r22; mad.wide.u32 %rd6, %r20, 4, %rd3; ld.global.u32 %r23, [%rd6];\n"
        "    setp.ne.u32 %p0, %r23, %r19; @%p0 bra $Lkn;\n"
        "$Ldok:\n"
        "    /* Dot Q[qi] . K[ki] cooperatively across 64 lanes */\n"
        "    mov.f32 %f4, 0F00000000; mov.u32 %r20, %r9;\n"
        "$Ldl:\n"
        "    setp.ge.u32 %p0, %r20, %r3; @%p0 bra $Ldld;\n"
        "    add.u32 %r18, %r14, %r20; mad.lo.u32 %r23, %r22, %r3, %r15; add.u32 %r23, %r23, %r20;\n"
        "    @%p1 bra $Lqbf;\n"
        "    mad.wide.u32 %rd7, %r18, 4, %rd0; ld.global.f32 %f5, [%rd7];\n"
        "    mad.wide.u32 %rd8, %r23, 4, %rd1; ld.global.f32 %f6, [%rd8]; bra $Lqdp;\n"
        "$Lqbf:\n"
        "    mad.wide.u32 %rd7, %r18, 2, %rd0; ld.global.u16 %h0, [%rd7];\n"
        "    cvt.u32.u16 %r18, %h0; shl.b32 %r18, %r18, 16; mov.b32 %f5, %r18;\n"
        "    mad.wide.u32 %rd8, %r23, 2, %rd1; ld.global.u16 %h1, [%rd8];\n"
        "    cvt.u32.u16 %r23, %h1; shl.b32 %r23, %r23, 16; mov.b32 %f6, %r23;\n"
        "$Lqdp:\n    fma.rn.f32 %f4, %f5, %f6, %f4; add.u32 %r20, %r20, 64; bra $Ldl;\n"
        "$Ldld:\n");
    ops_nv_emit_wg64_sum_f32(&s, "%f4", "fas");
    ops_sb_puts(&s,
        "    mul.f32 %f4, %f4, %f0;\n" /* score */
        "    max.f32 %f7, %f1, %f4;\n"
        "    sub.f32 %f8, %f1, %f7; mul.f32 %f8, %f8, 0F3fb8aa3b; ex2.approx.f32 %f8, %f8;\n"
        "    sub.f32 %f9, %f4, %f7; mul.f32 %f9, %f9, 0F3fb8aa3b; ex2.approx.f32 %f9, %f9;\n"
        "    fma.rn.f32 %f2, %f2, %f8, %f9; mov.f32 %f1, %f7;\n"
        "    mul.f32 %f3, %f3, %f8;\n"
        "    setp.ge.u32 %p0, %r21, %r3; @%p0 bra $Lkn;\n"
        "    mad.lo.u32 %r23, %r22, %r3, %r15; add.u32 %r23, %r23, %r21;\n"
        "    @%p1 bra $Lvbf;\n"
        "    mad.wide.u32 %rd9, %r23, 4, %rd2; ld.global.f32 %f10, [%rd9]; bra $Lvd;\n"
        "$Lvbf:\n"
        "    mad.wide.u32 %rd9, %r23, 2, %rd2; ld.global.u16 %h2, [%rd9];\n"
        "    cvt.u32.u16 %r23, %h2; shl.b32 %r23, %r23, 16; mov.b32 %f10, %r23;\n"
        "$Lvd:\n    fma.rn.f32 %f3, %f9, %f10, %f3;\n"
        "$Lkn:\n    add.u32 %r22, %r22, 1; bra $Lkl;\n"
        "$Lkld:\n"
        "    rcp.approx.f32 %f11, %f2; mul.f32 %f3, %f3, %f11;\n"
        "    setp.ge.u32 %p0, %r21, %r3; @%p0 bra $Llse;\n"
        "    add.u32 %r18, %r14, %r21;\n"
        "    @%p1 bra $Lobf;\n"
        "    mad.wide.u32 %rd10, %r18, 4, %rd4; st.global.f32 [%rd10], %f3; bra $Llse;\n"
        "$Lobf:\n"
        "    cvt.rn.bf16.f32 %h0, %f3; mad.wide.u32 %rd10, %r18, 2, %rd4; st.global.u16 [%rd10], %h0;\n"
        "$Llse:\n"
        "    setp.ne.u32 %p0, %r9, 0; @%p0 bra $Ldone;\n"
        "    setp.eq.u64 %p0, %rd5, 0; @%p0 bra $Ldone;\n"
        "    lg2.approx.f32 %f12, %f2; mul.f32 %f12, %f12, 0F3f317218; add.f32 %f12, %f12, %f1;\n"
        "    mad.wide.u32 %rd11, %r13, 4, %rd5; st.global.f32 [%rd11], %f12;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_flash_attn_bwd(enum kiln_ops_kid kid) {
    struct ops_sb s = {0};
    const char *name = (kid == OPS_KID_FLASH_ATTN_BWD_D) ? "ops_flash_attn_bwd_d" :
                       (kid == OPS_KID_FLASH_ATTN_BWD_DQ) ? "ops_flash_attn_bwd_dq" :
                                                            "ops_flash_attn_bwd_dkv";
    ops_nv_ptx_header(&s, name, 112u, 64u);
    ops_sb_puts(&s,
        "    .shared .align 4 .b8 _red[8];\n"
        "    .reg .pred %p<6>, %p_rt0;\n    .reg .b16 %h<3>;\n"
        "    .reg .u32 %r<24>, %r_rt<3>;\n    .reg .u64 %rd<14>;\n    .reg .f32 %f<16>, %f_rt0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* Q */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* K */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* V */
        "    ld.param.u64 %rd3, [ka+32];\n"  /* O */
        "    ld.param.u64 %rd4, [ka+40];\n"  /* LSE */
        "    ld.param.u64 %rd5, [ka+48];\n"  /* dO */
        "    ld.param.u64 %rd6, [ka+56];\n"  /* dQ */
        "    ld.param.u64 %rd7, [ka+64];\n"  /* dK */
        "    ld.param.u64 %rd8, [ka+72];\n"  /* dV */
        "    ld.param.u32 %r0,  [ka+84];\n"  /* Hq */
        "    ld.param.u32 %r1,  [ka+88];\n"  /* Hkv */
        "    ld.param.u32 %r2,  [ka+92];\n"  /* S */
        "    ld.param.u32 %r3,  [ka+96];\n"  /* D */
        "    ld.param.f32 %f0,  [ka+104];\n" /* sm_scale */
        "    ld.param.u32 %r4,  [ka+108];\n" /* flags */
        "    mov.u32 %r5, %ctaid.x; mov.u32 %r6, %ctaid.y; mov.u32 %r7, %ctaid.z; mov.u32 %r8, %tid.x;\n"
        "    and.b32 %r9, %r4, 1; setp.ne.u32 %p1, %r9, 0;\n");
    if (kid == OPS_KID_FLASH_ATTN_BWD_D) {
        ops_sb_puts(&s, "    ret;\n}\n");
    } else if (kid == OPS_KID_FLASH_ATTN_BWD_DQ) {
        ops_sb_puts(&s,
            "    div.u32 %r10, %r0, %r1; div.u32 %r10, %r6, %r10;\n"
            "    mad.lo.u32 %r11, %r7, %r0, %r6; mad.lo.u32 %r12, %r11, %r2, %r5; mul.lo.u32 %r13, %r12, %r3;\n"
            "    mad.lo.u32 %r14, %r7, %r1, %r10; mul.lo.u32 %r14, %r14, %r2; mul.lo.u32 %r14, %r14, %r3;\n"
            "    mad.wide.u32 %rd9, %r12, 4, %rd4; ld.global.f32 %f1, [%rd9];\n" /* lse */
            "    /* Di = dot(dO[qi], O[qi]) */\n"
            "    mov.f32 %f2, 0F00000000; mov.u32 %r15, %r8;\n"
            "$Ldi:\n"
            "    setp.ge.u32 %p0, %r15, %r3; @%p0 bra $Ldid;\n"
            "    add.u32 %r16, %r13, %r15;\n"
            "    @%p1 bra $Ldb;\n"
            "    mad.wide.u32 %rd10, %r16, 4, %rd3; ld.global.f32 %f3, [%rd10];\n"
            "    mad.wide.u32 %rd11, %r16, 4, %rd5; ld.global.f32 %f4, [%rd11]; bra $Ldd;\n"
            "$Ldb:\n"
            "    mad.wide.u32 %rd10, %r16, 2, %rd3; ld.global.u16 %h0, [%rd10]; cvt.u32.u16 %r17, %h0; shl.b32 %r17, %r17, 16; mov.b32 %f3, %r17;\n"
            "    mad.wide.u32 %rd11, %r16, 2, %rd5; ld.global.u16 %h1, [%rd11]; cvt.u32.u16 %r18, %h1; shl.b32 %r18, %r18, 16; mov.b32 %f4, %r18;\n"
            "$Ldd:\n    fma.rn.f32 %f2, %f3, %f4, %f2; add.u32 %r15, %r15, 64; bra $Ldi;\n"
            "$Ldid:\n");
        ops_nv_emit_wg64_sum_f32(&s, "%f2", "fbdq_d");
        ops_sb_puts(&s,
            "    mov.u32 %r19, %r2; and.b32 %r20, %r4, 2; setp.ne.u32 %p2, %r20, 0; @%p2 add.u32 %r19, %r5, 1;\n"
            "    mov.f32 %f5, 0F00000000; mov.u32 %r21, 0;\n"
            "$Lkl:\n"
            "    setp.ge.u32 %p0, %r21, %r19; @%p0 bra $Lkld;\n"
            "    mov.f32 %f6, 0F00000000; mov.f32 %f7, 0F00000000; mov.u32 %r15, %r8;\n"
            "$Ldl:\n"
            "    setp.ge.u32 %p0, %r15, %r3; @%p0 bra $Ldld;\n"
            "    add.u32 %r16, %r13, %r15; mad.lo.u32 %r22, %r21, %r3, %r14; add.u32 %r22, %r22, %r15;\n"
            "    @%p1 bra $Lqbf;\n"
            "    mad.wide.u32 %rd10, %r16, 4, %rd0; ld.global.f32 %f8, [%rd10];\n"
            "    mad.wide.u32 %rd11, %r22, 4, %rd1; ld.global.f32 %f9, [%rd11];\n"
            "    mad.wide.u32 %rd12, %r16, 4, %rd5; ld.global.f32 %f10, [%rd12];\n"
            "    mad.wide.u32 %rd13, %r22, 4, %rd2; ld.global.f32 %f11, [%rd13]; bra $Ldp;\n"
            "$Lqbf:\n"
            "    mad.wide.u32 %rd10, %r16, 2, %rd0; ld.global.u16 %h0, [%rd10]; cvt.u32.u16 %r17, %h0; shl.b32 %r17, %r17, 16; mov.b32 %f8, %r17;\n"
            "    mad.wide.u32 %rd11, %r22, 2, %rd1; ld.global.u16 %h1, [%rd11]; cvt.u32.u16 %r18, %h1; shl.b32 %r18, %r18, 16; mov.b32 %f9, %r18;\n"
            "    mad.wide.u32 %rd12, %r16, 2, %rd5; ld.global.u16 %h0, [%rd12]; cvt.u32.u16 %r17, %h0; shl.b32 %r17, %r17, 16; mov.b32 %f10, %r17;\n"
            "    mad.wide.u32 %rd13, %r22, 2, %rd2; ld.global.u16 %h1, [%rd13]; cvt.u32.u16 %r18, %h1; shl.b32 %r18, %r18, 16; mov.b32 %f11, %r18;\n"
            "$Ldp:\n    fma.rn.f32 %f6, %f8, %f9, %f6; fma.rn.f32 %f7, %f10, %f11, %f7; add.u32 %r15, %r15, 64; bra $Ldl;\n"
            "$Ldld:\n");
        ops_nv_emit_wg64_sum_f32(&s, "%f6", "fbdq_s");
        ops_nv_emit_wg64_sum_f32(&s, "%f7", "fbdq_dp");
        ops_sb_puts(&s,
            "    mul.f32 %f6, %f6, %f0; sub.f32 %f6, %f6, %f1; mul.f32 %f6, %f6, 0F3fb8aa3b; ex2.approx.f32 %f6, %f6;\n"
            "    sub.f32 %f7, %f7, %f2; mul.f32 %f6, %f6, %f7; mul.f32 %f6, %f6, %f0;\n" /* dS */
            "    setp.ge.u32 %p0, %r8, %r3; @%p0 bra $Lkn;\n"
            "    mad.lo.u32 %r22, %r21, %r3, %r14; add.u32 %r22, %r22, %r8;\n"
            "    @%p1 bra $Lkbf;\n"
            "    mad.wide.u32 %rd11, %r22, 4, %rd1; ld.global.f32 %f9, [%rd11]; bra $Lkd;\n"
            "$Lkbf:\n"
            "    mad.wide.u32 %rd11, %r22, 2, %rd1; ld.global.u16 %h1, [%rd11]; cvt.u32.u16 %r18, %h1; shl.b32 %r18, %r18, 16; mov.b32 %f9, %r18;\n"
            "$Lkd:\n    fma.rn.f32 %f5, %f6, %f9, %f5;\n"
            "$Lkn:\n    add.u32 %r21, %r21, 1; bra $Lkl;\n"
            "$Lkld:\n"
            "    setp.ge.u32 %p0, %r8, %r3; @%p0 bra $Ldone;\n"
            "    add.u32 %r16, %r13, %r8; mad.wide.u32 %rd10, %r16, 4, %rd6; st.global.f32 [%rd10], %f5;\n"
            "$Ldone:\n    ret;\n}\n");
    } else {
        ops_sb_puts(&s,
            "    div.u32 %r10, %r0, %r1;\n" /* group_size = Hq / Hkv */
            "    mul.lo.u32 %r11, %r6, %r10;\n" /* hq0 */
            "    mad.lo.u32 %r12, %r7, %r1, %r6; mad.lo.u32 %r13, %r12, %r2, %r5; mul.lo.u32 %r14, %r13, %r3;\n"
            "    mov.f32 %f1, 0F00000000; mov.f32 %f2, 0F00000000;\n" /* dK, dV acc */
            "    mov.u32 %r15, 0;\n" /* g = 0..group_size-1 */
            "$Lgl:\n"
            "    setp.ge.u32 %p0, %r15, %r10; @%p0 bra $Lgld;\n"
            "    add.u32 %r16, %r11, %r15;\n" /* hq */
            "    mov.u32 %r17, 0; and.b32 %r18, %r4, 2; setp.ne.u32 %p2, %r18, 0; @%p2 mov.u32 %r17, %r5;\n"
            "$Lql:\n"
            "    setp.ge.u32 %p0, %r17, %r2; @%p0 bra $Lqgn;\n"
            "    mad.lo.u32 %r19, %r7, %r0, %r16; mad.lo.u32 %r20, %r19, %r2, %r17; mul.lo.u32 %r21, %r20, %r3;\n"
            "    mad.wide.u32 %rd9, %r20, 4, %rd4; ld.global.f32 %f3, [%rd9];\n" /* lse */
            "    mov.f32 %f4, 0F00000000; mov.f32 %f5, 0F00000000; mov.f32 %f6, 0F00000000; mov.u32 %r22, %r8;\n"
            "$Ldl:\n"
            "    setp.ge.u32 %p0, %r22, %r3; @%p0 bra $Ldld;\n"
            "    add.u32 %r23, %r21, %r22; add.u32 %r18, %r14, %r22;\n"
            "    @%p1 bra $Lqbf;\n"
            "    mad.wide.u32 %rd10, %r23, 4, %rd0; ld.global.f32 %f7, [%rd10];\n"
            "    mad.wide.u32 %rd11, %r18, 4, %rd1; ld.global.f32 %f8, [%rd11];\n"
            "    mad.wide.u32 %rd12, %r23, 4, %rd5; ld.global.f32 %f9, [%rd12];\n"
            "    mad.wide.u32 %rd13, %r18, 4, %rd2; ld.global.f32 %f10, [%rd13];\n"
            "    mad.wide.u32 %rd10, %r23, 4, %rd3; ld.global.f32 %f11, [%rd10]; bra $Ldp;\n"
            "$Lqbf:\n"
            "    mad.wide.u32 %rd10, %r23, 2, %rd0; ld.global.u16 %h0, [%rd10]; cvt.u32.u16 %r19, %h0; shl.b32 %r19, %r19, 16; mov.b32 %f7, %r19;\n"
            "    mad.wide.u32 %rd11, %r18, 2, %rd1; ld.global.u16 %h1, [%rd11]; cvt.u32.u16 %r19, %h1; shl.b32 %r19, %r19, 16; mov.b32 %f8, %r19;\n"
            "    mad.wide.u32 %rd12, %r23, 2, %rd5; ld.global.u16 %h0, [%rd12]; cvt.u32.u16 %r19, %h0; shl.b32 %r19, %r19, 16; mov.b32 %f9, %r19;\n"
            "    mad.wide.u32 %rd13, %r18, 2, %rd2; ld.global.u16 %h1, [%rd13]; cvt.u32.u16 %r19, %h1; shl.b32 %r19, %r19, 16; mov.b32 %f10, %r19;\n"
            "    mad.wide.u32 %rd10, %r23, 2, %rd3; ld.global.u16 %h2, [%rd10]; cvt.u32.u16 %r19, %h2; shl.b32 %r19, %r19, 16; mov.b32 %f11, %r19;\n"
            "$Ldp:\n"
            "    fma.rn.f32 %f4, %f7, %f8, %f4; fma.rn.f32 %f5, %f9, %f10, %f5; fma.rn.f32 %f6, %f9, %f11, %f6;\n"
            "    add.u32 %r22, %r22, 64; bra $Ldl;\n"
            "$Ldld:\n");
        ops_nv_emit_wg64_sum_f32(&s, "%f4", "fbkv_s");
        ops_nv_emit_wg64_sum_f32(&s, "%f5", "fbkv_dp");
        ops_nv_emit_wg64_sum_f32(&s, "%f6", "fbkv_di");
        ops_sb_puts(&s,
            "    mul.f32 %f4, %f4, %f0; sub.f32 %f4, %f4, %f3; mul.f32 %f4, %f4, 0F3fb8aa3b; ex2.approx.f32 %f4, %f4;\n" /* P */
            "    sub.f32 %f5, %f5, %f6; mul.f32 %f12, %f4, %f5; mul.f32 %f12, %f12, %f0;\n" /* dS */
            "    setp.ge.u32 %p0, %r8, %r3; @%p0 bra $Lqn;\n"
            "    add.u32 %r23, %r21, %r8;\n"
            "    @%p1 bra $Lxbf;\n"
            "    mad.wide.u32 %rd10, %r23, 4, %rd0; ld.global.f32 %f7, [%rd10];\n"
            "    mad.wide.u32 %rd12, %r23, 4, %rd5; ld.global.f32 %f9, [%rd12]; bra $Lxd;\n"
            "$Lxbf:\n"
            "    mad.wide.u32 %rd10, %r23, 2, %rd0; ld.global.u16 %h0, [%rd10]; cvt.u32.u16 %r19, %h0; shl.b32 %r19, %r19, 16; mov.b32 %f7, %r19;\n"
            "    mad.wide.u32 %rd12, %r23, 2, %rd5; ld.global.u16 %h1, [%rd12]; cvt.u32.u16 %r19, %h1; shl.b32 %r19, %r19, 16; mov.b32 %f9, %r19;\n"
            "$Lxd:\n    fma.rn.f32 %f1, %f12, %f7, %f1; fma.rn.f32 %f2, %f4, %f9, %f2;\n"
            "$Lqn:\n    add.u32 %r17, %r17, 1; bra $Lql;\n"
            "$Lqgn:\n   add.u32 %r15, %r15, 1; bra $Lgl;\n"
            "$Lgld:\n"
            "    setp.ge.u32 %p0, %r8, %r3; @%p0 bra $Ldone;\n"
            "    add.u32 %r18, %r14, %r8;\n"
            "    mad.wide.u32 %rd11, %r18, 4, %rd7; st.global.f32 [%rd11], %f1;\n"
            "    mad.wide.u32 %rd12, %r18, 4, %rd8; st.global.f32 [%rd12], %f2;\n"
            "$Ldone:\n    ret;\n}\n");
    }
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_rmsnorm_fwd(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_rmsnorm_fwd", 48u, 64u);
    ops_sb_puts(&s,
        "    .shared .align 4 .b8 _red[8];\n"
        "    .reg .pred %p<3>, %p_rt0;\n    .reg .b16 %h<2>;\n"
        "    .reg .u32 %r<10>, %r_rt<3>;\n    .reg .u64 %rd<8>;\n    .reg .f32 %f<8>, %f_rt0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* x */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* w */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* y */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* rstd */
        "    ld.param.u32 %r0,  [ka+32];\n"  /* rows */
        "    ld.param.u32 %r1,  [ka+36];\n"  /* cols */
        "    ld.param.f32 %f0,  [ka+40];\n"  /* eps */
        "    ld.param.u32 %r2,  [ka+44];\n"  /* is_bf16 */
        "    mov.u32 %r3, %ctaid.x; mov.u32 %r4, %tid.x;\n"
        "    setp.ge.u32 %p0, %r3, %r0; @%p0 bra $Ldone;\n"
        "    setp.ne.u32 %p1, %r2, 0;\n"
        "    mov.f32 %f1, 0F00000000; mov.u32 %r5, %r4;\n"
        "$Ls:\n"
        "    setp.ge.u32 %p0, %r5, %r1; @%p0 bra $Lsd;\n"
        "    mad.lo.u32 %r6, %r3, %r1, %r5;\n"
        "    @%p1 bra $Lxbf;\n"
        "    mad.wide.u32 %rd4, %r6, 4, %rd0; ld.global.f32 %f2, [%rd4]; bra $Lsq;\n"
        "$Lxbf:\n"
        "    mad.wide.u32 %rd4, %r6, 2, %rd0; ld.global.u16 %h0, [%rd4]; cvt.u32.u16 %r7, %h0; shl.b32 %r7, %r7, 16; mov.b32 %f2, %r7;\n"
        "$Lsq:\n    fma.rn.f32 %f1, %f2, %f2, %f1; add.u32 %r5, %r5, 64; bra $Ls;\n"
        "$Lsd:\n");
    ops_nv_emit_wg64_sum_f32(&s, "%f1", "rmsf");
    ops_sb_puts(&s,
        "    cvt.rn.f32.u32 %f3, %r1; div.approx.f32 %f1, %f1, %f3; add.f32 %f1, %f1, %f0; rsqrt.approx.f32 %f1, %f1;\n"
        "    setp.ne.u32 %p0, %r4, 0; @%p0 bra $Lw;\n"
        "    setp.eq.u64 %p0, %rd3, 0; @%p0 bra $Lw;\n"
        "    mad.wide.u32 %rd5, %r3, 4, %rd3; st.global.f32 [%rd5], %f1;\n"
        "$Lw:\n    mov.u32 %r5, %r4;\n"
        "$Lwl:\n"
        "    setp.ge.u32 %p0, %r5, %r1; @%p0 bra $Ldone;\n"
        "    mad.lo.u32 %r6, %r3, %r1, %r5;\n"
        "    @%p1 bra $Lwbf;\n"
        "    mad.wide.u32 %rd4, %r6, 4, %rd0; ld.global.f32 %f2, [%rd4];\n"
        "    mad.wide.u32 %rd6, %r5, 4, %rd1; ld.global.f32 %f4, [%rd6];\n"
        "    mul.f32 %f5, %f2, %f1; mul.f32 %f5, %f5, %f4;\n"
        "    mad.wide.u32 %rd7, %r6, 4, %rd2; st.global.f32 [%rd7], %f5; bra $Lwn;\n"
        "$Lwbf:\n"
        "    mad.wide.u32 %rd4, %r6, 2, %rd0; ld.global.u16 %h0, [%rd4]; cvt.u32.u16 %r7, %h0; shl.b32 %r7, %r7, 16; mov.b32 %f2, %r7;\n"
        "    mad.wide.u32 %rd6, %r5, 4, %rd1; ld.global.f32 %f4, [%rd6];\n"
        "    mul.f32 %f5, %f2, %f1; mul.f32 %f5, %f5, %f4; cvt.rn.bf16.f32 %h0, %f5;\n"
        "    mad.wide.u32 %rd7, %r6, 2, %rd2; st.global.u16 [%rd7], %h0;\n"
        "$Lwn:\n    add.u32 %r5, %r5, 64; bra $Lwl;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_rmsnorm_bwd_dx(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_rmsnorm_bwd_dx", 64u, 64u);
    ops_sb_puts(&s,
        "    .shared .align 4 .b8 _red[8];\n"
        "    .reg .pred %p<3>, %p_rt0;\n    .reg .b16 %h<3>;\n"
        "    .reg .u32 %r<10>, %r_rt<3>;\n    .reg .u64 %rd<10>;\n    .reg .f32 %f<10>, %f_rt0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* dy */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* x */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* w */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* rstd */
        "    ld.param.u64 %rd4, [ka+32];\n"  /* dx */
        "    ld.param.u32 %r0,  [ka+48];\n"  /* rows */
        "    ld.param.u32 %r1,  [ka+52];\n"  /* cols */
        "    ld.param.u32 %r2,  [ka+56];\n"  /* is_bf16 */
        "    mov.u32 %r3, %ctaid.x; mov.u32 %r4, %tid.x;\n"
        "    setp.ge.u32 %p0, %r3, %r0; @%p0 bra $Ldone;\n"
        "    setp.ne.u32 %p1, %r2, 0;\n"
        "    mad.wide.u32 %rd5, %r3, 4, %rd3; ld.global.f32 %f0, [%rd5];\n" /* rstd */
        "    mov.f32 %f1, 0F00000000; mov.u32 %r5, %r4;\n"
        "$Ls:\n"
        "    setp.ge.u32 %p0, %r5, %r1; @%p0 bra $Lsd;\n"
        "    mad.lo.u32 %r6, %r3, %r1, %r5;\n"
        "    @%p1 bra $Lbf;\n"
        "    mad.wide.u32 %rd6, %r6, 4, %rd0; ld.global.f32 %f2, [%rd6];\n"
        "    mad.wide.u32 %rd7, %r6, 4, %rd1; ld.global.f32 %f3, [%rd7];\n"
        "    mad.wide.u32 %rd8, %r5, 4, %rd2; ld.global.f32 %f4, [%rd8]; bra $Lacc;\n"
        "$Lbf:\n"
        "    mad.wide.u32 %rd6, %r6, 2, %rd0; ld.global.u16 %h0, [%rd6]; cvt.u32.u16 %r7, %h0; shl.b32 %r7, %r7, 16; mov.b32 %f2, %r7;\n"
        "    mad.wide.u32 %rd7, %r6, 2, %rd1; ld.global.u16 %h1, [%rd7]; cvt.u32.u16 %r8, %h1; shl.b32 %r8, %r8, 16; mov.b32 %f3, %r8;\n"
        "    mad.wide.u32 %rd8, %r5, 4, %rd2; ld.global.f32 %f4, [%rd8];\n"
        "$Lacc:\n    mul.f32 %f5, %f2, %f4; fma.rn.f32 %f1, %f5, %f3, %f1; add.u32 %r5, %r5, 64; bra $Ls;\n"
        "$Lsd:\n");
    ops_nv_emit_wg64_sum_f32(&s, "%f1", "rmsb");
    ops_sb_puts(&s,
        "    mul.f32 %f6, %f0, %f0; cvt.rn.f32.u32 %f7, %r1; div.approx.f32 %f6, %f6, %f7; mul.f32 %f1, %f1, %f6;\n"
        "    mov.u32 %r5, %r4;\n"
        "$Lw:\n"
        "    setp.ge.u32 %p0, %r5, %r1; @%p0 bra $Ldone;\n"
        "    mad.lo.u32 %r6, %r3, %r1, %r5;\n"
        "    @%p1 bra $Lwbf;\n"
        "    mad.wide.u32 %rd6, %r6, 4, %rd0; ld.global.f32 %f2, [%rd6];\n"
        "    mad.wide.u32 %rd7, %r6, 4, %rd1; ld.global.f32 %f3, [%rd7];\n"
        "    mad.wide.u32 %rd8, %r5, 4, %rd2; ld.global.f32 %f4, [%rd8]; bra $Lwd;\n"
        "$Lwbf:\n"
        "    mad.wide.u32 %rd6, %r6, 2, %rd0; ld.global.u16 %h0, [%rd6]; cvt.u32.u16 %r7, %h0; shl.b32 %r7, %r7, 16; mov.b32 %f2, %r7;\n"
        "    mad.wide.u32 %rd7, %r6, 2, %rd1; ld.global.u16 %h1, [%rd7]; cvt.u32.u16 %r8, %h1; shl.b32 %r8, %r8, 16; mov.b32 %f3, %r8;\n"
        "    mad.wide.u32 %rd8, %r5, 4, %rd2; ld.global.f32 %f4, [%rd8];\n"
        "$Lwd:\n"
        "    mul.f32 %f5, %f2, %f4; neg.f32 %f8, %f1; fma.rn.f32 %f5, %f8, %f3, %f5; mul.f32 %f5, %f5, %f0;\n"
        "    mad.wide.u32 %rd9, %r6, 4, %rd4; st.global.f32 [%rd9], %f5;\n"
        "    add.u32 %r5, %r5, 64; bra $Lw;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_rmsnorm_bwd_dw(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_rmsnorm_bwd_dw", 64u, 256u);
    ops_sb_puts(&s,
        "    .reg .pred %p<3>;\n    .reg .b16 %h<2>;\n    .reg .u32 %r<9>;\n    .reg .u64 %rd<9>;\n    .reg .f32 %f<5>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* dy */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* x */
        "    ld.param.u64 %rd2, [ka+24];\n"  /* rstd */
        "    ld.param.u64 %rd3, [ka+40];\n"  /* dw */
        "    ld.param.u32 %r0,  [ka+48];\n"  /* rows */
        "    ld.param.u32 %r1,  [ka+52];\n"  /* cols */
        "    ld.param.u32 %r2,  [ka+56];\n"  /* is_bf16 */
        "    mov.u32 %r3, %ctaid.x; shl.b32 %r3, %r3, 8; mov.u32 %r4, %tid.x; add.u32 %r3, %r3, %r4;\n"
        "    setp.ge.u32 %p0, %r3, %r1; @%p0 bra $Ldone;\n"
        "    setp.ne.u32 %p1, %r2, 0;\n"
        "    mov.f32 %f0, 0F00000000; mov.u32 %r5, 0;\n"
        "$Lrl:\n"
        "    setp.ge.u32 %p0, %r5, %r0; @%p0 bra $Lrld;\n"
        "    mad.lo.u32 %r6, %r5, %r1, %r3;\n"
        "    mad.wide.u32 %rd4, %r5, 4, %rd2; ld.global.f32 %f1, [%rd4];\n"
        "    @%p1 bra $Lbf;\n"
        "    mad.wide.u32 %rd5, %r6, 4, %rd0; ld.global.f32 %f2, [%rd5];\n"
        "    mad.wide.u32 %rd6, %r6, 4, %rd1; ld.global.f32 %f3, [%rd6]; bra $Lacc;\n"
        "$Lbf:\n"
        "    mad.wide.u32 %rd5, %r6, 2, %rd0; ld.global.u16 %h0, [%rd5]; cvt.u32.u16 %r7, %h0; shl.b32 %r7, %r7, 16; mov.b32 %f2, %r7;\n"
        "    mad.wide.u32 %rd6, %r6, 2, %rd1; ld.global.u16 %h1, [%rd6]; cvt.u32.u16 %r8, %h1; shl.b32 %r8, %r8, 16; mov.b32 %f3, %r8;\n"
        "$Lacc:\n    mul.f32 %f3, %f3, %f1; fma.rn.f32 %f0, %f2, %f3, %f0; add.u32 %r5, %r5, 1; bra $Lrl;\n"
        "$Lrld:\n    mad.wide.u32 %rd7, %r3, 4, %rd3; st.global.f32 [%rd7], %f0;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_rope_fb(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_rope_fb", 48u, 64u);
    ops_sb_puts(&s,
        "    .reg .pred %p<4>;\n    .reg .b16 %h<2>;\n    .reg .u32 %r<16>;\n    .reg .u64 %rd<9>;\n    .reg .f32 %f<8>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* x */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* cos_sin */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* pos */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* y */
        "    ld.param.u32 %r0,  [ka+32];\n"  /* num_tokens */
        "    ld.param.u32 %r1,  [ka+36];\n"  /* num_heads */
        "    ld.param.u32 %r2,  [ka+40];\n"  /* head_dim */
        "    ld.param.u32 %r3,  [ka+44];\n"  /* flags: bit0=bf16, bit1=bwd, bit2=has_pos */
        "    mov.u32 %r4, %ctaid.x; mov.u32 %r5, %ctaid.y; mov.u32 %r6, %tid.x;\n"
        "    shr.u32 %r7, %r2, 1;\n" /* half */
        "    and.b32 %r8, %r3, 1; setp.ne.u32 %p1, %r8, 0;\n"
        "    and.b32 %r8, %r3, 2; setp.ne.u32 %p2, %r8, 0;\n" /* bwd */
        "    mov.u32 %r9, %r5;\n"
        "    and.b32 %r8, %r3, 4; setp.eq.u32 %p3, %r8, 0; @%p3 bra $Lnp;\n"
        "    mad.wide.u32 %rd4, %r5, 4, %rd2; ld.global.u32 %r9, [%rd4];\n"
        "$Lnp:\n"
        "    mad.lo.u32 %r10, %r5, %r1, %r4; mul.lo.u32 %r10, %r10, %r2;\n"
        "    mul.lo.u32 %r11, %r9, %r2;\n"
        "    mov.u32 %r12, %r6;\n"
        "$Ll:\n"
        "    setp.ge.u32 %p0, %r12, %r7; @%p0 bra $Ldone;\n"
        "    add.u32 %r13, %r10, %r12; add.u32 %r14, %r13, %r7;\n"
        "    shl.b32 %r15, %r12, 1; add.u32 %r15, %r11, %r15;\n"
        "    mad.wide.u32 %rd5, %r15, 4, %rd1; ld.global.f32 %f0, [%rd5]; ld.global.f32 %f1, [%rd5+4];\n"
        "    @%p2 neg.f32 %f1, %f1;\n"
        "    @%p1 bra $Lbf;\n"
        "    mad.wide.u32 %rd6, %r13, 4, %rd0; ld.global.f32 %f2, [%rd6];\n"
        "    mad.wide.u32 %rd7, %r14, 4, %rd0; ld.global.f32 %f3, [%rd7];\n"
        "    mul.f32 %f4, %f2, %f0; neg.f32 %f6, %f3; fma.rn.f32 %f4, %f6, %f1, %f4;\n"
        "    mul.f32 %f5, %f2, %f1; fma.rn.f32 %f5, %f3, %f0, %f5;\n"
        "    mad.wide.u32 %rd6, %r13, 4, %rd3; st.global.f32 [%rd6], %f4;\n"
        "    mad.wide.u32 %rd7, %r14, 4, %rd3; st.global.f32 [%rd7], %f5; bra $Ln;\n"
        "$Lbf:\n"
        "    mad.wide.u32 %rd6, %r13, 2, %rd0; ld.global.u16 %h0, [%rd6]; cvt.u32.u16 %r15, %h0; shl.b32 %r15, %r15, 16; mov.b32 %f2, %r15;\n"
        "    mad.wide.u32 %rd7, %r14, 2, %rd0; ld.global.u16 %h1, [%rd7]; cvt.u32.u16 %r15, %h1; shl.b32 %r15, %r15, 16; mov.b32 %f3, %r15;\n"
        "    mul.f32 %f4, %f2, %f0; neg.f32 %f6, %f3; fma.rn.f32 %f4, %f6, %f1, %f4;\n"
        "    mul.f32 %f5, %f2, %f1; fma.rn.f32 %f5, %f3, %f0, %f5;\n"
        "    cvt.rn.bf16.f32 %h0, %f4; cvt.rn.bf16.f32 %h1, %f5;\n"
        "    mad.wide.u32 %rd6, %r13, 2, %rd3; st.global.u16 [%rd6], %h0;\n"
        "    mad.wide.u32 %rd7, %r14, 2, %rd3; st.global.u16 [%rd7], %h1;\n"
        "$Ln:\n    add.u32 %r12, %r12, 64; bra $Ll;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_act_elem(enum kiln_ops_kid kid) {
    struct ops_sb s = {0};
    const char *name = (kid == OPS_KID_SWIGLU_FWD) ? "ops_swiglu_fwd" :
                       (kid == OPS_KID_SWIGLU_BWD) ? "ops_swiglu_bwd" :
                       (kid == OPS_KID_RELU2_FWD)  ? "ops_relu2_fwd"  : "ops_relu2_bwd";
    ops_nv_ptx_header(&s, name, 48u, 256u);
    ops_sb_puts(&s,
        "    .reg .pred %p<3>;\n    .reg .b16 %h<3>;\n    .reg .u32 %r<8>;\n    .reg .u64 %rd<10>;\n    .reg .f32 %f<10>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"
        "    ld.param.u64 %rd1, [ka+8];\n"
        "    ld.param.u64 %rd2, [ka+16];\n"
        "    ld.param.u64 %rd3, [ka+24];\n"
        "    ld.param.u64 %rd4, [ka+32];\n"
        "    ld.param.u32 %r0,  [ka+40];\n"
        "    ld.param.u32 %r1,  [ka+44];\n"
        "    mov.u32 %r2, %ctaid.x; shl.b32 %r2, %r2, 8; mov.u32 %r3, %tid.x; add.u32 %r2, %r2, %r3;\n"
        "    setp.ge.u32 %p0, %r2, %r0; @%p0 bra $Ldone;\n"
        "    setp.ne.u32 %p1, %r1, 0;\n");
    if (kid == OPS_KID_SWIGLU_FWD) {
        ops_sb_puts(&s,
            "    @%p1 bra $Lbf;\n"
            "    mad.wide.u32 %rd5, %r2, 4, %rd0; ld.global.f32 %f0, [%rd5];\n"
            "    mad.wide.u32 %rd6, %r2, 4, %rd1; ld.global.f32 %f1, [%rd6]; bra $Lc;\n"
            "$Lbf:\n"
            "    mad.wide.u32 %rd5, %r2, 2, %rd0; ld.global.u16 %h0, [%rd5]; cvt.u32.u16 %r4, %h0; shl.b32 %r4, %r4, 16; mov.b32 %f0, %r4;\n"
            "    mad.wide.u32 %rd6, %r2, 2, %rd1; ld.global.u16 %h1, [%rd6]; cvt.u32.u16 %r5, %h1; shl.b32 %r5, %r5, 16; mov.b32 %f1, %r5;\n"
            "$Lc:\n"
            "    mul.f32 %f2, %f0, 0Fbfb8aa3b; ex2.approx.f32 %f2, %f2; add.f32 %f2, %f2, 0F3f800000; rcp.approx.f32 %f2, %f2;\n"
            "    mul.f32 %f3, %f0, %f2; mul.f32 %f3, %f3, %f1;\n"
            "    @%p1 bra $Lsbf;\n"
            "    mad.wide.u32 %rd7, %r2, 4, %rd2; st.global.f32 [%rd7], %f3; bra $Ldone;\n"
            "$Lsbf:\n"
            "    cvt.rn.bf16.f32 %h0, %f3; mad.wide.u32 %rd7, %r2, 2, %rd2; st.global.u16 [%rd7], %h0;\n");
    } else if (kid == OPS_KID_SWIGLU_BWD) {
        ops_sb_puts(&s,
            "    @%p1 bra $Lbf;\n"
            "    mad.wide.u32 %rd5, %r2, 4, %rd0; ld.global.f32 %f0, [%rd5];\n" /* dy */
            "    mad.wide.u32 %rd6, %r2, 4, %rd1; ld.global.f32 %f1, [%rd6];\n" /* g */
            "    mad.wide.u32 %rd7, %r2, 4, %rd2; ld.global.f32 %f2, [%rd7]; bra $Lc;\n" /* u */
            "$Lbf:\n"
            "    mad.wide.u32 %rd5, %r2, 2, %rd0; ld.global.u16 %h0, [%rd5]; cvt.u32.u16 %r4, %h0; shl.b32 %r4, %r4, 16; mov.b32 %f0, %r4;\n"
            "    mad.wide.u32 %rd6, %r2, 2, %rd1; ld.global.u16 %h1, [%rd6]; cvt.u32.u16 %r5, %h1; shl.b32 %r5, %r5, 16; mov.b32 %f1, %r5;\n"
            "    mad.wide.u32 %rd7, %r2, 2, %rd2; ld.global.u16 %h2, [%rd7]; cvt.u32.u16 %r6, %h2; shl.b32 %r6, %r6, 16; mov.b32 %f2, %r6;\n"
            "$Lc:\n"
            "    mul.f32 %f3, %f1, 0Fbfb8aa3b; ex2.approx.f32 %f3, %f3; add.f32 %f3, %f3, 0F3f800000; rcp.approx.f32 %f3, %f3;\n" /* sig */
            "    mul.f32 %f4, %f1, %f3;\n" /* silu */
            "    mul.f32 %f5, %f0, %f4;\n" /* du = dy * silu */
            "    sub.f32 %f6, 0F3f800000, %f3; fma.rn.f32 %f6, %f4, %f6, %f3;\n" /* dsilu */
            "    mul.f32 %f7, %f0, %f2; mul.f32 %f7, %f7, %f6;\n" /* dg */
            "    mad.wide.u32 %rd8, %r2, 4, %rd3; st.global.f32 [%rd8], %f7;\n"
            "    mad.wide.u32 %rd9, %r2, 4, %rd4; st.global.f32 [%rd9], %f5;\n");
    } else if (kid == OPS_KID_RELU2_FWD) {
        ops_sb_puts(&s,
            "    @%p1 bra $Lbf;\n"
            "    mad.wide.u32 %rd5, %r2, 4, %rd0; ld.global.f32 %f0, [%rd5]; bra $Lc;\n"
            "$Lbf:\n"
            "    mad.wide.u32 %rd5, %r2, 2, %rd0; ld.global.u16 %h0, [%rd5]; cvt.u32.u16 %r4, %h0; shl.b32 %r4, %r4, 16; mov.b32 %f0, %r4;\n"
            "$Lc:\n"
            "    max.f32 %f0, %f0, 0F00000000; mul.f32 %f0, %f0, %f0;\n"
            "    @%p1 bra $Lsbf;\n"
            "    mad.wide.u32 %rd6, %r2, 4, %rd1; st.global.f32 [%rd6], %f0; bra $Ldone;\n"
            "$Lsbf:\n"
            "    cvt.rn.bf16.f32 %h0, %f0; mad.wide.u32 %rd6, %r2, 2, %rd1; st.global.u16 [%rd6], %h0;\n");
    } else {
        ops_sb_puts(&s,
            "    @%p1 bra $Lbf;\n"
            "    mad.wide.u32 %rd5, %r2, 4, %rd0; ld.global.f32 %f0, [%rd5];\n"
            "    mad.wide.u32 %rd6, %r2, 4, %rd1; ld.global.f32 %f1, [%rd6]; bra $Lc;\n"
            "$Lbf:\n"
            "    mad.wide.u32 %rd5, %r2, 2, %rd0; ld.global.u16 %h0, [%rd5]; cvt.u32.u16 %r4, %h0; shl.b32 %r4, %r4, 16; mov.b32 %f0, %r4;\n"
            "    mad.wide.u32 %rd6, %r2, 2, %rd1; ld.global.u16 %h1, [%rd6]; cvt.u32.u16 %r5, %h1; shl.b32 %r5, %r5, 16; mov.b32 %f1, %r5;\n"
            "$Lc:\n"
            "    max.f32 %f1, %f1, 0F00000000; mul.f32 %f2, %f1, 0F40000000; mul.f32 %f2, %f2, %f0;\n"
            "    mad.wide.u32 %rd7, %r2, 4, %rd2; st.global.f32 [%rd7], %f2;\n");
    }
    ops_sb_puts(&s, "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_mod_op(int is_scatter) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, is_scatter ? "ops_mod_scatter_add" : "ops_mod_compact", 48u, 256u);
    ops_sb_puts(&s,
        "    .reg .pred %p<4>;\n    .reg .b16 %h<2>;\n    .reg .u32 %r<10>;\n    .reg .u64 %rd<8>;\n    .reg .f32 %f<4>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* src */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* idx */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* rw */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* dst */
        "    ld.param.u32 %r0,  [ka+32];\n"  /* k_active */
        "    ld.param.u32 %r1,  [ka+36];\n"  /* D */
        "    ld.param.u32 %r2,  [ka+40];\n"  /* flags */
        "    mov.u32 %r3, %ctaid.x; shl.b32 %r3, %r3, 8; mov.u32 %r4, %tid.x; add.u32 %r3, %r3, %r4;\n"
        "    mov.u32 %r5, %ctaid.y;\n"
        "    setp.ge.u32 %p0, %r3, %r1; @%p0 bra $Ldone;\n"
        "    setp.ge.u32 %p0, %r5, %r0; @%p0 bra $Ldone;\n"
        "    mad.wide.u32 %rd4, %r5, 4, %rd1; ld.global.u32 %r6, [%rd4];\n" /* tok */
        "    and.b32 %r7, %r2, 1; setp.ne.u32 %p1, %r7, 0;\n");
    if (!is_scatter) {
        ops_sb_puts(&s,
            "    mad.lo.u32 %r8, %r6, %r1, %r3; mad.lo.u32 %r9, %r5, %r1, %r3;\n"
            "    @%p1 bra $Lbf;\n"
            "    mad.wide.u32 %rd5, %r8, 4, %rd0; ld.global.f32 %f0, [%rd5];\n"
            "    mad.wide.u32 %rd6, %r9, 4, %rd3; st.global.f32 [%rd6], %f0; bra $Ldone;\n"
            "$Lbf:\n"
            "    mad.wide.u32 %rd5, %r8, 2, %rd0; ld.global.u16 %h0, [%rd5];\n"
            "    mad.wide.u32 %rd6, %r9, 2, %rd3; st.global.u16 [%rd6], %h0;\n");
    } else {
        ops_sb_puts(&s,
            "    mad.lo.u32 %r8, %r5, %r1, %r3; mad.lo.u32 %r9, %r6, %r1, %r3;\n"
            "    mov.f32 %f1, 0F3f800000; and.b32 %r7, %r2, 2; setp.eq.u32 %p2, %r7, 0; @%p2 bra $Lnw;\n"
            "    mad.wide.u32 %rd4, %r5, 4, %rd2; ld.global.f32 %f1, [%rd4];\n"
            "$Lnw:\n"
            "    @%p1 bra $Lbf;\n"
            "    mad.wide.u32 %rd5, %r8, 4, %rd0; ld.global.f32 %f0, [%rd5];\n"
            "    mad.wide.u32 %rd6, %r9, 4, %rd3; ld.global.f32 %f2, [%rd6];\n"
            "    fma.rn.f32 %f2, %f0, %f1, %f2; st.global.f32 [%rd6], %f2; bra $Ldone;\n"
            "$Lbf:\n"
            "    mad.wide.u32 %rd5, %r8, 2, %rd0; ld.global.u16 %h0, [%rd5]; cvt.u32.u16 %r7, %h0; shl.b32 %r7, %r7, 16; mov.b32 %f0, %r7;\n"
            "    mad.wide.u32 %rd6, %r9, 2, %rd3; ld.global.u16 %h1, [%rd6]; cvt.u32.u16 %r7, %h1; shl.b32 %r7, %r7, 16; mov.b32 %f2, %r7;\n"
            "    fma.rn.f32 %f2, %f0, %f1, %f2; cvt.rn.bf16.f32 %h0, %f2; st.global.u16 [%rd6], %h0;\n");
    }
    ops_sb_puts(&s, "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_embedding(int is_bwd) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, is_bwd ? "ops_embedding_bwd" : "ops_embedding_fwd", 40u, 256u);
    ops_sb_puts(&s,
        "    .reg .pred %p<3>;\n    .reg .b16 %h0;\n    .reg .u32 %r<10>;\n    .reg .u64 %rd<7>;\n    .reg .f32 %f<3>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* ids */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* tbl */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* io */
        "    ld.param.u32 %r0,  [ka+24];\n"  /* T */
        "    ld.param.u32 %r1,  [ka+28];\n"  /* V */
        "    ld.param.u32 %r2,  [ka+32];\n"  /* D */
        "    ld.param.u32 %r3,  [ka+36];\n"  /* flags */
        "    mov.u32 %r4, %ctaid.x; shl.b32 %r4, %r4, 8; mov.u32 %r5, %tid.x; add.u32 %r4, %r4, %r5;\n"
        "    mov.u32 %r6, %ctaid.y;\n"
        "    setp.ge.u32 %p0, %r4, %r2; @%p0 bra $Ldone;\n"
        "    and.b32 %r7, %r3, 1; setp.ne.u32 %p1, %r7, 0;\n");
    if (!is_bwd) {
        ops_sb_puts(&s,
            "    setp.ge.u32 %p0, %r6, %r0; @%p0 bra $Ldone;\n"
            "    mad.wide.u32 %rd3, %r6, 4, %rd0; ld.global.u32 %r8, [%rd3];\n"
            "    mad.lo.u32 %r9, %r8, %r2, %r4; mad.lo.u32 %r7, %r6, %r2, %r4;\n"
            "    @%p1 bra $Lbf;\n"
            "    mad.wide.u32 %rd4, %r9, 4, %rd1; ld.global.f32 %f0, [%rd4];\n"
            "    mad.wide.u32 %rd5, %r7, 4, %rd2; st.global.f32 [%rd5], %f0; bra $Ldone;\n"
            "$Lbf:\n"
            "    mad.wide.u32 %rd4, %r9, 2, %rd1; ld.global.u16 %h0, [%rd4];\n"
            "    mad.wide.u32 %rd5, %r7, 2, %rd2; st.global.u16 [%rd5], %h0;\n");
    } else {
        ops_sb_puts(&s,
            "    setp.ge.u32 %p0, %r6, %r1; @%p0 bra $Ldone;\n"
            "    mov.f32 %f0, 0F00000000; mov.u32 %r8, 0;\n"
            "$Ltl:\n"
            "    setp.ge.u32 %p0, %r8, %r0; @%p0 bra $Ltld;\n"
            "    mad.wide.u32 %rd3, %r8, 4, %rd0; ld.global.u32 %r9, [%rd3];\n"
            "    setp.ne.u32 %p0, %r9, %r6; @%p0 bra $Ltn;\n"
            "    mad.lo.u32 %r7, %r8, %r2, %r4;\n"
            "    @%p1 bra $Lbf;\n"
            "    mad.wide.u32 %rd4, %r7, 4, %rd2; ld.global.f32 %f1, [%rd4]; bra $Lacc;\n"
            "$Lbf:\n"
            "    mad.wide.u32 %rd4, %r7, 2, %rd2; ld.global.u16 %h0, [%rd4]; cvt.u32.u16 %r7, %h0; shl.b32 %r7, %r7, 16; mov.b32 %f1, %r7;\n"
            "$Lacc:\n    add.f32 %f0, %f0, %f1;\n"
            "$Ltn:\n    add.u32 %r8, %r8, 1; bra $Ltl;\n"
            "$Ltld:\n    mad.lo.u32 %r7, %r6, %r2, %r4; mad.wide.u32 %rd5, %r7, 4, %rd1; st.global.f32 [%rd5], %f0;\n");
    }
    ops_sb_puts(&s, "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_elem_arith(enum kiln_ops_kid kid) {
    struct ops_sb s = {0};
    const char *name = (kid == OPS_KID_ELEM_ADD) ? "ops_elem_add" :
                       (kid == OPS_KID_ELEM_CAST) ? "ops_elem_cast" :
                       (kid == OPS_KID_ELEM_SCALE) ? "ops_elem_scale" : "ops_grad_norm_sq";
    unsigned wg = (kid == OPS_KID_GRAD_NORM_SQ) ? 64u : 256u;
    ops_nv_ptx_header(&s, name, 40u, wg);
    if (kid == OPS_KID_GRAD_NORM_SQ) {
        ops_sb_puts(&s,
            "    .shared .align 4 .b8 _red[8];\n"
            "    .reg .pred %p<3>, %p_rt0;\n    .reg .b16 %h0;\n"
            "    .reg .u32 %r<8>, %r_rt<3>;\n    .reg .u64 %rd<5>;\n    .reg .f32 %f<4>, %f_rt0;\n"
            "    ld.param.u64 %rd0, [ka+0];\n"   /* a */
            "    ld.param.u64 %rd1, [ka+8];\n"   /* out_partial (b_va) */
            "    ld.param.u32 %r0,  [ka+24];\n"  /* count */
            "    ld.param.u32 %r1,  [ka+28];\n"  /* flags: bit0=bf16 */
            "    ld.param.u32 %r4,  [ka+32];\n"  /* stride = np * 64 */
            "    mov.u32 %r2, %ctaid.x; mov.u32 %r3, %tid.x;\n"
            "    shl.b32 %r5, %r2, 6; add.u32 %r5, %r5, %r3;\n"
            "    and.b32 %r6, %r1, 1; setp.ne.u32 %p1, %r6, 0;\n"
            "    mov.f32 %f0, 0F00000000;\n"
            "$Ll:\n"
            "    setp.ge.u32 %p0, %r5, %r0; @%p0 bra $Lld;\n"
            "    @%p1 bra $Lbf;\n"
            "    mad.wide.u32 %rd2, %r5, 4, %rd0; ld.global.f32 %f1, [%rd2]; bra $Lacc;\n"
            "$Lbf:\n"
            "    mad.wide.u32 %rd2, %r5, 2, %rd0; ld.global.u16 %h0, [%rd2]; cvt.u32.u16 %r7, %h0; shl.b32 %r7, %r7, 16; mov.b32 %f1, %r7;\n"
            "$Lacc:\n    fma.rn.f32 %f0, %f1, %f1, %f0; add.u32 %r5, %r5, %r4; bra $Ll;\n"
            "$Lld:\n");
        ops_nv_emit_wg64_sum_f32(&s, "%f0", "gnorm");
        ops_sb_puts(&s,
            "    setp.ne.u32 %p0, %r3, 0; @%p0 bra $Ldone;\n"
            "    mad.wide.u32 %rd3, %r2, 4, %rd1; st.global.f32 [%rd3], %f0;\n"
            "$Ldone:\n    ret;\n}\n");
        return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
    }
    ops_sb_puts(&s,
        "    .reg .pred %p<3>;\n    .reg .b16 %h<2>;\n    .reg .u32 %r<8>;\n    .reg .u64 %rd<7>;\n    .reg .f32 %f<6>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"
        "    ld.param.u64 %rd1, [ka+8];\n"
        "    ld.param.u64 %rd2, [ka+16];\n"
        "    ld.param.u32 %r0,  [ka+24];\n"
        "    ld.param.u32 %r1,  [ka+28];\n"
        "    ld.param.f32 %f0,  [ka+32];\n"
        "    ld.param.f32 %f1,  [ka+36];\n"
        "    mov.u32 %r2, %ctaid.x; shl.b32 %r2, %r2, 8; mov.u32 %r3, %tid.x; add.u32 %r2, %r2, %r3;\n"
        "    setp.ge.u32 %p0, %r2, %r0; @%p0 bra $Ldone;\n"
        "    and.b32 %r4, %r1, 1; setp.ne.u32 %p1, %r4, 0;\n");
    if (kid == OPS_KID_ELEM_ADD) {
        ops_sb_puts(&s,
            "    @%p1 bra $Lbf;\n"
            "    mad.wide.u32 %rd3, %r2, 4, %rd0; ld.global.f32 %f2, [%rd3];\n"
            "    mad.wide.u32 %rd4, %r2, 4, %rd1; ld.global.f32 %f3, [%rd4];\n"
            "    mul.f32 %f4, %f2, %f0; fma.rn.f32 %f4, %f3, %f1, %f4;\n"
            "    mad.wide.u32 %rd5, %r2, 4, %rd2; st.global.f32 [%rd5], %f4; bra $Ldone;\n"
            "$Lbf:\n"
            "    mad.wide.u32 %rd3, %r2, 2, %rd0; ld.global.u16 %h0, [%rd3]; cvt.u32.u16 %r5, %h0; shl.b32 %r5, %r5, 16; mov.b32 %f2, %r5;\n"
            "    mad.wide.u32 %rd4, %r2, 2, %rd1; ld.global.u16 %h1, [%rd4]; cvt.u32.u16 %r6, %h1; shl.b32 %r6, %r6, 16; mov.b32 %f3, %r6;\n"
            "    mul.f32 %f4, %f2, %f0; fma.rn.f32 %f4, %f3, %f1, %f4; cvt.rn.bf16.f32 %h0, %f4;\n"
            "    mad.wide.u32 %rd5, %r2, 2, %rd2; st.global.u16 [%rd5], %h0;\n");
    } else if (kid == OPS_KID_ELEM_CAST) {
        ops_sb_puts(&s,
            "    @%p1 bra $Lbf2f;\n"
            "    mad.wide.u32 %rd3, %r2, 4, %rd0; ld.global.f32 %f2, [%rd3]; cvt.rn.bf16.f32 %h0, %f2;\n"
            "    mad.wide.u32 %rd5, %r2, 2, %rd2; st.global.u16 [%rd5], %h0; bra $Ldone;\n"
            "$Lbf2f:\n"
            "    mad.wide.u32 %rd3, %r2, 2, %rd0; ld.global.u16 %h0, [%rd3]; cvt.u32.u16 %r5, %h0; shl.b32 %r5, %r5, 16; mov.b32 %f2, %r5;\n"
            "    mad.wide.u32 %rd5, %r2, 4, %rd2; st.global.f32 [%rd5], %f2;\n");
    } else {
        ops_sb_puts(&s,
            "    @%p1 bra $Lbf;\n"
            "    mad.wide.u32 %rd3, %r2, 4, %rd0; ld.global.f32 %f2, [%rd3]; mul.f32 %f2, %f2, %f0;\n"
            "    st.global.f32 [%rd3], %f2; bra $Ldone;\n"
            "$Lbf:\n"
            "    mad.wide.u32 %rd3, %r2, 2, %rd0; ld.global.u16 %h0, [%rd3]; cvt.u32.u16 %r5, %h0; shl.b32 %r5, %r5, 16; mov.b32 %f2, %r5;\n"
            "    mul.f32 %f2, %f2, %f0; cvt.rn.bf16.f32 %h0, %f2; st.global.u16 [%rd3], %h0;\n");
    }
    ops_sb_puts(&s, "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_transpose_bshd(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_transpose_bshd", 40u, 256u);
    ops_sb_puts(&s,
        "    .reg .pred %p<3>;\n    .reg .b16 %h0;\n    .reg .u32 %r<14>;\n    .reg .u64 %rd<4>;\n    .reg .f32 %f0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* src */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* dst */
        "    ld.param.u32 %r0,  [ka+20];\n"  /* S */
        "    ld.param.u32 %r1,  [ka+24];\n"  /* H */
        "    ld.param.u32 %r2,  [ka+28];\n"  /* D */
        "    ld.param.u32 %r3,  [ka+32];\n"  /* flags: bit0=bf16, bit1=to_bhsd */
        "    mov.u32 %r4, %ctaid.x; mov.u32 %r5, %ctaid.y; mov.u32 %r6, %ctaid.z; mov.u32 %r7, %tid.x;\n"
        "    and.b32 %r8, %r3, 1; setp.ne.u32 %p1, %r8, 0;\n"
        "    and.b32 %r8, %r3, 2; setp.ne.u32 %p2, %r8, 0;\n"
        "    /* bshd = ((b*S + s)*H + h)*D, bhsd = ((b*H + h)*S + s)*D */\n"
        "    mad.lo.u32 %r9,  %r6, %r0, %r4; mad.lo.u32 %r9,  %r9,  %r1, %r5; mul.lo.u32 %r9,  %r9,  %r2;\n"
        "    mad.lo.u32 %r10, %r6, %r1, %r5; mad.lo.u32 %r10, %r10, %r0, %r4; mul.lo.u32 %r10, %r10, %r2;\n"
        "    selp.u32 %r11, %r9, %r10, %p2;\n"  /* src_base */
        "    selp.u32 %r12, %r10, %r9, %p2;\n"  /* dst_base */
        "    mov.u32 %r13, %r7;\n"
        "$Ll:\n"
        "    setp.ge.u32 %p0, %r13, %r2; @%p0 bra $Ldone;\n"
        "    add.u32 %r8, %r11, %r13; add.u32 %r9, %r12, %r13;\n"
        "    @%p1 bra $Lbf;\n"
        "    mad.wide.u32 %rd2, %r8, 4, %rd0; ld.global.f32 %f0, [%rd2];\n"
        "    mad.wide.u32 %rd3, %r9, 4, %rd1; st.global.f32 [%rd3], %f0; bra $Ln;\n"
        "$Lbf:\n"
        "    mad.wide.u32 %rd2, %r8, 2, %rd0; ld.global.u16 %h0, [%rd2];\n"
        "    mad.wide.u32 %rd3, %r9, 2, %rd1; st.global.u16 [%rd3], %h0;\n"
        "$Ln:\n    add.u32 %r13, %r13, 256; bra $Ll;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

const char *ops_nv_attn_norm_kernel_src(enum kiln_ops_kid kid, char **owned_out) {
    *owned_out = NULL;
    char *s = NULL;
    switch (kid) {
    case OPS_KID_FLASH_ATTN_FWD:     s = gen_nv_flash_attn_fwd(); break;
    case OPS_KID_FLASH_ATTN_BWD_D:
    case OPS_KID_FLASH_ATTN_BWD_DQ:
    case OPS_KID_FLASH_ATTN_BWD_DKV: s = gen_nv_flash_attn_bwd(kid); break;
    case OPS_KID_RMSNORM_FWD:        s = gen_nv_rmsnorm_fwd(); break;
    case OPS_KID_RMSNORM_BWD_DX:     s = gen_nv_rmsnorm_bwd_dx(); break;
    case OPS_KID_RMSNORM_BWD_DW:     s = gen_nv_rmsnorm_bwd_dw(); break;
    case OPS_KID_ROPE_FB:            s = gen_nv_rope_fb(); break;
    case OPS_KID_SWIGLU_FWD:
    case OPS_KID_SWIGLU_BWD:
    case OPS_KID_RELU2_FWD:
    case OPS_KID_RELU2_BWD:          s = gen_nv_act_elem(kid); break;
    case OPS_KID_MOD_COMPACT:        s = gen_nv_mod_op(0); break;
    case OPS_KID_MOD_SCATTER_ADD:    s = gen_nv_mod_op(1); break;
    case OPS_KID_EMBEDDING_FWD:      s = gen_nv_embedding(0); break;
    case OPS_KID_EMBEDDING_BWD:      s = gen_nv_embedding(1); break;
    case OPS_KID_ELEM_ADD:
    case OPS_KID_ELEM_CAST:
    case OPS_KID_ELEM_SCALE:
    case OPS_KID_GRAD_NORM_SQ:       s = gen_nv_elem_arith(kid); break;
    case OPS_KID_TRANSPOSE_BSHD:     s = gen_nv_transpose_bshd(); break;
    default: return NULL;
    }
    *owned_out = s;
    return s;
}
