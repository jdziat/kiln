/* SPDX-License-Identifier: MIT */
/* libkiln_ops NVIDIA Blackwell (sm_121a) PTX 8.8 Module 1:
 * Dense BF16 (general + Tensor Core mma.sync.m16n8k16), Dense FP8 (general +
 * Blackwell Tensor Core fast paths), GPU 2:4 FP8 Pruner, 2:4 Sparse FP8 GEMM,
 * Zero-CPU-Sync MoE Planner, Grouped MoE + Fused LoRA, Combine & Bwd kernels. */
#include "ops_nv_common.h"

#include <stdlib.h>

static char *gen_nv_gemm_bf16_gen(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_gemm_bf16_gen", 64u, 256u);
    ops_sb_puts(&s,
        "    .reg .pred %p<6>, %p_rt0;\n"
        "    .reg .b16  %h<4>;\n"
        "    .reg .u32  %r<24>, %r_rt<3>;\n"
        "    .reg .u64  %rd<12>;\n"
        "    .reg .f32  %f<10>, %f_rt0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* a_va */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* b_va */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* c_va */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* bias_va */
        "    ld.param.u32 %r0,  [ka+32];\n"  /* M */
        "    ld.param.u32 %r1,  [ka+36];\n"  /* N */
        "    ld.param.u32 %r2,  [ka+40];\n"  /* K */
        "    ld.param.u32 %r3,  [ka+44];\n"  /* flags */
        "    ld.param.f32 %f0,  [ka+48];\n"  /* alpha */
        "    ld.param.f32 %f1,  [ka+52];\n"  /* beta */
        "    mov.u32 %r4, %tid.x;\n"
        "    shr.u32 %r5, %r4, 4;\n"
        "    and.b32 %r6, %r4, 15;\n"
        "    mov.u32 %r7, %ctaid.y; shl.b32 %r7, %r7, 4; add.u32 %r5, %r5, %r7;\n" /* row */
        "    mov.u32 %r8, %ctaid.x; shl.b32 %r8, %r8, 4; add.u32 %r6, %r6, %r8;\n" /* col */
        "    setp.ge.u32 %p0, %r5, %r0; @%p0 bra $Ldone;\n"
        "    setp.ge.u32 %p0, %r6, %r1; @%p0 bra $Ldone;\n"
        "    and.b32 %r9,  %r3, 1;\n"  /* trans_a */
        "    and.b32 %r10, %r3, 2;\n"  /* trans_b */
        "    mov.f32 %f2, 0F00000000;\n"
        "    mov.u32 %r11, 0;\n"       /* k */
        "$Lkloop:\n"
        "    setp.ge.u32 %p0, %r11, %r2; @%p0 bra $Lkdone;\n"
        "    setp.ne.u32 %p1, %r9, 0;\n"
        "    @%p1 bra $Lta;\n"
        "    mad.lo.u32 %r12, %r5, %r2, %r11; bra $Lta_d;\n"
        "$Lta:\n"
        "    mad.lo.u32 %r12, %r11, %r0, %r5;\n"
        "$Lta_d:\n"
        "    mad.wide.u32 %rd4, %r12, 2, %rd0;\n"
        "    ld.global.u16 %h0, [%rd4];\n"
        "    cvt.u32.u16 %r13, %h0; shl.b32 %r13, %r13, 16; mov.b32 %f3, %r13;\n"
        "    setp.ne.u32 %p1, %r10, 0;\n"
        "    @%p1 bra $Ltb;\n"
        "    mad.lo.u32 %r14, %r11, %r1, %r6; bra $Ltb_d;\n"
        "$Ltb:\n"
        "    mad.lo.u32 %r14, %r6, %r2, %r11;\n"
        "$Ltb_d:\n"
        "    mad.wide.u32 %rd5, %r14, 2, %rd1;\n"
        "    ld.global.u16 %h1, [%rd5];\n"
        "    cvt.u32.u16 %r15, %h1; shl.b32 %r15, %r15, 16; mov.b32 %f4, %r15;\n"
        "    fma.rn.f32 %f2, %f3, %f4, %f2;\n"
        "    add.u32 %r11, %r11, 1;\n"
        "    bra $Lkloop;\n"
        "$Lkdone:\n"
        "    mul.f32 %f2, %f2, %f0;\n"
        "    mad.lo.u32 %r16, %r5, %r1, %r6;\n"
        "    and.b32 %r17, %r3, 4;\n" /* out_bf16 */
        "    setp.ne.u32 %p2, %r17, 0;\n"
        "    setp.ne.f32 %p3, %f1, 0F00000000;\n"
        "    @!%p3 bra $Lnbeta;\n"
        "    @%p2 bra $Lldc_bf;\n"
        "    mad.wide.u32 %rd6, %r16, 4, %rd2; ld.global.f32 %f5, [%rd6]; bra $Ladd_b;\n"
        "$Lldc_bf:\n"
        "    mad.wide.u32 %rd6, %r16, 2, %rd2; ld.global.u16 %h2, [%rd6];\n"
        "    cvt.u32.u16 %r18, %h2; shl.b32 %r18, %r18, 16; mov.b32 %f5, %r18;\n"
        "$Ladd_b:\n"
        "    fma.rn.f32 %f2, %f1, %f5, %f2;\n"
        "$Lnbeta:\n"
        "    and.b32 %r19, %r3, 64;\n" /* has_bias */
        "    setp.eq.u32 %p3, %r19, 0; @%p3 bra $Lnbias;\n"
        "    mad.wide.u32 %rd7, %r6, 4, %rd3; ld.global.f32 %f6, [%rd7];\n"
        "    add.f32 %f2, %f2, %f6;\n"
        "$Lnbias:\n"
        "    shr.u32 %r20, %r3, 4; and.b32 %r20, %r20, 3;\n");
    ops_nv_emit_epilogue(&s, "%f2", "%r20", "bf16");
    ops_sb_puts(&s,
        "    @%p2 bra $Lst_bf;\n"
        "    mad.wide.u32 %rd6, %r16, 4, %rd2; st.global.f32 [%rd6], %f2; bra $Ldone;\n"
        "$Lst_bf:\n"
        "    cvt.rn.bf16.f32 %h3, %f2;\n"
        "    mad.wide.u32 %rd6, %r16, 2, %rd2; st.global.u16 [%rd6], %h3;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

/* 64x64 BF16 GEMM tile per block (256 threads = 8 warps, each warp covers 16x32
 * via Blackwell Tensor Core mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32). */
static char *gen_nv_gemm_bf16_mma(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_gemm_bf16_mfma", 64u, 256u);
    ops_sb_puts(&s,
        "    .shared .align 16 .b8 sh_a[2048];\n" /* 64 x 16 bf16 */
        "    .shared .align 16 .b8 sh_b[2048];\n" /* 64 x 16 bf16 (B^T: N x K) */
        "    .reg .pred %p<6>, %p_rt0;\n"
        "    .reg .b16  %h<4>;\n"
        "    .reg .b32  %b<6>;\n"
        "    .reg .u32  %r<32>, %r_rt<3>;\n"
        "    .reg .u64  %rd<12>;\n"
        "    .reg .f32  %f<24>, %f_rt0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"
        "    ld.param.u64 %rd1, [ka+8];\n"
        "    ld.param.u64 %rd2, [ka+16];\n"
        "    ld.param.u64 %rd3, [ka+24];\n"
        "    ld.param.u32 %r0,  [ka+32];\n"  /* M */
        "    ld.param.u32 %r1,  [ka+36];\n"  /* N */
        "    ld.param.u32 %r2,  [ka+40];\n"  /* K */
        "    ld.param.u32 %r3,  [ka+44];\n"  /* flags */
        "    ld.param.f32 %f0,  [ka+48];\n"  /* alpha */
        "    ld.param.f32 %f1,  [ka+52];\n"  /* beta */
        "    mov.u32 %r4, %tid.x;\n"
        "    shr.u32 %r5, %r4, 5;\n"         /* warp 0..7 */
        "    and.b32 %r6, %r4, 31;\n"        /* lane 0..31 */
        "    shr.u32 %r7, %r5, 1;\n"         /* wm 0..3 -> row_off = wm*16 */
        "    and.b32 %r8, %r5, 1;\n"         /* wn 0..1 -> col_off = wn*32 */
        "    shl.b32 %r7, %r7, 4;\n"
        "    shl.b32 %r8, %r8, 5;\n"
        "    mov.u32 %r9,  %ctaid.y; shl.b32 %r9,  %r9,  6;\n" /* tile_m */
        "    mov.u32 %r10, %ctaid.x; shl.b32 %r10, %r10, 6;\n" /* tile_n */
        "    mov.f32 %f4,  0F00000000; mov.f32 %f5,  0F00000000; mov.f32 %f6,  0F00000000; mov.f32 %f7,  0F00000000;\n"
        "    mov.f32 %f8,  0F00000000; mov.f32 %f9,  0F00000000; mov.f32 %f10, 0F00000000; mov.f32 %f11, 0F00000000;\n"
        "    mov.f32 %f12, 0F00000000; mov.f32 %f13, 0F00000000; mov.f32 %f14, 0F00000000; mov.f32 %f15, 0F00000000;\n"
        "    mov.f32 %f16, 0F00000000; mov.f32 %f17, 0F00000000; mov.f32 %f18, 0F00000000; mov.f32 %f19, 0F00000000;\n"
        "    mov.u32 %r11, 0;\n" /* k0 = 0, step 16 */
        "$Lk16:\n"
        "    setp.ge.u32 %p0, %r11, %r2; @%p0 bra $Lkdone;\n"
        "    /* Cooperative load: 256 threads x 4 bf16 (64 bits) = 1024 bf16 = 64x16 tile */\n"
        "    shr.u32 %r12, %r4, 2;\n"        /* local row 0..63 */
        "    and.b32 %r13, %r4, 3; shl.b32 %r13, %r13, 2;\n" /* local k 0,4,8,12 */
        "    add.u32 %r14, %r9, %r12;\n"     /* global row for A */
        "    add.u32 %r15, %r11, %r13;\n"    /* global k */
        "    mad.lo.u32 %r16, %r14, %r2, %r15;\n"
        "    mad.wide.u32 %rd4, %r16, 2, %rd0;\n"
        "    ld.global.u64 %rd5, [%rd4];\n"
        "    shl.b32 %r17, %r12, 5; add.u32 %r17, %r17, %r13; add.u32 %r17, %r17, %r13;\n"
        "    mov.u64 %rd6, sh_a; cvt.u64.u32 %rd7, %r17; add.u64 %rd6, %rd6, %rd7;\n"
        "    st.shared.u64 [%rd6], %rd5;\n"
        "    /* Load B^T [tile_n + r12, k0 + r13..+3] */\n"
        "    add.u32 %r14, %r10, %r12;\n"
        "    mad.lo.u32 %r16, %r14, %r2, %r15;\n"
        "    mad.wide.u32 %rd4, %r16, 2, %rd1;\n"
        "    ld.global.u64 %rd5, [%rd4];\n"
        "    mov.u64 %rd6, sh_b; add.u64 %rd6, %rd6, %rd7;\n"
        "    st.shared.u64 [%rd6], %rd5;\n"
        "    bar.sync 0;\n"
        "    /* Load A 16x16 fragment for this warp's wm */\n"
        "    shr.u32 %r18, %r6, 2;\n"        /* grp 0..7 */
        "    and.b32 %r19, %r6, 3; shl.b32 %r19, %r19, 2;\n" /* k_byte = tid*4 */
        "    add.u32 %r20, %r7, %r18; shl.b32 %r20, %r20, 5; add.u32 %r20, %r20, %r19;\n"
        "    mov.u64 %rd6, sh_a; cvt.u64.u32 %rd7, %r20; add.u64 %rd6, %rd6, %rd7;\n"
        "    ld.shared.b32 %b0, [%rd6];     ld.shared.b32 %b1, [%rd6+256];\n"
        "    ld.shared.b32 %b2, [%rd6+16];  ld.shared.b32 %b3, [%rd6+272];\n"
        "    /* 4x mma.sync.aligned.m16n8k16 across wn*32 + {0,8,16,24} */\n"
        "    add.u32 %r20, %r8, %r18; shl.b32 %r20, %r20, 5; add.u32 %r20, %r20, %r19;\n"
        "    mov.u64 %rd6, sh_b; cvt.u64.u32 %rd7, %r20; add.u64 %rd6, %rd6, %rd7;\n"
        "    ld.shared.b32 %b4, [%rd6]; ld.shared.b32 %b5, [%rd6+16];\n"
        "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%f4,%f5,%f6,%f7},{%b0,%b1,%b2,%b3},{%b4,%b5},{%f4,%f5,%f6,%f7};\n"
        "    ld.shared.b32 %b4, [%rd6+256]; ld.shared.b32 %b5, [%rd6+272];\n"
        "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%f8,%f9,%f10,%f11},{%b0,%b1,%b2,%b3},{%b4,%b5},{%f8,%f9,%f10,%f11};\n"
        "    ld.shared.b32 %b4, [%rd6+512]; ld.shared.b32 %b5, [%rd6+528];\n"
        "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%f12,%f13,%f14,%f15},{%b0,%b1,%b2,%b3},{%b4,%b5},{%f12,%f13,%f14,%f15};\n"
        "    ld.shared.b32 %b4, [%rd6+768]; ld.shared.b32 %b5, [%rd6+784];\n"
        "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%f16,%f17,%f18,%f19},{%b0,%b1,%b2,%b3},{%b4,%b5},{%f16,%f17,%f18,%f19};\n"
        "    bar.sync 0;\n"
        "    add.u32 %r11, %r11, 16;\n"
        "    bra $Lk16;\n"
        "$Lkdone:\n"
        "    /* Store 16x32 accumulators per warp (rows: tile_m+wm+grp/+8, cols: tile_n+wn+tid*2+{0,1,8,9,16,17,24,25}) */\n"
        "    shr.u32 %r18, %r6, 2;\n"
        "    and.b32 %r19, %r6, 3; shl.b32 %r19, %r19, 1;\n"
        "    add.u32 %r20, %r9, %r7; add.u32 %r20, %r20, %r18;\n" /* row0 */
        "    add.u32 %r21, %r10, %r8; add.u32 %r21, %r21, %r19;\n" /* col0 */
        "    and.b32 %r27, %r3, 4; setp.ne.u32 %p2, %r27, 0;\n");
    /* Emit compact store for each of the 4 16x8 sub-tiles */
    static const unsigned col_offs[4] = { 0u, 8u, 16u, 24u };
    for (int t = 0; t < 4; ++t) {
        int fbase = 4 + t * 4;
        ops_sb_add(&s,
            "    mul.f32 %%f%d, %%f%d, %%f0; mul.f32 %%f%d, %%f%d, %%f0;\n"
            "    mul.f32 %%f%d, %%f%d, %%f0; mul.f32 %%f%d, %%f%d, %%f0;\n"
            "    add.u32 %%r22, %%r21, %u;\n"
            "    mad.lo.u32 %%r23, %%r20, %%r1, %%r22;\n"
            "    add.u32 %%r24, %%r20, 8; mad.lo.u32 %%r24, %%r24, %%r1, %%r22;\n"
            "    @%%p2 bra $Lsb%d;\n"
            "    mad.wide.u32 %%rd8, %%r23, 4, %%rd2; st.global.f32 [%%rd8], %%f%d; st.global.f32 [%%rd8+4], %%f%d;\n"
            "    mad.wide.u32 %%rd9, %%r24, 4, %%rd2; st.global.f32 [%%rd9], %%f%d; st.global.f32 [%%rd9+4], %%f%d;\n"
            "    bra $Lsd%d;\n"
            "$Lsb%d:\n"
            "    mad.wide.u32 %%rd8, %%r23, 2, %%rd2;\n"
            "    cvt.rn.bf16.f32 %%h0, %%f%d; st.global.u16 [%%rd8], %%h0;\n"
            "    cvt.rn.bf16.f32 %%h1, %%f%d; st.global.u16 [%%rd8+2], %%h1;\n"
            "    mad.wide.u32 %%rd9, %%r24, 2, %%rd2;\n"
            "    cvt.rn.bf16.f32 %%h2, %%f%d; st.global.u16 [%%rd9], %%h2;\n"
            "    cvt.rn.bf16.f32 %%h3, %%f%d; st.global.u16 [%%rd9+2], %%h3;\n"
            "$Lsd%d:\n",
            fbase, fbase, fbase + 1, fbase + 1, fbase + 2, fbase + 2, fbase + 3, fbase + 3,
            col_offs[t], t, fbase, fbase + 1, fbase + 2, fbase + 3, t,
            t, fbase, fbase + 1, fbase + 2, fbase + 3, t);
    }
    ops_sb_puts(&s, "    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

/* FP8 GEMM (general 16x16 & fast 256x256 tiled — supports F32, BF16, Bias+SiLU) */
static char *gen_nv_gemm_fp8(const char *name, int is_fast, int force_bs, int force_f32) {
    struct ops_sb s = {0};
    unsigned wg = is_fast ? 512u : 256u;
    ops_nv_ptx_header(&s, name, 64u, wg);
    ops_sb_puts(&s,
        "    .reg .pred %p<6>, %p_rt0;\n"
        "    .reg .b16  %h<2>;\n"
        "    .reg .u32  %r<24>, %r_rt<3>;\n"
        "    .reg .u64  %rd<10>;\n"
        "    .reg .f32  %f<10>, %f_rt0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* a_va */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* b_va (N x K row-major) */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* c_va */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* bias_va */
        "    ld.param.u32 %r0,  [ka+32];\n"  /* M */
        "    ld.param.u32 %r1,  [ka+36];\n"  /* N */
        "    ld.param.u32 %r2,  [ka+40];\n"  /* K */
        "    ld.param.f32 %f0,  [ka+44];\n"  /* scale_ab */
        "    ld.param.u32 %r3,  [ka+48];\n"  /* flags */
        "    mov.u32 %r4, %tid.x;\n");
    if (is_fast) {
        /* 256x256 block output tile covered by 512 threads (each thread loops 128 elems: 16 rows x 8 cols) */
        ops_sb_puts(&s,
            "    mov.u32 %r5, %ctaid.y; shl.b32 %r5, %r5, 8;\n" /* m0 */
            "    mov.u32 %r6, %ctaid.x; shl.b32 %r6, %r6, 8;\n" /* n0 */
            "    mov.u32 %r14, 0;\n"
            "$Ltile_loop:\n"
            "    setp.ge.u32 %p0, %r14, 128; @%p0 bra $Ldone;\n"
            "    shl.b32 %r15, %r14, 9; add.u32 %r15, %r15, %r4;\n" /* flat 0..65535 */
            "    shr.u32 %r7, %r15, 8; add.u32 %r7, %r7, %r5;\n"   /* row */
            "    and.b32 %r8, %r15, 255; add.u32 %r8, %r8, %r6;\n" /* col */);
    } else {
        ops_sb_puts(&s,
            "    shr.u32 %r7, %r4, 4; mov.u32 %r5, %ctaid.y; shl.b32 %r5, %r5, 4; add.u32 %r7, %r7, %r5;\n"
            "    and.b32 %r8, %r4, 15; mov.u32 %r6, %ctaid.x; shl.b32 %r6, %r6, 4; add.u32 %r8, %r8, %r6;\n"
            "    setp.ge.u32 %p0, %r7, %r0; @%p0 bra $Ldone;\n"
            "    setp.ge.u32 %p0, %r8, %r1; @%p0 bra $Ldone;\n");
    }
    ops_sb_puts(&s,
        "    mov.f32 %f2, 0F00000000;\n"
        "    mov.u32 %r9, 0;\n"
        "$Lkloop:\n"
        "    setp.ge.u32 %p1, %r9, %r2; @%p1 bra $Lkdone;\n"
        "    mad.lo.u32 %r10, %r7, %r2, %r9;\n"
        "    cvt.u64.u32 %rd4, %r10; add.u64 %rd4, %rd0, %rd4;\n"
        "    ld.global.u8 %r11, [%rd4];\n");
    ops_nv_emit_decode_fp8_e4m3fnuz(&s, "%r11", "%f3");
    ops_sb_puts(&s,
        "    mad.lo.u32 %r12, %r8, %r2, %r9;\n"
        "    cvt.u64.u32 %rd5, %r12; add.u64 %rd5, %rd1, %rd5;\n"
        "    ld.global.u8 %r13, [%rd5];\n");
    ops_nv_emit_decode_fp8_e4m3fnuz(&s, "%r13", "%f4");
    ops_sb_puts(&s,
        "    fma.rn.f32 %f2, %f3, %f4, %f2;\n"
        "    add.u32 %r9, %r9, 1;\n"
        "    bra $Lkloop;\n"
        "$Lkdone:\n"
        "    mul.f32 %f2, %f2, %f0;\n"
        "    and.b32 %r16, %r3, 64;\n"
        "    setp.eq.u32 %p2, %r16, 0; @%p2 bra $Lnbias;\n"
        "    mad.wide.u32 %rd6, %r8, 4, %rd3; ld.global.f32 %f5, [%rd6];\n"
        "    add.f32 %f2, %f2, %f5;\n"
        "$Lnbias:\n");
    if (force_bs) {
        ops_sb_puts(&s, "    mov.u32 %r17, 2;\n");
    } else {
        ops_sb_puts(&s, "    shr.u32 %r17, %r3, 4; and.b32 %r17, %r17, 3;\n");
    }
    ops_nv_emit_epilogue(&s, "%f2", "%r17", "fp8");
    ops_sb_puts(&s, "    mad.lo.u32 %r18, %r7, %r1, %r8;\n");
    if (force_f32) {
        ops_sb_puts(&s, "    mad.wide.u32 %rd7, %r18, 4, %rd2; st.global.f32 [%rd7], %f2;\n");
    } else {
        ops_sb_puts(&s,
            "    and.b32 %r19, %r3, 4; setp.ne.u32 %p3, %r19, 0;\n"
            "    @%p3 bra $Lst_bf;\n"
            "    mad.wide.u32 %rd7, %r18, 4, %rd2; st.global.f32 [%rd7], %f2; bra $Lst_d;\n"
            "$Lst_bf:\n"
            "    cvt.rn.bf16.f32 %h0, %f2; mad.wide.u32 %rd7, %r18, 2, %rd2; st.global.u16 [%rd7], %h0;\n"
            "$Lst_d:\n");
    }
    if (is_fast) {
        ops_sb_puts(&s, "    add.u32 %r14, %r14, 1; bra $Ltile_loop;\n");
    }
    ops_sb_puts(&s, "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_prune_2to4_fp8(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_prune_2to4_fp8", 40u, 256u);
    ops_sb_puts(&s,
        "    .reg .pred %p<6>, %p_rt0;\n"
        "    .reg .b16  %h<4>;\n"
        "    .reg .u32  %r<28>, %r_rt<3>;\n"
        "    .reg .u64  %rd<8>;\n"
        "    .reg .f32  %f<12>, %f_rt0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* src_va */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* dst_vals_va */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* dst_meta_va */
        "    ld.param.u32 %r0,  [ka+24];\n"  /* rows */
        "    ld.param.u32 %r1,  [ka+28];\n"  /* cols */
        "    ld.param.u32 %r2,  [ka+32];\n"  /* is_bf16 */
        "    ld.param.f32 %f0,  [ka+36];\n"  /* inv_scale */
        "    shr.u32 %r3, %r1, 2; mul.lo.u32 %r4, %r0, %r3;\n" /* total_groups */
        "    mov.u32 %r5, %ctaid.x; shl.b32 %r5, %r5, 8; mov.u32 %r6, %tid.x; add.u32 %r5, %r5, %r6;\n" /* g */
        "    setp.ge.u32 %p0, %r5, %r4; @%p0 bra $Ldone;\n"
        "    /* Load 4 elements for group g -> %f1..%f4 */\n"
        "    shl.b32 %r7, %r5, 2;\n"
        "    setp.ne.u32 %p1, %r2, 0; @%p1 bra $Lbf;\n"
        "    cvt.u64.u32 %rd3, %r7; add.u64 %rd3, %rd0, %rd3;\n"
        "    ld.global.u8 %r8,  [%rd3+0]; ld.global.u8 %r9,  [%rd3+1];\n"
        "    ld.global.u8 %r10, [%rd3+2]; ld.global.u8 %r11, [%rd3+3];\n");
    ops_nv_emit_decode_fp8_e4m3fnuz(&s, "%r8", "%f1");
    ops_nv_emit_decode_fp8_e4m3fnuz(&s, "%r9", "%f2");
    ops_nv_emit_decode_fp8_e4m3fnuz(&s, "%r10", "%f3");
    ops_nv_emit_decode_fp8_e4m3fnuz(&s, "%r11", "%f4");
    ops_sb_puts(&s,
        "    bra $Lfind2;\n"
        "$Lbf:\n"
        "    mad.wide.u32 %rd3, %r7, 2, %rd0;\n"
        "    ld.global.u16 %h0, [%rd3+0]; cvt.u32.u16 %r8,  %h0; shl.b32 %r8,  %r8,  16; mov.b32 %f1, %r8;\n"
        "    ld.global.u16 %h1, [%rd3+2]; cvt.u32.u16 %r9,  %h1; shl.b32 %r9,  %r9,  16; mov.b32 %f2, %r9;\n"
        "    ld.global.u16 %h2, [%rd3+4]; cvt.u32.u16 %r10, %h2; shl.b32 %r10, %r10, 16; mov.b32 %f3, %r10;\n"
        "    ld.global.u16 %h3, [%rd3+6]; cvt.u32.u16 %r11, %h3; shl.b32 %r11, %r11, 16; mov.b32 %f4, %r11;\n"
        "$Lfind2:\n"
        "    abs.f32 %f5, %f1; abs.f32 %f6, %f2; abs.f32 %f7, %f3; abs.f32 %f8, %f4;\n"
        "    /* Top-2 indices i0 < i1 in 0..3 */\n"
        "    mov.u32 %r12, 0; mov.u32 %r13, 1;\n"
        "    setp.gt.f32 %p2, %f7, %f5; @%p2 mov.u32 %r12, 2;\n"
        "    setp.gt.f32 %p2, %f8, %f6; @%p2 mov.u32 %r13, 3;\n"
        "    /* Pack 4-bit nibble (i0 | i1<<2) into meta word via warp shuffle */\n"
        "    shl.b32 %r14, %r13, 2; or.b32 %r14, %r14, %r12;\n"
        "    and.b32 %r15, %r5, 7; shl.b32 %r16, %r15, 2; shl.b32 %r17, %r14, %r16;\n"
        "    shfl.sync.bfly.b32 %r18, %r17, 1, 0x1f, 0xffffffff; or.b32 %r17, %r17, %r18;\n"
        "    shfl.sync.bfly.b32 %r18, %r17, 2, 0x1f, 0xffffffff; or.b32 %r17, %r17, %r18;\n"
        "    shfl.sync.bfly.b32 %r18, %r17, 4, 0x1f, 0xffffffff; or.b32 %r17, %r17, %r18;\n"
        "    setp.ne.u32 %p3, %r15, 0; @%p3 bra $Lsvals;\n"
        "    shr.u32 %r19, %r5, 3; mad.wide.u32 %rd4, %r19, 4, %rd2;\n"
        "    st.global.u32 [%rd4], %r17;\n"
        "$Lsvals:\n"
        "    shl.b32 %r20, %r5, 1; cvt.u64.u32 %rd5, %r20; add.u64 %rd5, %rd1, %rd5;\n"
        "    st.global.u8 [%rd5+0], %r8; st.global.u8 [%rd5+1], %r9;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_gemm_sparse_fp8(const char *name, int is_fast, int force_bs, int force_f32) {
    struct ops_sb s = {0};
    unsigned wg = is_fast ? 512u : 256u;
    ops_nv_ptx_header(&s, name, 72u, wg);
    ops_sb_puts(&s,
        "    .reg .pred %p<6>, %p_rt0;\n"
        "    .reg .b16  %h<2>;\n"
        "    .reg .u32  %r<28>, %r_rt<3>;\n"
        "    .reg .u64  %rd<12>;\n"
        "    .reg .f32  %f<10>, %f_rt0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* a_va */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* b_comp_va (N x K/2) */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* c_va */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* bias_va */
        "    ld.param.u64 %rd4, [ka+32];\n"  /* meta_va */
        "    ld.param.u32 %r0,  [ka+40];\n"  /* M */
        "    ld.param.u32 %r1,  [ka+44];\n"  /* N */
        "    ld.param.u32 %r2,  [ka+48];\n"  /* K */
        "    ld.param.f32 %f0,  [ka+52];\n"  /* scale_ab */
        "    ld.param.u32 %r3,  [ka+56];\n"  /* flags */
        "    mov.u32 %r4, %tid.x;\n");
    if (is_fast) {
        ops_sb_puts(&s,
            "    mov.u32 %r5, %ctaid.y; shl.b32 %r5, %r5, 8;\n"
            "    mov.u32 %r6, %ctaid.x; shl.b32 %r6, %r6, 8;\n"
            "    mov.u32 %r14, 0;\n"
            "$Ltile:\n"
            "    setp.ge.u32 %p0, %r14, 128; @%p0 bra $Ldone;\n"
            "    shl.b32 %r15, %r14, 9; add.u32 %r15, %r15, %r4;\n"
            "    shr.u32 %r7, %r15, 8; add.u32 %r7, %r7, %r5;\n"
            "    and.b32 %r8, %r15, 255; add.u32 %r8, %r8, %r6;\n");
    } else {
        ops_sb_puts(&s,
            "    shr.u32 %r7, %r4, 4; mov.u32 %r5, %ctaid.y; shl.b32 %r5, %r5, 4; add.u32 %r7, %r7, %r5;\n"
            "    and.b32 %r8, %r4, 15; mov.u32 %r6, %ctaid.x; shl.b32 %r6, %r6, 4; add.u32 %r8, %r8, %r6;\n"
            "    setp.ge.u32 %p0, %r7, %r0; @%p0 bra $Ldone;\n"
            "    setp.ge.u32 %p0, %r8, %r1; @%p0 bra $Ldone;\n");
    }
    ops_sb_puts(&s,
        "    mov.f32 %f2, 0F00000000;\n"
        "    shr.u32 %r20, %r2, 2;\n" /* k_groups = K / 4 */
        "    mov.u32 %r9, 0;\n"       /* g = 0..k_groups-1 */
        "$Lgloop:\n"
        "    setp.ge.u32 %p1, %r9, %r20; @%p1 bra $Lgdone;\n"
        "    mad.lo.u32 %r10, %r8, %r20, %r9;\n" /* global group index */
        "    shr.u32 %r11, %r10, 3; mad.wide.u32 %rd5, %r11, 4, %rd4; ld.global.u32 %r12, [%rd5];\n"
        "    and.b32 %r13, %r10, 7; shl.b32 %r13, %r13, 2; shr.u32 %r12, %r12, %r13;\n"
        "    and.b32 %r21, %r12, 3;\n"                /* i0 */
        "    shr.u32 %r22, %r12, 2; and.b32 %r22, %r22, 3;\n" /* i1 */
        "    shl.b32 %r23, %r10, 1; cvt.u64.u32 %rd6, %r23; add.u64 %rd6, %rd1, %rd6;\n"
        "    ld.global.u8 %r24, [%rd6+0]; ld.global.u8 %r25, [%rd6+1];\n"
        "    shl.b32 %r26, %r9, 2;\n" /* k_base = g * 4 */
        "    add.u32 %r27, %r26, %r21; mad.lo.u32 %r27, %r7, %r2, %r27;\n"
        "    cvt.u64.u32 %rd7, %r27; add.u64 %rd7, %rd0, %rd7; ld.global.u8 %r21, [%rd7];\n");
    ops_nv_emit_decode_fp8_e4m3fnuz(&s, "%r21", "%f3");
    ops_nv_emit_decode_fp8_e4m3fnuz(&s, "%r24", "%f4");
    ops_sb_puts(&s,
        "    fma.rn.f32 %f2, %f3, %f4, %f2;\n"
        "    add.u32 %r27, %r26, %r22; mad.lo.u32 %r27, %r7, %r2, %r27;\n"
        "    cvt.u64.u32 %rd7, %r27; add.u64 %rd7, %rd0, %rd7; ld.global.u8 %r22, [%rd7];\n");
    ops_nv_emit_decode_fp8_e4m3fnuz(&s, "%r22", "%f3");
    ops_nv_emit_decode_fp8_e4m3fnuz(&s, "%r25", "%f4");
    ops_sb_puts(&s,
        "    fma.rn.f32 %f2, %f3, %f4, %f2;\n"
        "    add.u32 %r9, %r9, 1; bra $Lgloop;\n"
        "$Lgdone:\n"
        "    mul.f32 %f2, %f2, %f0;\n"
        "    and.b32 %r16, %r3, 64; setp.eq.u32 %p2, %r16, 0; @%p2 bra $Lnb;\n"
        "    mad.wide.u32 %rd8, %r8, 4, %rd3; ld.global.f32 %f5, [%rd8]; add.f32 %f2, %f2, %f5;\n"
        "$Lnb:\n");
    if (force_bs) ops_sb_puts(&s, "    mov.u32 %r17, 2;\n");
    else ops_sb_puts(&s, "    shr.u32 %r17, %r3, 4; and.b32 %r17, %r17, 3;\n");
    ops_nv_emit_epilogue(&s, "%f2", "%r17", "sp8");
    ops_sb_puts(&s, "    mad.lo.u32 %r18, %r7, %r1, %r8;\n");
    if (force_f32) {
        ops_sb_puts(&s, "    mad.wide.u32 %rd9, %r18, 4, %rd2; st.global.f32 [%rd9], %f2;\n");
    } else {
        ops_sb_puts(&s,
            "    and.b32 %r19, %r3, 4; setp.ne.u32 %p3, %r19, 0; @%p3 bra $Lsbf;\n"
            "    mad.wide.u32 %rd9, %r18, 4, %rd2; st.global.f32 [%rd9], %f2; bra $Lsd;\n"
            "$Lsbf:\n"
            "    cvt.rn.bf16.f32 %h0, %f2; mad.wide.u32 %rd9, %r18, 2, %rd2; st.global.u16 [%rd9], %h0;\n"
            "$Lsd:\n");
    }
    if (is_fast) ops_sb_puts(&s, "    add.u32 %r14, %r14, 1; bra $Ltile;\n");
    ops_sb_puts(&s, "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_moe_plan_hist(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_moe_plan_hist", 72u, 256u);
    ops_sb_puts(&s,
        "    .reg .pred %p<3>;\n    .reg .u32 %r<8>;\n    .reg .u64 %rd<4>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* topk_ids */
        "    ld.param.u64 %rd1, [ka+16];\n"  /* expert_counts */
        "    ld.param.u32 %r0,  [ka+56];\n"  /* total_slots */
        "    ld.param.u32 %r1,  [ka+64];\n"  /* num_experts */
        "    mov.u32 %r2, %ctaid.x; shl.b32 %r2, %r2, 8; mov.u32 %r3, %tid.x; add.u32 %r2, %r2, %r3;\n"
        "    setp.ge.u32 %p0, %r2, %r0; @%p0 bra $Ldone;\n"
        "    mad.wide.u32 %rd2, %r2, 4, %rd0; ld.global.u32 %r4, [%rd2];\n"
        "    setp.ge.u32 %p1, %r4, %r1; @%p1 bra $Ldone;\n"
        "    mad.wide.u32 %rd3, %r4, 4, %rd1; atom.global.add.u32 %r5, [%rd3], 1;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_moe_plan_scan(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_moe_plan_scan", 72u, 64u);
    ops_sb_puts(&s,
        "    .reg .pred %p<2>;\n    .reg .u32 %r<8>;\n    .reg .u64 %rd<5>;\n"
        "    mov.u32 %r0, %tid.x; setp.ne.u32 %p0, %r0, 0; @%p0 bra $Ldone;\n"
        "    ld.param.u64 %rd0, [ka+16];\n"  /* expert_counts */
        "    ld.param.u64 %rd1, [ka+24];\n"  /* expert_offsets */
        "    ld.param.u32 %r1,  [ka+64];\n"  /* num_experts */
        "    mov.u32 %r2, 0; mov.u32 %r3, 0;\n"
        "$Lloop:\n"
        "    mad.wide.u32 %rd2, %r2, 4, %rd1; st.global.u32 [%rd2], %r3;\n"
        "    setp.ge.u32 %p0, %r2, %r1; @%p0 bra $Ldone;\n"
        "    mad.wide.u32 %rd3, %r2, 4, %rd0; ld.global.u32 %r4, [%rd3];\n"
        "    st.global.u32 [%rd3], %r3;\n"   /* reset counts to write cursors */
        "    add.u32 %r3, %r3, %r4; add.u32 %r2, %r2, 1; bra $Lloop;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_moe_plan_scatter(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_moe_plan_scatter", 72u, 256u);
    ops_sb_puts(&s,
        "    .reg .pred %p<3>;\n    .reg .u32 %r<10>;\n    .reg .u64 %rd<8>;\n    .reg .f32 %f0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* topk_ids */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* topk_weights */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* expert_counts (cursors) */
        "    ld.param.u64 %rd3, [ka+32];\n"  /* sorted_tokens */
        "    ld.param.u64 %rd4, [ka+40];\n"  /* sorted_slots */
        "    ld.param.u64 %rd5, [ka+48];\n"  /* sorted_weights */
        "    ld.param.u32 %r0,  [ka+56];\n"  /* total_slots */
        "    ld.param.u32 %r1,  [ka+60];\n"  /* top_k */
        "    ld.param.u32 %r2,  [ka+64];\n"  /* num_experts */
        "    ld.param.u32 %r3,  [ka+68];\n"  /* has_weights */
        "    mov.u32 %r4, %ctaid.x; shl.b32 %r4, %r4, 8; mov.u32 %r5, %tid.x; add.u32 %r4, %r4, %r5;\n"
        "    setp.ge.u32 %p0, %r4, %r0; @%p0 bra $Ldone;\n"
        "    mad.wide.u32 %rd6, %r4, 4, %rd0; ld.global.u32 %r6, [%rd6];\n"
        "    setp.ge.u32 %p1, %r6, %r2; @%p1 bra $Ldone;\n"
        "    mad.wide.u32 %rd6, %r6, 4, %rd2; atom.global.add.u32 %r7, [%rd6], 1;\n"
        "    div.u32 %r8, %r4, %r1;\n"
        "    mad.wide.u32 %rd7, %r7, 4, %rd3; st.global.u32 [%rd7], %r8;\n"
        "    mad.wide.u32 %rd7, %r7, 4, %rd4; st.global.u32 [%rd7], %r4;\n"
        "    setp.eq.u32 %p2, %r3, 0; @%p2 bra $Ldone;\n"
        "    mad.wide.u32 %rd6, %r4, 4, %rd1; ld.global.f32 %f0, [%rd6];\n"
        "    mad.wide.u32 %rd7, %r7, 4, %rd5; st.global.f32 [%rd7], %f0;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_moe_grouped_gemm(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_moe_grouped_gemm", 88u, 64u);
    ops_sb_puts(&s,
        "    .reg .pred %p<7>;\n    .reg .b16 %h<3>;\n    .reg .u32 %r<26>;\n    .reg .u64 %rd<12>;\n    .reg .f32 %f<8>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* x */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* w */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* lora_a (BF16) */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* lora_b (BF16) */
        "    ld.param.u64 %rd4, [ka+32];\n"  /* offsets */
        "    ld.param.u64 %rd5, [ka+40];\n"  /* sorted_tok */
        "    ld.param.u64 %rd6, [ka+48];\n"  /* y */
        "    ld.param.u32 %r0,  [ka+56];\n"  /* total_slots */
        "    ld.param.u32 %r1,  [ka+60];\n"  /* E */
        "    ld.param.u32 %r2,  [ka+64];\n"  /* N */
        "    ld.param.u32 %r3,  [ka+68];\n"  /* K */
        "    ld.param.u32 %r4,  [ka+72];\n"  /* R */
        "    ld.param.f32 %f0,  [ka+76];\n"  /* lora_scale */
        "    ld.param.u32 %r5,  [ka+80];\n"  /* flags: bit0=x_bf16, bit1=y_bf16, bit2=has_stok */
        "    mov.u32 %r6, %ctaid.y;\n"       /* slot */
        "    mov.u32 %r7, %ctaid.x; shl.b32 %r7, %r7, 6; mov.u32 %r8, %tid.x; add.u32 %r7, %r7, %r8;\n" /* col */
        "    setp.ge.u32 %p0, %r6, %r0; @%p0 bra $Ldone;\n"
        "    mov.u32 %r9, 0;\n"
        "$Lfe:\n"
        "    add.u32 %r10, %r9, 1; mad.wide.u32 %rd7, %r10, 4, %rd4; ld.global.u32 %r11, [%rd7];\n"
        "    setp.lt.u32 %p0, %r6, %r11; @%p0 bra $Lfe_d;\n"
        "    add.u32 %r9, %r9, 1; setp.lt.u32 %p0, %r9, %r1; @%p0 bra $Lfe;\n"
        "$Lfe_d:\n"
        "    mov.u32 %r12, %r6;\n"
        "    and.b32 %r24, %r5, 4; setp.ne.u32 %p5, %r24, 0;\n"
        "    @%p5 mad.wide.u32 %rd7, %r6, 4, %rd5; @%p5 ld.global.u32 %r12, [%rd7];\n"
        "    setp.ge.u32 %p1, %r7, %r2; @%p1 bra $Ldone;\n"
        "    mul.lo.u32 %r13, %r9, %r2; add.u32 %r13, %r13, %r7;\n"
        "    mov.f32 %f1, 0F00000000; mov.u32 %r14, 0;\n"
        "    and.b32 %r15, %r5, 1; setp.ne.u32 %p2, %r15, 0;\n"
        "$Lkloop:\n"
        "    setp.ge.u32 %p0, %r14, %r3; @%p0 bra $Lkdone;\n"
        "    mad.lo.u32 %r16, %r12, %r3, %r14;\n"
        "    @%p2 bra $Lxbf;\n"
        "    mad.wide.u32 %rd8, %r16, 4, %rd0; ld.global.f32 %f2, [%rd8]; bra $Lxd;\n"
        "$Lxbf:\n"
        "    mad.wide.u32 %rd8, %r16, 2, %rd0; ld.global.u16 %h0, [%rd8];\n"
        "    cvt.u32.u16 %r17, %h0; shl.b32 %r17, %r17, 16; mov.b32 %f2, %r17;\n"
        "$Lxd:\n"
        "    mad.lo.u32 %r18, %r13, %r3, %r14; mad.wide.u32 %rd9, %r18, 2, %rd1;\n"
        "    ld.global.u16 %h1, [%rd9]; cvt.u32.u16 %r19, %h1; shl.b32 %r19, %r19, 16; mov.b32 %f3, %r19;\n"
        "    fma.rn.f32 %f1, %f2, %f3, %f1; add.u32 %r14, %r14, 1; bra $Lkloop;\n"
        "$Lkdone:\n"
        "    /* Optional fused BF16 LoRA: h_r = x[tok] @ A[e, r]^T, acc += scale * h_r * B[e, col, r] */\n"
        "    setp.eq.u32 %p3, %r4, 0; @%p3 bra $Lstore;\n"
        "    mov.u32 %r20, 0;\n"
        "$Lrloop:\n"
        "    setp.ge.u32 %p0, %r20, %r4; @%p0 bra $Lstore;\n"
        "    mov.f32 %f4, 0F00000000; mov.u32 %r14, 0;\n"
        "    mad.lo.u32 %r21, %r9, %r4, %r20;\n"
        "$Lrk:\n"
        "    setp.ge.u32 %p0, %r14, %r3; @%p0 bra $Lrk_d;\n"
        "    mad.lo.u32 %r16, %r12, %r3, %r14;\n"
        "    @%p2 bra $Llxbf;\n"
        "    mad.wide.u32 %rd8, %r16, 4, %rd0; ld.global.f32 %f2, [%rd8]; bra $Llxd;\n"
        "$Llxbf:\n"
        "    mad.wide.u32 %rd8, %r16, 2, %rd0; ld.global.u16 %h0, [%rd8];\n"
        "    cvt.u32.u16 %r17, %h0; shl.b32 %r17, %r17, 16; mov.b32 %f2, %r17;\n"
        "$Llxd:\n"
        "    mad.lo.u32 %r18, %r21, %r3, %r14; mad.wide.u32 %rd9, %r18, 2, %rd2;\n"
        "    ld.global.u16 %h1, [%rd9]; cvt.u32.u16 %r19, %h1; shl.b32 %r19, %r19, 16; mov.b32 %f3, %r19;\n"
        "    fma.rn.f32 %f4, %f2, %f3, %f4; add.u32 %r14, %r14, 1; bra $Lrk;\n"
        "$Lrk_d:\n"
        "    mad.lo.u32 %r22, %r13, %r4, %r20; mad.wide.u32 %rd10, %r22, 2, %rd3;\n"
        "    ld.global.u16 %h1, [%rd10]; cvt.u32.u16 %r25, %h1; shl.b32 %r25, %r25, 16; mov.b32 %f5, %r25;\n"
        "    mul.f32 %f4, %f4, %f0; fma.rn.f32 %f1, %f4, %f5, %f1;\n"
        "    add.u32 %r20, %r20, 1; bra $Lrloop;\n"
        "$Lstore:\n"
        "    mad.lo.u32 %r23, %r6, %r2, %r7;\n"
        "    and.b32 %r15, %r5, 2; setp.ne.u32 %p4, %r15, 0; @%p4 bra $Lybf;\n"
        "    mad.wide.u32 %rd11, %r23, 4, %rd6; st.global.f32 [%rd11], %f1; bra $Ldone;\n"
        "$Lybf:\n"
        "    cvt.rn.bf16.f32 %h2, %f1; mad.wide.u32 %rd11, %r23, 2, %rd6; st.global.u16 [%rd11], %h2;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_moe_combine(int is_bwd) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, is_bwd ? "ops_moe_combine_bwd" : "ops_moe_combine_fwd", 48u, 256u);
    ops_sb_puts(&s,
        "    .reg .pred %p<4>;\n    .reg .b16 %h<2>;\n    .reg .u32 %r<14>;\n    .reg .u64 %rd<8>;\n    .reg .f32 %f<4>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* src */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* sorted_tok */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* sorted_w */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* dst */
        "    ld.param.u32 %r0,  [ka+32];\n"  /* num_tokens */
        "    ld.param.u32 %r1,  [ka+36];\n"  /* total_slots */
        "    ld.param.u32 %r2,  [ka+40];\n"  /* hidden_dim */
        "    ld.param.u32 %r3,  [ka+44];\n"  /* flags: bit0=bf16, bit1=has_sw */
        "    mov.u32 %r4, %ctaid.x; shl.b32 %r4, %r4, 8; mov.u32 %r5, %tid.x; add.u32 %r4, %r4, %r5;\n" /* d */
        "    mov.u32 %r6, %ctaid.y;\n"
        "    setp.ge.u32 %p0, %r4, %r2; @%p0 bra $Ldone;\n"
        "    and.b32 %r7, %r3, 1; setp.ne.u32 %p1, %r7, 0;\n"
        "    and.b32 %r8, %r3, 2; setp.ne.u32 %p2, %r8, 0;\n");
    if (!is_bwd) {
        ops_sb_puts(&s,
            "    setp.ge.u32 %p0, %r6, %r0; @%p0 bra $Ldone;\n"
            "    mov.f32 %f0, 0F00000000; mov.u32 %r9, 0;\n"
            "$Lsl:\n"
            "    setp.ge.u32 %p0, %r9, %r1; @%p0 bra $Lsld;\n"
            "    mad.wide.u32 %rd4, %r9, 4, %rd1; ld.global.u32 %r10, [%rd4];\n"
            "    setp.ne.u32 %p0, %r10, %r6; @%p0 bra $Lsln;\n"
            "    mad.lo.u32 %r11, %r9, %r2, %r4;\n"
            "    @%p1 bra $Llbf;\n"
            "    mad.wide.u32 %rd5, %r11, 4, %rd0; ld.global.f32 %f1, [%rd5]; bra $Lld;\n"
            "$Llbf:\n"
            "    mad.wide.u32 %rd5, %r11, 2, %rd0; ld.global.u16 %h0, [%rd5];\n"
            "    cvt.u32.u16 %r12, %h0; shl.b32 %r12, %r12, 16; mov.b32 %f1, %r12;\n"
            "$Lld:\n"
            "    mov.f32 %f2, 0F3f800000;\n"
            "    @!%p2 bra $Lnw; mad.wide.u32 %rd6, %r9, 4, %rd2; ld.global.f32 %f2, [%rd6];\n"
            "$Lnw:\n    fma.rn.f32 %f0, %f1, %f2, %f0;\n"
            "$Lsln:\n    add.u32 %r9, %r9, 1; bra $Lsl;\n"
            "$Lsld:\n"
            "    mad.lo.u32 %r13, %r6, %r2, %r4;\n"
            "    @%p1 bra $Lsbf;\n"
            "    mad.wide.u32 %rd7, %r13, 4, %rd3; st.global.f32 [%rd7], %f0; bra $Ldone;\n"
            "$Lsbf:\n"
            "    cvt.rn.bf16.f32 %h1, %f0; mad.wide.u32 %rd7, %r13, 2, %rd3; st.global.u16 [%rd7], %h1;\n");
    } else {
        ops_sb_puts(&s,
            "    setp.ge.u32 %p0, %r6, %r1; @%p0 bra $Ldone;\n"
            "    mad.wide.u32 %rd4, %r6, 4, %rd1; ld.global.u32 %r9, [%rd4];\n" /* tok */
            "    mad.lo.u32 %r10, %r9, %r2, %r4;\n"
            "    @%p1 bra $Llbf;\n"
            "    mad.wide.u32 %rd5, %r10, 4, %rd0; ld.global.f32 %f0, [%rd5]; bra $Lld;\n"
            "$Llbf:\n"
            "    mad.wide.u32 %rd5, %r10, 2, %rd0; ld.global.u16 %h0, [%rd5];\n"
            "    cvt.u32.u16 %r11, %h0; shl.b32 %r11, %r11, 16; mov.b32 %f0, %r11;\n"
            "$Lld:\n"
            "    @!%p2 bra $Lnw; mad.wide.u32 %rd6, %r6, 4, %rd2; ld.global.f32 %f1, [%rd6]; mul.f32 %f0, %f0, %f1;\n"
            "$Lnw:\n"
            "    mad.lo.u32 %r12, %r6, %r2, %r4;\n"
            "    @%p1 bra $Lsbf;\n"
            "    mad.wide.u32 %rd7, %r12, 4, %rd3; st.global.f32 [%rd7], %f0; bra $Ldone;\n"
            "$Lsbf:\n"
            "    cvt.rn.bf16.f32 %h1, %f0; mad.wide.u32 %rd7, %r12, 2, %rd3; st.global.u16 [%rd7], %h1;\n");
    }
    ops_sb_puts(&s, "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_moe_bwd(enum kiln_ops_kid kid) {
    struct ops_sb s = {0};
    const char *name = (kid == OPS_KID_MOE_BWD_DX) ? "ops_moe_bwd_dx" :
                       (kid == OPS_KID_MOE_BWD_DW) ? "ops_moe_bwd_dw" : "ops_moe_bwd_dlora";
    unsigned wg = (kid == OPS_KID_MOE_BWD_DX) ? 64u : 256u;
    ops_nv_ptx_header(&s, name, 96u, wg);
    ops_sb_puts(&s,
        "    .reg .pred %p<8>;\n    .reg .b16 %h<2>;\n    .reg .u32 %r<30>;\n    .reg .u64 %rd<14>;\n    .reg .f32 %f<10>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* x */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* w */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* la (BF16) */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* lb (BF16) */
        "    ld.param.u64 %rd4, [ka+32];\n"  /* dy */
        "    ld.param.u64 %rd5, [ka+40];\n"  /* off */
        "    ld.param.u64 %rd6, [ka+48];\n"  /* stok */
        "    ld.param.u64 %rd7, [ka+56];\n"  /* out */
        "    ld.param.u32 %r0,  [ka+64];\n"  /* num_tokens */
        "    ld.param.u32 %r1,  [ka+68];\n"  /* total_slots */
        "    ld.param.u32 %r2,  [ka+72];\n"  /* num_experts */
        "    ld.param.u32 %r3,  [ka+76];\n"  /* n */
        "    ld.param.u32 %r4,  [ka+80];\n"  /* k */
        "    ld.param.u32 %r5,  [ka+84];\n"  /* lora_rank */
        "    ld.param.f32 %f0,  [ka+88];\n"  /* lora_scale */
        "    ld.param.u32 %r6,  [ka+92];\n"  /* flags: 1=x16, 2=dy16, 4=zero, 8=is_a, 16=has_stok */);
    if (kid == OPS_KID_MOE_BWD_DX) {
        ops_sb_puts(&s,
            "    mov.u32 %r7, %ctaid.x; shl.b32 %r7, %r7, 6; mov.u32 %r8, %tid.x; add.u32 %r7, %r7, %r8;\n" /* k_idx */
            "    mov.u32 %r9, %ctaid.y;\n" /* tok */
            "    setp.ge.u32 %p0, %r7, %r4; @%p0 bra $Ldone;\n"
            "    setp.ge.u32 %p0, %r9, %r0; @%p0 bra $Ldone;\n"
            "    mad.lo.u32 %r21, %r9, %r4, %r7; mad.wide.u32 %rd11, %r21, 4, %rd7;\n"
            "    mov.f32 %f1, 0F00000000;\n"
            "    and.b32 %r22, %r6, 4; setp.eq.u32 %p3, %r22, 0; @%p3 ld.global.f32 %f1, [%rd11];\n"
            "    and.b32 %r11, %r6, 2; setp.ne.u32 %p2, %r11, 0;\n"
            "    and.b32 %r23, %r6, 16; setp.ne.u32 %p4, %r23, 0;\n" /* has_stok */
            "    mov.u32 %r10, 0;\n"
            "$Ls:\n"
            "    setp.ge.u32 %p0, %r10, %r1; @%p0 bra $Ls_d;\n"
            "    mov.u32 %r12, %r10;\n"
            "    @%p4 mad.wide.u32 %rd8, %r10, 4, %rd6; @%p4 ld.global.u32 %r12, [%rd8];\n"
            "    setp.ne.u32 %p0, %r12, %r9; @%p0 bra $Ls_n;\n"
            "    mov.u32 %r13, 0;\n"
            "$Lfe:\n"
            "    add.u32 %r14, %r13, 1; mad.wide.u32 %rd8, %r14, 4, %rd5; ld.global.u32 %r15, [%rd8];\n"
            "    setp.lt.u32 %p0, %r10, %r15; @%p0 bra $Lfe_d;\n"
            "    add.u32 %r13, %r13, 1; setp.lt.u32 %p0, %r13, %r2; @%p0 bra $Lfe;\n"
            "$Lfe_d:\n"
            "    mov.u32 %r16, 0;\n"
            "$Ln:\n"
            "    setp.ge.u32 %p0, %r16, %r3; @%p0 bra $Ldx_l;\n"
            "    mad.lo.u32 %r17, %r10, %r3, %r16;\n"
            "    @%p2 bra $Ldyb;\n"
            "    mad.wide.u32 %rd9, %r17, 4, %rd4; ld.global.f32 %f2, [%rd9]; bra $Ldyd;\n"
            "$Ldyb:\n"
            "    mad.wide.u32 %rd9, %r17, 2, %rd4; ld.global.u16 %h0, [%rd9];\n"
            "    cvt.u32.u16 %r18, %h0; shl.b32 %r18, %r18, 16; mov.b32 %f2, %r18;\n"
            "$Ldyd:\n"
            "    mad.lo.u32 %r19, %r13, %r3, %r16; mad.lo.u32 %r19, %r19, %r4, %r7;\n"
            "    mad.wide.u32 %rd10, %r19, 2, %rd1; ld.global.u16 %h1, [%rd10];\n"
            "    cvt.u32.u16 %r20, %h1; shl.b32 %r20, %r20, 16; mov.b32 %f3, %r20;\n"
            "    fma.rn.f32 %f1, %f2, %f3, %f1; add.u32 %r16, %r16, 1; bra $Ln;\n"
            "$Ldx_l:\n"
            "    setp.eq.u32 %p5, %r5, 0; @%p5 bra $Ls_n;\n"
            "    mov.u32 %r24, 0;\n" /* r = 0..R-1 */
            "$Ldx_r:\n"
            "    setp.ge.u32 %p0, %r24, %r5; @%p0 bra $Ls_n;\n"
            "    mov.f32 %f4, 0F00000000; mov.u32 %r16, 0;\n"
            "$Ldx_rn:\n"
            "    setp.ge.u32 %p0, %r16, %r3; @%p0 bra $Ldx_rnd;\n"
            "    mad.lo.u32 %r17, %r10, %r3, %r16;\n"
            "    @%p2 bra $Lldyb;\n"
            "    mad.wide.u32 %rd9, %r17, 4, %rd4; ld.global.f32 %f2, [%rd9]; bra $Lldyd;\n"
            "$Lldyb:\n"
            "    mad.wide.u32 %rd9, %r17, 2, %rd4; ld.global.u16 %h0, [%rd9];\n"
            "    cvt.u32.u16 %r18, %h0; shl.b32 %r18, %r18, 16; mov.b32 %f2, %r18;\n"
            "$Lldyd:\n"
            "    mad.lo.u32 %r19, %r13, %r3, %r16; mad.lo.u32 %r19, %r19, %r5, %r24;\n"
            "    mad.wide.u32 %rd10, %r19, 2, %rd3; ld.global.u16 %h1, [%rd10];\n"
            "    cvt.u32.u16 %r20, %h1; shl.b32 %r20, %r20, 16; mov.b32 %f3, %r20;\n"
            "    fma.rn.f32 %f4, %f2, %f3, %f4; add.u32 %r16, %r16, 1; bra $Ldx_rn;\n"
            "$Ldx_rnd:\n"
            "    mad.lo.u32 %r19, %r13, %r5, %r24; mad.lo.u32 %r19, %r19, %r4, %r7;\n"
            "    mad.wide.u32 %rd10, %r19, 2, %rd2; ld.global.u16 %h1, [%rd10];\n"
            "    cvt.u32.u16 %r20, %h1; shl.b32 %r20, %r20, 16; mov.b32 %f3, %r20;\n"
            "    mul.f32 %f4, %f4, %f0; fma.rn.f32 %f1, %f4, %f3, %f1;\n"
            "    add.u32 %r24, %r24, 1; bra $Ldx_r;\n"
            "$Ls_n:\n    add.u32 %r10, %r10, 1; bra $Ls;\n"
            "$Ls_d:\n    st.global.f32 [%rd11], %f1;\n");
    } else if (kid == OPS_KID_MOE_BWD_DW) {
        ops_sb_puts(&s,
            "    mov.u32 %r7, %tid.x; shr.u32 %r8, %r7, 4; and.b32 %r9, %r7, 15;\n"
            "    mov.u32 %r10, %ctaid.y; shl.b32 %r10, %r10, 4; add.u32 %r8, %r8, %r10;\n" /* n_row */
            "    mov.u32 %r11, %ctaid.x; shl.b32 %r11, %r11, 4; add.u32 %r9, %r9, %r11;\n" /* k_col */
            "    mov.u32 %r12, %ctaid.z;\n" /* expert e */
            "    setp.ge.u32 %p0, %r12, %r2; @%p0 bra $Ldone;\n"
            "    setp.ge.u32 %p0, %r8,  %r3; @%p0 bra $Ldone;\n"
            "    setp.ge.u32 %p0, %r9,  %r4; @%p0 bra $Ldone;\n"
            "    mad.lo.u32 %r23, %r12, %r3, %r8; mad.lo.u32 %r23, %r23, %r4, %r9;\n"
            "    mad.wide.u32 %rd12, %r23, 4, %rd7;\n"
            "    mov.f32 %f1, 0F00000000;\n"
            "    and.b32 %r24, %r6, 4; setp.eq.u32 %p3, %r24, 0; @%p3 ld.global.f32 %f1, [%rd12];\n"
            "    mad.wide.u32 %rd8, %r12, 4, %rd5; ld.global.u32 %r13, [%rd8]; ld.global.u32 %r14, [%rd8+4];\n"
            "    and.b32 %r15, %r6, 1; setp.ne.u32 %p1, %r15, 0;\n"
            "    and.b32 %r16, %r6, 2; setp.ne.u32 %p2, %r16, 0;\n"
            "    and.b32 %r25, %r6, 16; setp.ne.u32 %p4, %r25, 0;\n"
            "    mov.u32 %r17, %r13;\n"
            "$Lsl:\n"
            "    setp.ge.u32 %p0, %r17, %r14; @%p0 bra $Lsl_d;\n"
            "    mov.u32 %r18, %r17;\n"
            "    @%p4 mad.wide.u32 %rd9, %r17, 4, %rd6; @%p4 ld.global.u32 %r18, [%rd9];\n"
            "    mad.lo.u32 %r19, %r17, %r3, %r8;\n"
            "    @%p2 bra $Ldyb;\n"
            "    mad.wide.u32 %rd10, %r19, 4, %rd4; ld.global.f32 %f2, [%rd10]; bra $Ldyd;\n"
            "$Ldyb:\n"
            "    mad.wide.u32 %rd10, %r19, 2, %rd4; ld.global.u16 %h0, [%rd10];\n"
            "    cvt.u32.u16 %r20, %h0; shl.b32 %r20, %r20, 16; mov.b32 %f2, %r20;\n"
            "$Ldyd:\n"
            "    mad.lo.u32 %r21, %r18, %r4, %r9;\n"
            "    @%p1 bra $Lxb;\n"
            "    mad.wide.u32 %rd11, %r21, 4, %rd0; ld.global.f32 %f3, [%rd11]; bra $Lxd;\n"
            "$Lxb:\n"
            "    mad.wide.u32 %rd11, %r21, 2, %rd0; ld.global.u16 %h1, [%rd11];\n"
            "    cvt.u32.u16 %r22, %h1; shl.b32 %r22, %r22, 16; mov.b32 %f3, %r22;\n"
            "$Lxd:\n"
            "    fma.rn.f32 %f1, %f2, %f3, %f1; add.u32 %r17, %r17, 1; bra $Lsl;\n"
            "$Lsl_d:\n    st.global.f32 [%rd12], %f1;\n");
    } else {
        /* OPS_KID_MOE_BWD_DLORA: flags&8==0 -> dLoRA_B[E,N,R], flags&8!=0 -> dLoRA_A[E,R,K] */
        ops_sb_puts(&s,
            "    mov.u32 %r7, %tid.x; shr.u32 %r8, %r7, 4; and.b32 %r9, %r7, 15;\n"
            "    mov.u32 %r10, %ctaid.y; shl.b32 %r10, %r10, 4; add.u32 %r8, %r8, %r10;\n" /* row */
            "    mov.u32 %r11, %ctaid.x; shl.b32 %r11, %r11, 4; add.u32 %r9, %r9, %r11;\n" /* col */
            "    mov.u32 %r12, %ctaid.z;\n" /* expert e */
            "    setp.ge.u32 %p0, %r12, %r2; @%p0 bra $Ldone;\n"
            "    and.b32 %r26, %r6, 8; setp.ne.u32 %p5, %r26, 0;\n" /* is_a */
            "    selp.u32 %r27, %r5, %r3, %p5;\n" /* out_rows = is_a ? R : N */
            "    selp.u32 %r28, %r4, %r5, %p5;\n" /* out_cols = is_a ? K : R */
            "    setp.ge.u32 %p0, %r8, %r27; @%p0 bra $Ldone;\n"
            "    setp.ge.u32 %p0, %r9, %r28; @%p0 bra $Ldone;\n"
            "    mad.lo.u32 %r23, %r12, %r27, %r8; mad.lo.u32 %r23, %r23, %r28, %r9;\n"
            "    mad.wide.u32 %rd12, %r23, 4, %rd7;\n"
            "    mov.f32 %f1, 0F00000000;\n"
            "    and.b32 %r24, %r6, 4; setp.eq.u32 %p3, %r24, 0; @%p3 ld.global.f32 %f1, [%rd12];\n"
            "    mad.wide.u32 %rd8, %r12, 4, %rd5; ld.global.u32 %r13, [%rd8]; ld.global.u32 %r14, [%rd8+4];\n"
            "    and.b32 %r15, %r6, 1; setp.ne.u32 %p1, %r15, 0;\n"
            "    and.b32 %r16, %r6, 2; setp.ne.u32 %p2, %r16, 0;\n"
            "    and.b32 %r25, %r6, 16; setp.ne.u32 %p4, %r25, 0;\n"
            "    mov.f32 %f6, 0F00000000; mov.u32 %r17, %r13;\n"
            "$Lsl:\n"
            "    setp.ge.u32 %p0, %r17, %r14; @%p0 bra $Lsl_d;\n"
            "    mov.u32 %r18, %r17;\n"
            "    @%p4 mad.wide.u32 %rd9, %r17, 4, %rd6; @%p4 ld.global.u32 %r18, [%rd9];\n"
            "    @%p5 bra $Ldo_a;\n"
            "    /* dLoRA_B[e, n=r8, r=r9] += scale * dy[s, n] * (x[tok] @ A[e, r]^T) */\n"
            "    mov.f32 %f4, 0F00000000; mov.u32 %r29, 0;\n"
            "$Lbk:\n"
            "    setp.ge.u32 %p0, %r29, %r4; @%p0 bra $Lbk_d;\n"
            "    mad.lo.u32 %r21, %r18, %r4, %r29;\n"
            "    @%p1 bra $Lbxb;\n"
            "    mad.wide.u32 %rd11, %r21, 4, %rd0; ld.global.f32 %f3, [%rd11]; bra $Lbxd;\n"
            "$Lbxb:\n"
            "    mad.wide.u32 %rd11, %r21, 2, %rd0; ld.global.u16 %h1, [%rd11];\n"
            "    cvt.u32.u16 %r22, %h1; shl.b32 %r22, %r22, 16; mov.b32 %f3, %r22;\n"
            "$Lbxd:\n"
            "    mad.lo.u32 %r19, %r12, %r5, %r9; mad.lo.u32 %r19, %r19, %r4, %r29;\n"
            "    mad.wide.u32 %rd10, %r19, 2, %rd2; ld.global.u16 %h0, [%rd10];\n"
            "    cvt.u32.u16 %r20, %h0; shl.b32 %r20, %r20, 16; mov.b32 %f5, %r20;\n"
            "    fma.rn.f32 %f4, %f3, %f5, %f4; add.u32 %r29, %r29, 1; bra $Lbk;\n"
            "$Lbk_d:\n"
            "    mad.lo.u32 %r19, %r17, %r3, %r8;\n"
            "    @%p2 bra $Lbdyb;\n"
            "    mad.wide.u32 %rd10, %r19, 4, %rd4; ld.global.f32 %f2, [%rd10]; bra $Lbdyd;\n"
            "$Lbdyb:\n"
            "    mad.wide.u32 %rd10, %r19, 2, %rd4; ld.global.u16 %h0, [%rd10];\n"
            "    cvt.u32.u16 %r20, %h0; shl.b32 %r20, %r20, 16; mov.b32 %f2, %r20;\n"
            "$Lbdyd:\n    fma.rn.f32 %f6, %f2, %f4, %f6; bra $Lsn;\n"
            "$Ldo_a:\n"
            "    /* dLoRA_A[e, r=r8, k=r9] += scale * (dy[s] @ B[e, :, r]) * x[tok, k] */\n"
            "    mov.f32 %f4, 0F00000000; mov.u32 %r29, 0;\n"
            "$Lan:\n"
            "    setp.ge.u32 %p0, %r29, %r3; @%p0 bra $Lan_d;\n"
            "    mad.lo.u32 %r19, %r17, %r3, %r29;\n"
            "    @%p2 bra $Ladyb;\n"
            "    mad.wide.u32 %rd10, %r19, 4, %rd4; ld.global.f32 %f2, [%rd10]; bra $Ladyd;\n"
            "$Ladyb:\n"
            "    mad.wide.u32 %rd10, %r19, 2, %rd4; ld.global.u16 %h0, [%rd10];\n"
            "    cvt.u32.u16 %r20, %h0; shl.b32 %r20, %r20, 16; mov.b32 %f2, %r20;\n"
            "$Ladyd:\n"
            "    mad.lo.u32 %r19, %r12, %r3, %r29; mad.lo.u32 %r19, %r19, %r5, %r8;\n"
            "    mad.wide.u32 %rd10, %r19, 2, %rd3; ld.global.u16 %h0, [%rd10];\n"
            "    cvt.u32.u16 %r20, %h0; shl.b32 %r20, %r20, 16; mov.b32 %f5, %r20;\n"
            "    fma.rn.f32 %f4, %f2, %f5, %f4; add.u32 %r29, %r29, 1; bra $Lan;\n"
            "$Lan_d:\n"
            "    mad.lo.u32 %r21, %r18, %r4, %r9;\n"
            "    @%p1 bra $Laxb;\n"
            "    mad.wide.u32 %rd11, %r21, 4, %rd0; ld.global.f32 %f3, [%rd11]; bra $Laxd;\n"
            "$Laxb:\n"
            "    mad.wide.u32 %rd11, %r21, 2, %rd0; ld.global.u16 %h1, [%rd11];\n"
            "    cvt.u32.u16 %r22, %h1; shl.b32 %r22, %r22, 16; mov.b32 %f3, %r22;\n"
            "$Laxd:\n    fma.rn.f32 %f6, %f4, %f3, %f6;\n"
            "$Lsn:\n    add.u32 %r17, %r17, 1; bra $Lsl;\n"
            "$Lsl_d:\n    fma.rn.f32 %f1, %f0, %f6, %f1; st.global.f32 [%rd12], %f1;\n");
    }
    ops_sb_puts(&s, "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

const char *ops_nv_gemm_kernel_src(enum kiln_ops_kid kid, char **owned_out) {
    *owned_out = NULL;
    char *s = NULL;
    switch (kid) {
    case OPS_KID_GEMM_BF16_GEN:         s = gen_nv_gemm_bf16_gen(); break;
    case OPS_KID_GEMM_BF16_MFMA:        s = gen_nv_gemm_bf16_mma(); break;
    case OPS_KID_GEMM_FP8_GEN:          s = gen_nv_gemm_fp8("ops_gemm_fp8_gen", 0, 0, 0); break;
    case OPS_KID_GEMM_FP8_FAST:         s = gen_nv_gemm_fp8("ops_gemm_fp8_fast", 1, 0, 0); break;
    case OPS_KID_GEMM_FP8_FAST_BS:      s = gen_nv_gemm_fp8("ops_gemm_fp8_fast_bs", 1, 1, 0); break;
    case OPS_KID_GEMM_FP8_FAST_F32:     s = gen_nv_gemm_fp8("ops_gemm_fp8_fast_f32", 1, 0, 1); break;
    case OPS_KID_PRUNE_2TO4_FP8:        s = gen_nv_prune_2to4_fp8(); break;
    case OPS_KID_GEMM_SPARSE_FP8_GEN:   s = gen_nv_gemm_sparse_fp8("ops_gemm_sp8_gen", 0, 0, 0); break;
    case OPS_KID_GEMM_SPARSE_FP8_FAST:  s = gen_nv_gemm_sparse_fp8("ops_gemm_sp8_fast", 1, 0, 0); break;
    case OPS_KID_GEMM_SPARSE_FP8_FAST_BS:  s = gen_nv_gemm_sparse_fp8("ops_gemm_sp8_fast_bs", 1, 1, 0); break;
    case OPS_KID_GEMM_SPARSE_FP8_FAST_F32: s = gen_nv_gemm_sparse_fp8("ops_gemm_sp8_fast_f32", 1, 0, 1); break;
    case OPS_KID_MOE_PLAN_HIST:         s = gen_nv_moe_plan_hist(); break;
    case OPS_KID_MOE_PLAN_SCAN:         s = gen_nv_moe_plan_scan(); break;
    case OPS_KID_MOE_PLAN_SCATTER:      s = gen_nv_moe_plan_scatter(); break;
    case OPS_KID_MOE_GROUPED_GEMM:      s = gen_nv_moe_grouped_gemm(); break;
    case OPS_KID_MOE_COMBINE_FWD:       s = gen_nv_moe_combine(0); break;
    case OPS_KID_MOE_COMBINE_BWD:       s = gen_nv_moe_combine(1); break;
    case OPS_KID_MOE_BWD_DX:
    case OPS_KID_MOE_BWD_DW:
    case OPS_KID_MOE_BWD_DLORA:         s = gen_nv_moe_bwd(kid); break;
    default: return NULL;
    }
    *owned_out = s;
    return s;
}
