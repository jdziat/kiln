/* SPDX-License-Identifier: MIT */
/* libkiln_ops NVIDIA Blackwell (sm_121a) PTX 8.8 Module 5:
 * QAT (Fast Hadamard Transform, QuEST/GSQ Fwd & Bwd) and RLVR (BF16->Q4/FP8
 * Repack, CISPO LSE & dHidden, Q4 Decode GEMV, Q4 Fused FFN, GQA Split-K). */
#include "ops_nv_common.h"

#include <stdlib.h>

static char *gen_nv_hadamard_fht(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_hadamard_fht", 32u, 64u);
    ops_sb_puts(&s,
        "    .shared .align 4 .b8 sh[512];\n"
        "    .reg .pred %p<4>;\n    .reg .b16 %h<2>;\n    .reg .u32 %r<16>;\n    .reg .u64 %rd<9>;\n    .reg .f32 %f<10>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* x */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* y */
        "    ld.param.u32 %r0,  [ka+16];\n"  /* rows */
        "    ld.param.u32 %r1,  [ka+20];\n"  /* cols */
        "    ld.param.u32 %r2,  [ka+24];\n"  /* block_size (64 or 128) */
        "    ld.param.u32 %r3,  [ka+28];\n"  /* is_bf16 */
        "    mov.u32 %r4, %ctaid.y; mov.u32 %r5, %ctaid.x; mov.u32 %r6, %tid.x;\n"
        "    setp.ge.u32 %p0, %r4, %r0; @%p0 bra $Ldone;\n"
        "    setp.ne.u32 %p1, %r3, 0;\n"
        "    setp.eq.u32 %p3, %r2, 128;\n"
        "    mul.lo.u32 %r7, %r5, %r2; mad.lo.u32 %r7, %r4, %r1, %r7; add.u32 %r7, %r7, %r6;\n"
        "    add.u32 %r12, %r7, 64;\n"
        "    mov.f32 %f1, 0F00000000;\n"
        "    @%p1 bra $Lbf;\n"
        "    mad.wide.u32 %rd2, %r7, 4, %rd0; ld.global.f32 %f0, [%rd2];\n"
        "    @!%p3 bra $Lld;\n"
        "    mad.wide.u32 %rd3, %r12, 4, %rd0; ld.global.f32 %f1, [%rd3]; bra $Lld;\n"
        "$Lbf:\n"
        "    mad.wide.u32 %rd2, %r7, 2, %rd0; ld.global.u16 %h0, [%rd2]; cvt.u32.u16 %r8, %h0; shl.b32 %r8, %r8, 16; mov.b32 %f0, %r8;\n"
        "    @!%p3 bra $Lld;\n"
        "    mad.wide.u32 %rd3, %r12, 2, %rd0; ld.global.u16 %h1, [%rd3]; cvt.u32.u16 %r8, %h1; shl.b32 %r8, %r8, 16; mov.b32 %f1, %r8;\n"
        "$Lld:\n"
        "    mov.u64 %rd4, sh; shl.b32 %r9, %r6, 2; cvt.u64.u32 %rd5, %r9; add.u64 %rd5, %rd4, %rd5;\n"
        "    add.u64 %rd7, %rd5, 256;\n"
        "    st.shared.f32 [%rd5], %f0; st.shared.f32 [%rd7], %f1; bar.sync 0;\n"
        "    mov.u32 %r10, 1;\n"
        "$Lstage:\n"
        "    setp.ge.u32 %p0, %r10, 64; @%p0 bra $Lst;\n"
        "    xor.b32 %r11, %r6, %r10; shl.b32 %r11, %r11, 2; cvt.u64.u32 %rd6, %r11; add.u64 %rd6, %rd4, %rd6;\n"
        "    add.u64 %rd8, %rd6, 256;\n"
        "    ld.shared.f32 %f2, [%rd6]; ld.shared.f32 %f3, [%rd8];\n"
        "    and.b32 %r8, %r6, %r10; setp.eq.u32 %p2, %r8, 0;\n"
        "    add.f32 %f4, %f0, %f2; sub.f32 %f5, %f2, %f0; selp.f32 %f0, %f4, %f5, %p2;\n"
        "    add.f32 %f6, %f1, %f3; sub.f32 %f7, %f3, %f1; selp.f32 %f1, %f6, %f7, %p2;\n"
        "    bar.sync 0; st.shared.f32 [%rd5], %f0; st.shared.f32 [%rd7], %f1; bar.sync 0;\n"
        "    shl.b32 %r10, %r10, 1; bra $Lstage;\n"
        "$Lst:\n"
        "    @!%p3 bra $Ln64;\n"
        "    add.f32 %f8, %f0, %f1; sub.f32 %f9, %f0, %f1;\n"
        "    mul.f32 %f0, %f8, 0F3db504f3; mul.f32 %f1, %f9, 0F3db504f3; bra $Lw;\n"
        "$Ln64:\n"
        "    mul.f32 %f0, %f0, 0F3e000000;\n"
        "$Lw:\n"
        "    @%p1 bra $Lsbf;\n"
        "    mad.wide.u32 %rd3, %r7, 4, %rd1; st.global.f32 [%rd3], %f0;\n"
        "    @!%p3 bra $Ldone;\n"
        "    mad.wide.u32 %rd3, %r12, 4, %rd1; st.global.f32 [%rd3], %f1; bra $Ldone;\n"
        "$Lsbf:\n"
        "    cvt.rn.bf16.f32 %h0, %f0; mad.wide.u32 %rd3, %r7, 2, %rd1; st.global.u16 [%rd3], %h0;\n"
        "    @!%p3 bra $Ldone;\n"
        "    cvt.rn.bf16.f32 %h1, %f1; mad.wide.u32 %rd3, %r12, 2, %rd1; st.global.u16 [%rd3], %h1;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_quest_gsq(int is_bwd) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, is_bwd ? "ops_quest_gsq_bwd" : "ops_quest_gsq_fwd", 56u, is_bwd ? 256u : 64u);
    if (!is_bwd) {
        ops_sb_puts(&s,
            "    .shared .align 4 .b8 _red[8];\n"
            "    .reg .pred %p<3>, %p_rt0;\n    .reg .b16 %h0;\n"
            "    .reg .u32 %r<10>, %r_rt<3>;\n    .reg .u64 %rd<7>;\n    .reg .f32 %f<8>, %f_rt0;\n"
            "    ld.param.u64 %rd0, [ka+0];\n"   /* x */
            "    ld.param.u64 %rd1, [ka+8];\n"   /* y_q */
            "    ld.param.u64 %rd2, [ka+16];\n"  /* alpha */
            "    ld.param.u32 %r0,  [ka+32];\n"  /* rows */
            "    ld.param.u32 %r1,  [ka+36];\n"  /* cols */
            "    ld.param.u32 %r2,  [ka+44];\n"  /* is_bf16 */
            "    ld.param.f32 %f0,  [ka+48];\n"  /* mult */
            "    mov.u32 %r3, %ctaid.x; mov.u32 %r4, %tid.x;\n"
            "    setp.ge.u32 %p0, %r3, %r0; @%p0 bra $Ldone;\n"
            "    setp.ne.u32 %p1, %r2, 0;\n"
            "    mov.f32 %f1, 0F00000000; mov.u32 %r5, %r4;\n"
            "$Ls:\n"
            "    setp.ge.u32 %p0, %r5, %r1; @%p0 bra $Lsd;\n"
            "    mad.lo.u32 %r6, %r3, %r1, %r5;\n"
            "    @%p1 bra $Lbf;\n"
            "    mad.wide.u32 %rd3, %r6, 4, %rd0; ld.global.f32 %f2, [%rd3]; bra $Lacc;\n"
            "$Lbf:\n"
            "    mad.wide.u32 %rd3, %r6, 2, %rd0; ld.global.u16 %h0, [%rd3]; cvt.u32.u16 %r7, %h0; shl.b32 %r7, %r7, 16; mov.b32 %f2, %r7;\n"
            "$Lacc:\n    fma.rn.f32 %f1, %f2, %f2, %f1; add.u32 %r5, %r5, 64; bra $Ls;\n"
            "$Lsd:\n");
        ops_nv_emit_wg64_sum_f32(&s, "%f1", "qgf");
        ops_sb_puts(&s,
            "    cvt.rn.f32.u32 %f3, %r1; div.approx.f32 %f1, %f1, %f3; sqrt.approx.f32 %f1, %f1; mul.f32 %f1, %f1, %f0;\n"
            "    max.f32 %f1, %f1, 0F34000000;\n" /* alpha */
            "    setp.ne.u32 %p0, %r4, 0; @%p0 bra $Lq;\n"
            "    mad.wide.u32 %rd4, %r3, 4, %rd2; st.global.f32 [%rd4], %f1;\n"
            "$Lq:\n    mov.u32 %r5, %r4;\n"
            "$Lql:\n"
            "    setp.ge.u32 %p0, %r5, %r1; @%p0 bra $Ldone;\n"
            "    mad.lo.u32 %r6, %r3, %r1, %r5;\n"
            "    @%p1 bra $Lqbf;\n"
            "    mad.wide.u32 %rd3, %r6, 4, %rd0; ld.global.f32 %f2, [%rd3]; bra $Lqd;\n"
            "$Lqbf:\n"
            "    mad.wide.u32 %rd3, %r6, 2, %rd0; ld.global.u16 %h0, [%rd3]; cvt.u32.u16 %r7, %h0; shl.b32 %r7, %r7, 16; mov.b32 %f2, %r7;\n"
            "$Lqd:\n"
            "    setp.ge.f32 %p2, %f2, 0F00000000; neg.f32 %f4, %f1; selp.f32 %f5, %f1, %f4, %p2;\n"
            "    @%p1 bra $Lsbf;\n"
            "    mad.wide.u32 %rd5, %r6, 4, %rd1; st.global.f32 [%rd5], %f5; bra $Lqn;\n"
            "$Lsbf:\n"
            "    cvt.rn.bf16.f32 %h0, %f5; mad.wide.u32 %rd5, %r6, 2, %rd1; st.global.u16 [%rd5], %h0;\n"
            "$Lqn:\n    add.u32 %r5, %r5, 64; bra $Lql;\n"
            "$Ldone:\n    ret;\n}\n");
    } else {
        ops_sb_puts(&s,
            "    .reg .pred %p<4>;\n    .reg .b16 %h<2>;\n    .reg .u32 %r<9>;\n    .reg .u64 %rd<8>;\n    .reg .f32 %f<10>;\n"
            "    ld.param.u64 %rd0, [ka+0];\n"   /* dy */
            "    ld.param.u64 %rd1, [ka+8];\n"   /* x */
            "    ld.param.u64 %rd2, [ka+16];\n"  /* alpha */
            "    ld.param.u64 %rd3, [ka+24];\n"  /* dx */
            "    ld.param.u32 %r0,  [ka+32];\n"  /* rows */
            "    ld.param.u32 %r1,  [ka+36];\n"  /* cols */
            "    ld.param.u32 %r8,  [ka+40];\n"  /* mode */
            "    ld.param.u32 %r2,  [ka+44];\n"  /* is_bf16 */
            "    ld.param.f32 %f0,  [ka+48];\n"  /* clip_mult */
            "    ld.param.f32 %f5,  [ka+52];\n"  /* tau */
            "    mov.u32 %r3, %ctaid.x; shl.b32 %r3, %r3, 8; mov.u32 %r4, %tid.x; add.u32 %r3, %r3, %r4;\n"
            "    mov.u32 %r5, %ctaid.y;\n"
            "    setp.ge.u32 %p0, %r3, %r1; @%p0 bra $Ldone;\n"
            "    setp.ge.u32 %p0, %r5, %r0; @%p0 bra $Ldone;\n"
            "    mad.wide.u32 %rd4, %r5, 4, %rd2; ld.global.f32 %f1, [%rd4];\n"
            "    mad.lo.u32 %r6, %r5, %r1, %r3; setp.ne.u32 %p1, %r2, 0;\n"
            "    @%p1 bra $Lbf;\n"
            "    mad.wide.u32 %rd5, %r6, 4, %rd0; ld.global.f32 %f2, [%rd5];\n"
            "    mad.wide.u32 %rd6, %r6, 4, %rd1; ld.global.f32 %f3, [%rd6]; bra $Lc;\n"
            "$Lbf:\n"
            "    mad.wide.u32 %rd5, %r6, 2, %rd0; ld.global.u16 %h0, [%rd5]; cvt.u32.u16 %r7, %h0; shl.b32 %r7, %r7, 16; mov.b32 %f2, %r7;\n"
            "    mad.wide.u32 %rd6, %r6, 2, %rd1; ld.global.u16 %h1, [%rd6]; cvt.u32.u16 %r7, %h1; shl.b32 %r7, %r7, 16; mov.b32 %f3, %r7;\n"
            "$Lc:\n"
            "    setp.eq.u32 %p3, %r8, 2; @%p3 bra $Lgsq;\n"
            "    mul.f32 %f1, %f1, %f0; abs.f32 %f3, %f3; setp.le.f32 %p2, %f3, %f1; selp.f32 %f4, %f2, 0F00000000, %p2; bra $Lw;\n"
            "$Lgsq:\n"
            "    mul.f32 %f6, %f1, %f5; max.f32 %f6, %f6, 0F322bcc77; rcp.approx.f32 %f6, %f6;\n"
            "    mul.f32 %f6, %f3, %f6; max.f32 %f6, %f6, 0Fc1200000; min.f32 %f6, %f6, 0F41200000;\n"
            "    mul.f32 %f7, %f6, 0F4038aa3b; ex2.approx.f32 %f7, %f7; add.f32 %f7, %f7, 0F3f800000;\n"
            "    rcp.approx.f32 %f7, %f7; mul.f32 %f7, %f7, 0F40000000; sub.f32 %f7, 0F3f800000, %f7;\n"
            "    mul.f32 %f7, %f7, %f7; sub.f32 %f7, 0F3f800000, %f7; rcp.approx.f32 %f8, %f5;\n"
            "    mul.f32 %f7, %f7, %f8; mul.f32 %f4, %f2, %f7;\n"
            "$Lw:\n"
            "    @%p1 bra $Lsbf;\n"
            "    mad.wide.u32 %rd7, %r6, 4, %rd3; st.global.f32 [%rd7], %f4; bra $Ldone;\n"
            "$Lsbf:\n"
            "    cvt.rn.bf16.f32 %h0, %f4; mad.wide.u32 %rd7, %r6, 2, %rd3; st.global.u16 [%rd7], %h0;\n"
            "$Ldone:\n    ret;\n}\n");
    }
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_repack_q4(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_repack_bf16_q4", 32u, 64u);
    ops_sb_puts(&s,
        "    .reg .pred %p0;\n    .reg .b16 %h<2>;\n    .reg .u32 %r<14>;\n    .reg .u64 %rd<6>;\n    .reg .f32 %f<8>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* src bf16 */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* q4 */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* scales */
        "    ld.param.u32 %r0,  [ka+24];\n"  /* total_blocks */
        "    mov.u32 %r1, %tid.x; shr.u32 %r2, %r1, 5; and.b32 %r3, %r1, 31;\n" /* warp 0..1, lane 0..31 */
        "    mov.u32 %r4, %ctaid.x; shl.b32 %r4, %r4, 1; add.u32 %r4, %r4, %r2;\n" /* blk */
        "    setp.ge.u32 %p0, %r4, %r0; @%p0 bra $Ldone;\n"
        "    shl.b32 %r5, %r4, 5; add.u32 %r6, %r5, %r3;\n"
        "    mad.wide.u32 %rd3, %r6, 2, %rd0; ld.global.u16 %h0, [%rd3];\n"
        "    cvt.u32.u16 %r7, %h0; shl.b32 %r7, %r7, 16; mov.b32 %f0, %r7;\n"
        "    abs.f32 %f1, %f0;\n"
        "    mov.b32 %r8, %f1; shfl.sync.bfly.b32 %r9, %r8, 16, 0x1f, 0xffffffff; mov.b32 %f2, %r9; max.f32 %f1, %f1, %f2;\n"
        "    mov.b32 %r8, %f1; shfl.sync.bfly.b32 %r9, %r8, 8,  0x1f, 0xffffffff; mov.b32 %f2, %r9; max.f32 %f1, %f1, %f2;\n"
        "    mov.b32 %r8, %f1; shfl.sync.bfly.b32 %r9, %r8, 4,  0x1f, 0xffffffff; mov.b32 %f2, %r9; max.f32 %f1, %f1, %f2;\n"
        "    mov.b32 %r8, %f1; shfl.sync.bfly.b32 %r9, %r8, 2,  0x1f, 0xffffffff; mov.b32 %f2, %r9; max.f32 %f1, %f1, %f2;\n"
        "    mov.b32 %r8, %f1; shfl.sync.bfly.b32 %r9, %r8, 1,  0x1f, 0xffffffff; mov.b32 %f2, %r9; max.f32 %f1, %f1, %f2;\n"
        "    mul.f32 %f3, %f1, 0F3e124925;\n" /* amax / 7.0 */
        "    max.f32 %f4, %f3, 0F34000000; rcp.approx.f32 %f5, %f4;\n"
        "    mul.f32 %f6, %f0, %f5; add.f32 %f6, %f6, 0F41000000;\n" /* +8 */
        "    max.f32 %f6, %f6, 0F00000000; min.f32 %f6, %f6, 0F41700000;\n"
        "    cvt.rni.u32.f32 %r10, %f6;\n"
        "    shfl.sync.down.b32 %r11, %r10, 16, 0x1f, 0xffffffff;\n"
        "    setp.ge.u32 %p0, %r3, 16; @%p0 bra $Ldone;\n"
        "    shl.b32 %r11, %r11, 4; or.b32 %r10, %r10, %r11;\n"
        "    shl.b32 %r12, %r4, 4; add.u32 %r12, %r12, %r3; cvt.u64.u32 %rd4, %r12; add.u64 %rd4, %rd1, %rd4;\n"
        "    st.global.u8 [%rd4], %r10;\n"
        "    setp.ne.u32 %p0, %r3, 0; @%p0 bra $Ldone;\n"
        "    mad.wide.u32 %rd5, %r4, 4, %rd2; st.global.f32 [%rd5], %f3;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_repack_fp8(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_repack_bf16_fp8", 24u, 256u);
    ops_sb_puts(&s,
        "    .reg .pred %p<2>;\n    .reg .b16 %h0;\n    .reg .u32 %r<8>;\n    .reg .u64 %rd<4>;\n    .reg .f32 %f<4>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* src bf16 */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* dst fp8 */
        "    ld.param.u32 %r0,  [ka+16];\n"  /* count */
        "    ld.param.f32 %f0,  [ka+20];\n"  /* inv_scale */
        "    mov.u32 %r1, %ctaid.x; shl.b32 %r1, %r1, 8; mov.u32 %r2, %tid.x; add.u32 %r1, %r1, %r2;\n"
        "    setp.ge.u32 %p0, %r1, %r0; @%p0 bra $Ldone;\n"
        "    mad.wide.u32 %rd2, %r1, 2, %rd0; ld.global.u16 %h0, [%rd2];\n"
        "    cvt.u32.u16 %r3, %h0; shl.b32 %r3, %r3, 16; mov.b32 %f1, %r3; mul.f32 %f1, %f1, %f0;\n"
        "    cvt.rn.satfinite.e4m3x2.f32 %h0, %f1, %f1; cvt.u32.u16 %r4, %h0;\n"
        "    cvt.u64.u32 %rd3, %r1; add.u64 %rd3, %rd1, %rd3; st.global.u8 [%rd3], %r4;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_cispo(int is_dhidden) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, is_dhidden ? "ops_cispo_dhidden" : "ops_cispo_lse", 112u, 64u);
    ops_sb_puts(&s,
        "    .shared .align 4 .b8 _red[8];\n"
        "    .reg .pred %p<6>, %p_rt0;\n    .reg .b16 %h<2>;\n"
        "    .reg .u32 %r<16>, %r_rt<3>;\n    .reg .u64 %rd<14>;\n    .reg .f32 %f<18>, %f_rt0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* hidden */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* lm_head */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* targets */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* old_logp */
        "    ld.param.u64 %rd12,[ka+32];\n"  /* ref_logp */
        "    ld.param.u64 %rd4, [ka+40];\n"  /* adv */
        "    ld.param.u64 %rd5, [ka+48];\n"  /* out_logp */
        "    ld.param.u64 %rd6, [ka+56];\n"  /* out_loss */
        "    ld.param.u64 %rd7, [ka+64];\n"  /* out_lse */
        "    ld.param.u64 %rd8, [ka+72];\n"  /* d_hidden */
        "    ld.param.u32 %r0,  [ka+80];\n"  /* T */
        "    ld.param.u32 %r1,  [ka+84];\n"  /* D */
        "    ld.param.u32 %r2,  [ka+88];\n"  /* V */
        "    ld.param.u32 %r3,  [ka+92];\n"  /* flags: bit0=bf16, bit1=has_ref_kl */
        "    ld.param.f32 %f0,  [ka+96];\n"  /* eps_low */
        "    ld.param.f32 %f1,  [ka+100];\n" /* eps_high */
        "    ld.param.f32 %f14, [ka+104];\n" /* kl_beta */
        "    ld.param.f32 %f2,  [ka+108];\n" /* inv_scale */
        "    mov.u32 %r4, %ctaid.x; mov.u32 %r5, %tid.x;\n"
        "    setp.ge.u32 %p0, %r4, %r0; @%p0 bra $Ldone;\n"
        "    and.b32 %r6, %r3, 1; setp.ne.u32 %p1, %r6, 0;\n"
        "    and.b32 %r6, %r3, 2; setp.ne.u32 %p3, %r6, 0;\n"
        "    mad.wide.u32 %rd9, %r4, 4, %rd2; ld.global.s32 %r7, [%rd9];\n"
        "    setp.lt.s32 %p4, %r7, 0; setp.ge.u32 %p5, %r7, %r2; or.pred %p4, %p4, %p5;\n");
    if (!is_dhidden) {
        ops_sb_puts(&s,
            "    @!%p4 bra $Lact;\n"
            "    setp.ne.u32 %p0, %r5, 0; @%p0 bra $Ldone;\n"
            "    mad.wide.u32 %rd9, %r4, 4, %rd5; st.global.f32 [%rd9], 0F00000000;\n"
            "    mad.wide.u32 %rd9, %r4, 4, %rd6; st.global.f32 [%rd9], 0F00000000;\n"
            "    mad.wide.u32 %rd9, %r4, 4, %rd7; st.global.f32 [%rd9], 0F00000000;\n"
            "    bra $Ldone;\n"
            "$Lact:\n"
            "    mov.f32 %f3, 0Fff7fffff; mov.f32 %f4, 0F00000000; mov.f32 %f5, 0F00000000;\n"
            "    mov.u32 %r8, %r5;\n"
            "$Lvl:\n"
            "    setp.ge.u32 %p0, %r8, %r2; @%p0 bra $Lvld;\n"
            "    mov.f32 %f6, 0F00000000; mov.u32 %r9, 0;\n"
            "$Lkl:\n"
            "    setp.ge.u32 %p0, %r9, %r1; @%p0 bra $Lkld;\n"
            "    mad.lo.u32 %r10, %r4, %r1, %r9; mad.lo.u32 %r11, %r8, %r1, %r9;\n"
            "    @%p1 bra $Lbf;\n"
            "    mad.wide.u32 %rd10, %r10, 4, %rd0; ld.global.f32 %f7, [%rd10];\n"
            "    mad.wide.u32 %rd11, %r11, 4, %rd1; ld.global.f32 %f8, [%rd11]; bra $Ldp;\n"
            "$Lbf:\n"
            "    mad.wide.u32 %rd10, %r10, 2, %rd0; ld.global.u16 %h0, [%rd10]; cvt.u32.u16 %r12, %h0; shl.b32 %r12, %r12, 16; mov.b32 %f7, %r12;\n"
            "    mad.wide.u32 %rd11, %r11, 2, %rd1; ld.global.u16 %h1, [%rd11]; cvt.u32.u16 %r13, %h1; shl.b32 %r13, %r13, 16; mov.b32 %f8, %r13;\n"
            "$Ldp:\n    fma.rn.f32 %f6, %f7, %f8, %f6; add.u32 %r9, %r9, 1; bra $Lkl;\n"
            "$Lkld:\n"
            "    setp.eq.u32 %p2, %r8, %r7; @%p2 mov.f32 %f5, %f6;\n"
            "    max.f32 %f9, %f3, %f6;\n"
            "    sub.f32 %f10, %f3, %f9; mul.f32 %f10, %f10, 0F3fb8aa3b; ex2.approx.f32 %f10, %f10;\n"
            "    sub.f32 %f11, %f6, %f9; mul.f32 %f11, %f11, 0F3fb8aa3b; ex2.approx.f32 %f11, %f11;\n"
            "    fma.rn.f32 %f4, %f4, %f10, %f11; mov.f32 %f3, %f9; add.u32 %r8, %r8, 64; bra $Lvl;\n"
            "$Lvld:\n    mov.f32 %f9, %f3;\n");
        ops_nv_emit_wg64_max_f32(&s, "%f9", "cism");
        ops_sb_puts(&s,
            "    sub.f32 %f10, %f3, %f9; mul.f32 %f10, %f10, 0F3fb8aa3b; ex2.approx.f32 %f10, %f10; mul.f32 %f4, %f4, %f10;\n");
        ops_nv_emit_wg64_sum_f32(&s, "%f4", "ciss");
        ops_nv_emit_wg64_sum_f32(&s, "%f5", "cist");
        ops_sb_puts(&s,
            "    setp.ne.u32 %p0, %r5, 0; @%p0 bra $Ldone;\n"
            "    lg2.approx.f32 %f11, %f4; mul.f32 %f11, %f11, 0F3f317218; add.f32 %f11, %f11, %f9;\n" /* lse */
            "    sub.f32 %f12, %f5, %f11;\n" /* logp */
            "    mad.wide.u32 %rd9, %r4, 4, %rd7; st.global.f32 [%rd9], %f11;\n"
            "    mad.wide.u32 %rd9, %r4, 4, %rd5; st.global.f32 [%rd9], %f12;\n"
            "    mad.wide.u32 %rd9, %r4, 4, %rd3; ld.global.f32 %f7, [%rd9];\n" /* old_logp */
            "    mad.wide.u32 %rd9, %r4, 4, %rd4; ld.global.f32 %f8, [%rd9];\n" /* adv */
            "    sub.f32 %f13, %f12, %f7; max.f32 %f13, %f13, 0Fc1a00000; min.f32 %f13, %f13, 0F41a00000;\n"
            "    mul.f32 %f13, %f13, 0F3fb8aa3b; ex2.approx.f32 %f13, %f13;\n" /* ratio */
            "    sub.f32 %f9, 0F3f800000, %f0; add.f32 %f10, 0F3f800000, %f1;\n"
            "    max.f32 %f13, %f13, %f9; min.f32 %f13, %f13, %f10;\n"
            "    mul.f32 %f13, %f13, %f8; mul.f32 %f13, %f13, %f12; neg.f32 %f13, %f13;\n"
            "    @!%p3 bra $Lwloss;\n"
            "    mad.wide.u32 %rd13, %r4, 4, %rd12; ld.global.f32 %f15, [%rd13];\n" /* ref_logp */
            "    sub.f32 %f15, %f15, %f12; max.f32 %f15, %f15, 0Fc1a00000; min.f32 %f15, %f15, 0F41a00000;\n"
            "    mul.f32 %f16, %f15, 0F3fb8aa3b; ex2.approx.f32 %f16, %f16;\n"
            "    sub.f32 %f16, %f16, %f15; sub.f32 %f16, %f16, 0F3f800000;\n"
            "    fma.rn.f32 %f13, %f14, %f16, %f13;\n"
            "$Lwloss:\n"
            "    mad.wide.u32 %rd9, %r4, 4, %rd6; st.global.f32 [%rd9], %f13;\n");
    } else {
        ops_sb_puts(&s,
            "    @!%p4 bra $Lact;\n"
            "    mov.u32 %r8, %r5;\n"
            "$Lz:\n"
            "    setp.ge.u32 %p0, %r8, %r1; @%p0 bra $Ldone;\n"
            "    mad.lo.u32 %r11, %r4, %r1, %r8; mad.wide.u32 %rd10, %r11, 4, %rd8; st.global.f32 [%rd10], 0F00000000;\n"
            "    add.u32 %r8, %r8, 64; bra $Lz;\n"
            "$Lact:\n"
            "    mad.wide.u32 %rd9, %r4, 4, %rd7; ld.global.f32 %f3, [%rd9];\n" /* lse */
            "    mad.wide.u32 %rd9, %r4, 4, %rd5; ld.global.f32 %f4, [%rd9];\n" /* logp */
            "    mad.wide.u32 %rd9, %r4, 4, %rd3; ld.global.f32 %f5, [%rd9];\n" /* old_logp */
            "    mad.wide.u32 %rd9, %r4, 4, %rd4; ld.global.f32 %f6, [%rd9];\n" /* adv */
            "    sub.f32 %f7, %f4, %f5; max.f32 %f7, %f7, 0Fc1a00000; min.f32 %f7, %f7, 0F41a00000;\n"
            "    mul.f32 %f7, %f7, 0F3fb8aa3b; ex2.approx.f32 %f7, %f7;\n"
            "    sub.f32 %f8, 0F3f800000, %f0; add.f32 %f9, 0F3f800000, %f1;\n"
            "    max.f32 %f7, %f7, %f8; min.f32 %f7, %f7, %f9;\n"
            "    mul.f32 %f7, %f7, %f6; neg.f32 %f7, %f7;\n" /* -clipped_ratio * adv */
            "    @!%p3 bra $Lnkl;\n"
            "    mad.wide.u32 %rd13, %r4, 4, %rd12; ld.global.f32 %f15, [%rd13];\n" /* ref_logp */
            "    sub.f32 %f15, %f15, %f4; max.f32 %f15, %f15, 0Fc1a00000; min.f32 %f15, %f15, 0F41a00000;\n"
            "    mul.f32 %f16, %f15, 0F3fb8aa3b; ex2.approx.f32 %f16, %f16;\n"
            "    sub.f32 %f16, 0F3f800000, %f16;\n"
            "    fma.rn.f32 %f7, %f14, %f16, %f7;\n"
            "$Lnkl:\n"
            "    mul.f32 %f7, %f7, %f2;\n" /* glp */
            "    mov.u32 %r8, %r5;\n"
            "$Ldl:\n"
            "    setp.ge.u32 %p0, %r8, %r1; @%p0 bra $Ldone;\n"
            "    mov.f32 %f10, 0F00000000; mov.u32 %r9, 0;\n"
            "$Lvl:\n"
            "    setp.ge.u32 %p0, %r9, %r2; @%p0 bra $Lvld;\n"
            "    mov.f32 %f11, 0F00000000; mov.u32 %r10, 0;\n"
            "$Lkl:\n"
            "    setp.ge.u32 %p0, %r10, %r1; @%p0 bra $Lkld;\n"
            "    mad.lo.u32 %r11, %r4, %r1, %r10; mad.lo.u32 %r12, %r9, %r1, %r10;\n"
            "    @%p1 bra $Lbf;\n"
            "    mad.wide.u32 %rd10, %r11, 4, %rd0; ld.global.f32 %f12, [%rd10];\n"
            "    mad.wide.u32 %rd11, %r12, 4, %rd1; ld.global.f32 %f13, [%rd11]; bra $Ldp;\n"
            "$Lbf:\n"
            "    mad.wide.u32 %rd10, %r11, 2, %rd0; ld.global.u16 %h0, [%rd10]; cvt.u32.u16 %r13, %h0; shl.b32 %r13, %r13, 16; mov.b32 %f12, %r13;\n"
            "    mad.wide.u32 %rd11, %r12, 2, %rd1; ld.global.u16 %h1, [%rd11]; cvt.u32.u16 %r14, %h1; shl.b32 %r14, %r14, 16; mov.b32 %f13, %r14;\n"
            "$Ldp:\n    fma.rn.f32 %f11, %f12, %f13, %f11; add.u32 %r10, %r10, 1; bra $Lkl;\n"
            "$Lkld:\n"
            "    sub.f32 %f11, %f11, %f3; mul.f32 %f11, %f11, 0F3fb8aa3b; ex2.approx.f32 %f11, %f11;\n"
            "    neg.f32 %f11, %f11;\n" /* -p_v */
            "    setp.eq.u32 %p2, %r9, %r7; @%p2 add.f32 %f11, %f11, 0F3f800000;\n" /* 1[v==tgt] - p_v */
            "    mul.f32 %f11, %f11, %f7;\n"
            "    mad.lo.u32 %r12, %r9, %r1, %r8;\n"
            "    @%p1 bra $Lwbf;\n"
            "    mad.wide.u32 %rd11, %r12, 4, %rd1; ld.global.f32 %f13, [%rd11]; bra $Lwd;\n"
            "$Lwbf:\n"
            "    mad.wide.u32 %rd11, %r12, 2, %rd1; ld.global.u16 %h1, [%rd11]; cvt.u32.u16 %r14, %h1; shl.b32 %r14, %r14, 16; mov.b32 %f13, %r14;\n"
            "$Lwd:\n    fma.rn.f32 %f10, %f11, %f13, %f10; add.u32 %r9, %r9, 1; bra $Lvl;\n"
            "$Lvld:\n"
            "    mad.lo.u32 %r11, %r4, %r1, %r8; mad.wide.u32 %rd10, %r11, 4, %rd8; st.global.f32 [%rd10], %f10;\n"
            "    add.u32 %r8, %r8, 64; bra $Ldl;\n");
    }
    ops_sb_puts(&s, "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_decode_q4_gemv(int is_ffn) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, is_ffn ? "ops_decode_ffn_q4" : "ops_decode_q4_gemv", is_ffn ? 56u : 48u, 64u);
    ops_sb_puts(&s,
        "    .shared .align 4 .b8 _red[8];\n"
        "    .reg .pred %p<3>, %p_rt0;\n    .reg .u32 %r<16>, %r_rt<3>;\n"
        "    .reg .u64 %rd<12>;\n    .reg .f32 %f<10>, %f_rt0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* x */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* w / wg */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* s / sg */);
    if (!is_ffn) {
        ops_sb_puts(&s,
            "    ld.param.u64 %rd3, [ka+24];\n" /* y */
            "    ld.param.u32 %r0,  [ka+32];\n" /* n_out */
            "    ld.param.u32 %r1,  [ka+36];\n" /* k_in */
            "    ld.param.u32 %r2,  [ka+40];\n" /* residual_add */
            "    mov.u32 %r3, %ctaid.x; mov.u32 %r4, %tid.x;\n"
            "    setp.ge.u32 %p0, %r3, %r0; @%p0 bra $Ldone;\n"
            "    shr.u32 %r5, %r1, 5;\n" /* n_blks */
            "    mov.f32 %f0, 0F00000000; mov.u32 %r6, %r4;\n"
            "$Ll:\n"
            "    setp.ge.u32 %p0, %r6, %r1; @%p0 bra $Lld;\n"
            "    shr.u32 %r7, %r6, 5; and.b32 %r8, %r6, 31; and.b32 %r9, %r8, 15; shr.u32 %r10, %r8, 4;\n"
            "    mad.lo.u32 %r11, %r3, %r5, %r7;\n"
            "    mad.wide.u32 %rd4, %r11, 4, %rd2; ld.global.f32 %f1, [%rd4];\n"
            "    shl.b32 %r12, %r11, 4; add.u32 %r12, %r12, %r9; cvt.u64.u32 %rd5, %r12; add.u64 %rd5, %rd1, %rd5;\n"
            "    ld.global.u8 %r13, [%rd5]; shl.b32 %r10, %r10, 2; shr.u32 %r13, %r13, %r10; and.b32 %r13, %r13, 15;\n"
            "    sub.s32 %r13, %r13, 8; cvt.rn.f32.s32 %f2, %r13; mul.f32 %f2, %f2, %f1;\n"
            "    mad.wide.u32 %rd6, %r6, 4, %rd0; ld.global.f32 %f3, [%rd6];\n"
            "    fma.rn.f32 %f0, %f2, %f3, %f0; add.u32 %r6, %r6, 64; bra $Ll;\n"
            "$Lld:\n");
        ops_nv_emit_wg64_sum_f32(&s, "%f0", "dq4");
        ops_sb_puts(&s,
            "    setp.ne.u32 %p0, %r4, 0; @%p0 bra $Ldone;\n"
            "    mad.wide.u32 %rd7, %r3, 4, %rd3;\n"
            "    setp.eq.u32 %p1, %r2, 0; @%p1 bra $Lst;\n"
            "    ld.global.f32 %f4, [%rd7]; add.f32 %f0, %f0, %f4;\n"
            "$Lst:\n    st.global.f32 [%rd7], %f0;\n");
    } else {
        ops_sb_puts(&s,
            "    ld.param.u64 %rd3, [ka+24];\n" /* wu */
            "    ld.param.u64 %rd4, [ka+32];\n" /* su */
            "    ld.param.u64 %rd5, [ka+40];\n" /* y */
            "    ld.param.u32 %r0,  [ka+48];\n" /* n_inter */
            "    ld.param.u32 %r1,  [ka+52];\n" /* k_in */
            "    mov.u32 %r3, %ctaid.x; mov.u32 %r4, %tid.x;\n"
            "    setp.ge.u32 %p0, %r3, %r0; @%p0 bra $Ldone;\n"
            "    shr.u32 %r5, %r1, 5;\n"
            "    mov.f32 %f0, 0F00000000; mov.f32 %f1, 0F00000000; mov.u32 %r6, %r4;\n"
            "$Ll:\n"
            "    setp.ge.u32 %p0, %r6, %r1; @%p0 bra $Lld;\n"
            "    shr.u32 %r7, %r6, 5; and.b32 %r8, %r6, 31; and.b32 %r9, %r8, 15; shr.u32 %r10, %r8, 4; shl.b32 %r10, %r10, 2;\n"
            "    mad.lo.u32 %r11, %r3, %r5, %r7;\n"
            "    mad.wide.u32 %rd6, %r6, 4, %rd0; ld.global.f32 %f2, [%rd6];\n"
            "    mad.wide.u32 %rd7, %r11, 4, %rd2; ld.global.f32 %f3, [%rd7];\n"
            "    shl.b32 %r12, %r11, 4; add.u32 %r12, %r12, %r9; cvt.u64.u32 %rd8, %r12;\n"
            "    add.u64 %rd9, %rd1, %rd8; ld.global.u8 %r13, [%rd9]; shr.u32 %r13, %r13, %r10; and.b32 %r13, %r13, 15;\n"
            "    sub.s32 %r13, %r13, 8; cvt.rn.f32.s32 %f4, %r13; mul.f32 %f4, %f4, %f3; fma.rn.f32 %f0, %f4, %f2, %f0;\n"
            "    mad.wide.u32 %rd7, %r11, 4, %rd4; ld.global.f32 %f5, [%rd7];\n"
            "    add.u64 %rd9, %rd3, %rd8; ld.global.u8 %r14, [%rd9]; shr.u32 %r14, %r14, %r10; and.b32 %r14, %r14, 15;\n"
            "    sub.s32 %r14, %r14, 8; cvt.rn.f32.s32 %f6, %r14; mul.f32 %f6, %f6, %f5; fma.rn.f32 %f1, %f6, %f2, %f1;\n"
            "    add.u32 %r6, %r6, 64; bra $Ll;\n"
            "$Lld:\n");
        ops_nv_emit_wg64_sum_f32(&s, "%f0", "ffng");
        ops_nv_emit_wg64_sum_f32(&s, "%f1", "ffnu");
        ops_sb_puts(&s,
            "    setp.ne.u32 %p0, %r4, 0; @%p0 bra $Ldone;\n"
            "    mul.f32 %f7, %f0, 0Fbfb8aa3b; ex2.approx.f32 %f7, %f7; add.f32 %f7, %f7, 0F3f800000; rcp.approx.f32 %f7, %f7;\n"
            "    mul.f32 %f0, %f0, %f7; mul.f32 %f0, %f0, %f1;\n"
            "    mad.wide.u32 %rd10, %r3, 4, %rd5; st.global.f32 [%rd10], %f0;\n");
    }
    ops_sb_puts(&s, "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_decode_gqa(int is_s2) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, is_s2 ? "ops_decode_gqa_s2" : "ops_decode_gqa_s1", 72u, 64u);
    ops_sb_puts(&s,
        "    .shared .align 4 .b8 _red[8];\n"
        "    .reg .pred %p<3>, %p_rt0;\n    .reg .u32 %r<18>, %r_rt<3>;\n"
        "    .reg .u64 %rd<10>;\n    .reg .f32 %f<12>, %f_rt0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* q */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* k */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* v */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* po */
        "    ld.param.u64 %rd4, [ka+32];\n"  /* plse */
        "    ld.param.u64 %rd5, [ka+40];\n"  /* out */
        "    ld.param.u32 %r0,  [ka+48];\n"  /* Hq */
        "    ld.param.u32 %r1,  [ka+52];\n"  /* Hkv */
        "    ld.param.u32 %r2,  [ka+56];\n"  /* S */
        "    ld.param.u32 %r3,  [ka+60];\n"  /* D */
        "    ld.param.u32 %r4,  [ka+64];\n"  /* split_k */
        "    ld.param.f32 %f0,  [ka+68];\n"  /* sm_scale */);
    if (!is_s2) {
        ops_sb_puts(&s,
            "    mov.u32 %r5, %ctaid.x; mov.u32 %r6, %ctaid.y; mov.u32 %r7, %tid.x;\n"
            "    div.u32 %r8, %r0, %r1; div.u32 %r8, %r6, %r8;\n" /* hkv */
            "    add.u32 %r9, %r2, %r4; sub.u32 %r9, %r9, 1; div.u32 %r9, %r9, %r4;\n" /* chunk */
            "    mul.lo.u32 %r10, %r5, %r9; add.u32 %r11, %r10, %r9; min.u32 %r11, %r11, %r2;\n"
            "    mul.lo.u32 %r12, %r6, %r3;\n"
            "    mul.lo.u32 %r13, %r8, %r2; mul.lo.u32 %r13, %r13, %r3;\n"
            "    mov.f32 %f1, 0Fff7fffff; mov.f32 %f2, 0F00000000; mov.f32 %f3, 0F00000000;\n"
            "    mov.u32 %r14, %r10;\n"
            "$Lsl:\n"
            "    setp.ge.u32 %p0, %r14, %r11; @%p0 bra $Lsld;\n"
            "    mov.f32 %f4, 0F00000000; mov.u32 %r15, %r7;\n"
            "$Ldl:\n"
            "    setp.ge.u32 %p0, %r15, %r3; @%p0 bra $Ldld;\n"
            "    add.u32 %r16, %r12, %r15; mad.lo.u32 %r17, %r14, %r3, %r13; add.u32 %r17, %r17, %r15;\n"
            "    mad.wide.u32 %rd6, %r16, 4, %rd0; ld.global.f32 %f5, [%rd6];\n"
            "    mad.wide.u32 %rd7, %r17, 4, %rd1; ld.global.f32 %f6, [%rd7];\n"
            "    fma.rn.f32 %f4, %f5, %f6, %f4; add.u32 %r15, %r15, 64; bra $Ldl;\n"
            "$Ldld:\n");
        ops_nv_emit_wg64_sum_f32(&s, "%f4", "gqa1");
        ops_sb_puts(&s,
            "    mul.f32 %f4, %f4, %f0; max.f32 %f7, %f1, %f4;\n"
            "    sub.f32 %f8, %f1, %f7; mul.f32 %f8, %f8, 0F3fb8aa3b; ex2.approx.f32 %f8, %f8;\n"
            "    sub.f32 %f9, %f4, %f7; mul.f32 %f9, %f9, 0F3fb8aa3b; ex2.approx.f32 %f9, %f9;\n"
            "    fma.rn.f32 %f2, %f2, %f8, %f9; mov.f32 %f1, %f7; mul.f32 %f3, %f3, %f8;\n"
            "    setp.ge.u32 %p0, %r7, %r3; @%p0 bra $Lsn;\n"
            "    mad.lo.u32 %r17, %r14, %r3, %r13; add.u32 %r17, %r17, %r7;\n"
            "    mad.wide.u32 %rd8, %r17, 4, %rd2; ld.global.f32 %f10, [%rd8]; fma.rn.f32 %f3, %f9, %f10, %f3;\n"
            "$Lsn:\n    add.u32 %r14, %r14, 1; bra $Lsl;\n"
            "$Lsld:\n"
            "    mad.lo.u32 %r16, %r6, %r4, %r5;\n"
            "    setp.ge.u32 %p0, %r7, %r3; @%p0 bra $Llse;\n"
            "    rcp.approx.f32 %f11, %f2; mul.f32 %f3, %f3, %f11;\n"
            "    mad.lo.u32 %r17, %r16, %r3, %r7; mad.wide.u32 %rd8, %r17, 4, %rd3; st.global.f32 [%rd8], %f3;\n"
            "$Llse:\n"
            "    setp.ne.u32 %p0, %r7, 0; @%p0 bra $Ldone;\n"
            "    lg2.approx.f32 %f11, %f2; mul.f32 %f11, %f11, 0F3f317218; add.f32 %f11, %f11, %f1;\n"
            "    mad.wide.u32 %rd9, %r16, 4, %rd4; st.global.f32 [%rd9], %f11;\n");
    } else {
        ops_sb_puts(&s,
            "    mov.u32 %r5, %ctaid.x; mov.u32 %r6, %tid.x;\n"
            "    setp.ge.u32 %p0, %r6, %r3; @%p0 bra $Ldone;\n"
            "    mov.f32 %f1, 0Fff7fffff; mov.u32 %r7, 0;\n"
            "$Lm:\n"
            "    setp.ge.u32 %p0, %r7, %r4; @%p0 bra $Lmd;\n"
            "    mad.lo.u32 %r8, %r5, %r4, %r7; mad.wide.u32 %rd6, %r8, 4, %rd4; ld.global.f32 %f2, [%rd6];\n"
            "    max.f32 %f1, %f1, %f2; add.u32 %r7, %r7, 1; bra $Lm;\n"
            "$Lmd:\n"
            "    mov.f32 %f3, 0F00000000; mov.f32 %f4, 0F00000000; mov.u32 %r7, 0;\n"
            "$Ls:\n"
            "    setp.ge.u32 %p0, %r7, %r4; @%p0 bra $Lsd;\n"
            "    mad.lo.u32 %r8, %r5, %r4, %r7; mad.wide.u32 %rd6, %r8, 4, %rd4; ld.global.f32 %f2, [%rd6];\n"
            "    sub.f32 %f5, %f2, %f1; mul.f32 %f5, %f5, 0F3fb8aa3b; ex2.approx.f32 %f5, %f5;\n"
            "    mad.lo.u32 %r9, %r8, %r3, %r6; mad.wide.u32 %rd7, %r9, 4, %rd3; ld.global.f32 %f6, [%rd7];\n"
            "    fma.rn.f32 %f3, %f5, %f6, %f3; add.f32 %f4, %f4, %f5; add.u32 %r7, %r7, 1; bra $Ls;\n"
            "$Lsd:\n"
            "    rcp.approx.f32 %f7, %f4; mul.f32 %f3, %f3, %f7;\n"
            "    mad.lo.u32 %r10, %r5, %r3, %r6; mad.wide.u32 %rd8, %r10, 4, %rd5; st.global.f32 [%rd8], %f3;\n");
    }
    ops_sb_puts(&s, "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

const char *ops_nv_qat_rlvr_kernel_src(enum kiln_ops_kid kid, char **owned_out) {
    *owned_out = NULL;
    char *s = NULL;
    switch (kid) {
    case OPS_KID_HADAMARD_FHT:    s = gen_nv_hadamard_fht(); break;
    case OPS_KID_QUEST_GSQ_FWD:   s = gen_nv_quest_gsq(0); break;
    case OPS_KID_QUEST_GSQ_BWD:   s = gen_nv_quest_gsq(1); break;
    case OPS_KID_REPACK_BF16_Q4:  s = gen_nv_repack_q4(); break;
    case OPS_KID_REPACK_BF16_FP8: s = gen_nv_repack_fp8(); break;
    case OPS_KID_CISPO_LSE:       s = gen_nv_cispo(0); break;
    case OPS_KID_CISPO_DHIDDEN:   s = gen_nv_cispo(1); break;
    case OPS_KID_DECODE_Q4_GEMV:  s = gen_nv_decode_q4_gemv(0); break;
    case OPS_KID_DECODE_FFN_Q4:   s = gen_nv_decode_q4_gemv(1); break;
    case OPS_KID_DECODE_GQA_S1:   s = gen_nv_decode_gqa(0); break;
    case OPS_KID_DECODE_GQA_S2:   s = gen_nv_decode_gqa(1); break;
    default: return NULL;
    }
    *owned_out = s;
    return s;
}
