/* SPDX-License-Identifier: MIT */
/* High-performance NVIDIA Blackwell (sm_120a / sm_121a) PTX 8.8 kernels:
 *   - 3-stage cp.async.cg + XOR-swizzled SMEM + ldmatrix.x4 + L2 CTA swizzle
 *     BF16 Tensor Core GEMMs (128x128x32 and 64x128x32)
 *   - Vectorized 128-bit Warp-Cooperative Small-M (M=1..16) BF16 Decode GEMV/GEMM
 *   - 3-stage cp.async.cg + XOR-swizzled SMEM + ldmatrix.x4 + L2 CTA swizzle
 *     FP8 E4M3 Tensor Core GEMMs (128x128x64 and 64x128x64, mma.m16n8k32)
 *
 * Pure ISO C11, zero external tools / zero libcuda.so. */
#include "ops_nv_common.h"

#include <stdio.h>
#include <stdlib.h>

/* ---- Shared helper: Emit 3-stage cp.async + ldmatrix.x4 Blackwell GEMM ----
 * Works for BOTH BF16 (is_fp8=0, BK=32, 64B/row, mma.m16n8k16.bf16) AND
 * FP8 E4M3 (is_fp8=1, BK=64, 64B/row, mma.m16n8k32.e4m3)!
 * Supports bm=128 (4 M-tiles/warp, 64x32/warp) and bm=64 (2 M-tiles/warp, 32x32/warp),
 * plus optional Split-K (is_splitk=1: ctaid.z = sk, split_k at [ka+56], F32 partial out).
 * Block: 256 threads (8 warps arranged 2x4). */
static char *gen_nv_fast_mma_gemm(const char *name, int bm, int is_fp8, int is_splitk) {
    struct ops_sb s = {0};
    int nm = (bm == 128) ? 4 : 2;
    int n_acc = nm * 16;
    unsigned stage_a = (unsigned)(bm * 64);
    unsigned stage_b = 8192u;
    unsigned sh_a_sz = stage_a * 3u;
    unsigned sh_b_sz = stage_b * 3u;

    ops_nv_ptx_header(&s, name, 64u, 256u);
    ops_sb_add(&s,
        "    .shared .align 128 .b8 sh_a[%u];\n"
        "    .shared .align 128 .b8 sh_b[%u];\n"
        "    .reg .pred %%p<12>, %%p_rt0;\n"
        "    .reg .b16  %%h<4>;\n"
        "    .reg .b32  %%a<8>, %%b<8>, %%pk<4>;\n"
        "    .reg .u32  %%r<48>, %%r_rt<3>;\n"
        "    .reg .u64  %%rd<20>;\n"
        "    .reg .f32  %%f<%d>, %%ft<8>, %%f_rt0;\n",
        sh_a_sz, sh_b_sz, n_acc);

    /* Load kernel arguments (BF16 ka vs FP8 ka layouts) */
    ops_sb_puts(&s,
        "    ld.param.u64 %rd0, [ka+0];\n"   /* a_va */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* b_va (N x K row-major) */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* c_va */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* bias_va */
        "    ld.param.u32 %r0,  [ka+32];\n"  /* M */
        "    ld.param.u32 %r1,  [ka+36];\n"  /* N */
        "    ld.param.u32 %r2,  [ka+40];\n"); /* K */
    if (!is_fp8) {
        ops_sb_puts(&s,
            "    ld.param.u32 %r3,  [ka+44];\n"  /* flags */
            "    ld.param.f32 %ft0, [ka+48];\n"  /* alpha */
            "    ld.param.f32 %ft1, [ka+52];\n"); /* beta */
    } else {
        ops_sb_puts(&s,
            "    ld.param.f32 %ft0, [ka+44];\n"  /* scale_ab */
            "    ld.param.u32 %r3,  [ka+48];\n"  /* flags */
            "    mov.f32 %ft1, 0F00000000;\n");  /* beta = 0 */
    }

    /* L2 Cache Block Swizzle (GROUP_M = 8) supporting N % 64 == 0 (e.g. Muse-1.5 V=202048) */
    ops_sb_add(&s,
        "    mov.u32 %%r4, %%tid.x;\n"
        "    mov.u32 %%r5, %%ctaid.x;\n"
        "    mov.u32 %%r6, %%ctaid.y;\n"
        "    add.u32 %%r7, %%r1, 127; shr.u32 %%r7, %%r7, 7;\n"
        "    shr.u32 %%r8, %%r0, %u;\n"
        "    mad.lo.u32 %%r9, %%r6, %%r7, %%r5;\n"
        "    shl.b32 %%r10, %%r7, 3;\n"
        "    div.u32 %%r11, %%r9, %%r10;\n"
        "    rem.u32 %%r12, %%r9, %%r10;\n"
        "    shl.b32 %%r13, %%r11, 3;\n"
        "    sub.u32 %%r14, %%r8, %%r13;\n"
        "    min.u32 %%r14, %%r14, 8;\n"
        "    rem.u32 %%r15, %%r12, %%r14;\n"
        "    add.u32 %%r15, %%r13, %%r15;\n"
        "    div.u32 %%r16, %%r12, %%r14;\n"
        "    shl.b32 %%r9,  %%r15, %u;\n"
        "    shl.b32 %%r10, %%r16, 7;\n"
        "    add.u32 %%r16, %%r10, 64; setp.lt.u32 %%p10, %%r16, %%r1;\n",
        bm == 128 ? 7u : 6u, bm == 128 ? 7u : 6u);

    /* Zero accumulators */
    for (int i = 0; i < n_acc; i += 4) {
        ops_sb_add(&s,
            "    mov.f32 %%f%d, 0F00000000; mov.f32 %%f%d, 0F00000000;\n"
            "    mov.f32 %%f%d, 0F00000000; mov.f32 %%f%d, 0F00000000;\n",
            i, i + 1, i + 2, i + 3);
    }

    /* Precompute global cp.async source pointers & swizzled shared write offsets.
     * Row stride in global memory: K * (is_fp8 ? 1 : 2) bytes.
     * Each stage advances global pointers by +64 bytes (32 BF16 or 64 FP8). */
    ops_sb_add(&s,
        "    shr.u32 %%r17, %%r4, 2;\n"                  /* r0 = tid / 4 (0..63) */
        "    and.b32 %%r18, %%r4, 3;\n"                  /* c0 = tid & 3 (0..3) */
        "    shr.u32 %%r19, %%r17, 1; and.b32 %%r19, %%r19, 3; xor.b32 %%r19, %%r18, %%r19;\n" /* c_swiz */
        "    shl.b32 %%r20, %%r17, 6; shl.b32 %%r21, %%r19, 4; add.u32 %%r20, %%r20, %%r21;\n" /* s_off0 */
        "    mov.u32 %%r22, sh_a; add.u32 %%r22, %%r22, %%r20;\n" /* wr_a_base */
        "    mov.u32 %%r23, sh_b; add.u32 %%r23, %%r23, %%r20;\n" /* wr_b_base */
        "    shl.b32 %%r24, %%r2, %u;\n"                 /* k_bytes = K * elem_sz */
        "    cvt.u64.u32 %%rd10, %%r24;\n"               /* k_bytes64 */
        "    shl.b64 %%rd11, %%rd10, 6;\n"               /* 64 * k_bytes64 */
        "    shl.b32 %%r25, %%r18, 4;\n"                 /* c0 * 16 bytes */
        "    add.u32 %%r26, %%r9, %%r17;\n"              /* tile_m + r0 */
        "    mad.wide.u32 %%rd4, %%r26, %%r24, %%rd0;\n"
        "    cvt.u64.u32 %%rd12, %%r25; add.u64 %%rd4, %%rd4, %%rd12;\n" /* g_a0 */
        "    add.u64 %%rd5, %%rd4, %%rd11;\n"                            /* g_a1 */
        "    add.u32 %%r26, %%r10, %%r17;\n"             /* tile_n + r0 */
        "    mad.wide.u32 %%rd6, %%r26, %%r24, %%rd1;\n"
        "    add.u64 %%rd6, %%rd6, %%rd12;\n"            /* g_b0 */
        "    add.u64 %%rd7, %%rd6, %%rd11;\n",           /* g_b1 */
        is_fp8 ? 0u : 1u);

    /* Precompute ldmatrix.x4 read base pointers (within stage 0) for this warp.
     * Warp grid: 2x4 -> wm = warp>>2 (0..1), wn = warp&3 (0..3). */
    ops_sb_add(&s,
        "    shr.u32 %%r27, %%r4, 5;\n"
        "    and.b32 %%r28, %%r4, 31;\n"
        "    shr.u32 %%r29, %%r27, 2; shl.b32 %%r29, %%r29, %u;\n"
        "    and.b32 %%r30, %%r27, 3; shl.b32 %%r30, %%r30, 5;\n"
        "    and.b32 %%r31, %%r28, 15; add.u32 %%r31, %%r29, %%r31;\n"
        "    shr.u32 %%r32, %%r28, 4;\n"
        "    shr.u32 %%r33, %%r31, 1; and.b32 %%r33, %%r33, 3; xor.b32 %%r32, %%r32, %%r33;\n"
        "    shl.b32 %%r31, %%r31, 6; shl.b32 %%r32, %%r32, 4; add.u32 %%r31, %%r31, %%r32;\n"
        "    mov.u32 %%r34, sh_a; add.u32 %%r34, %%r34, %%r31;\n"
        "    and.b32 %%r31, %%r28, 7; shr.u32 %%r32, %%r28, 4; shl.b32 %%r32, %%r32, 3;\n"
        "    add.u32 %%r31, %%r31, %%r32; add.u32 %%r31, %%r30, %%r31;\n"
        "    shr.u32 %%r32, %%r28, 3; and.b32 %%r32, %%r32, 1;\n"
        "    shr.u32 %%r33, %%r31, 1; and.b32 %%r33, %%r33, 3; xor.b32 %%r32, %%r32, %%r33;\n"
        "    shl.b32 %%r31, %%r31, 6; shl.b32 %%r32, %%r32, 4; add.u32 %%r31, %%r31, %%r32;\n"
        "    mov.u32 %%r35, sh_b; add.u32 %%r35, %%r35, %%r31;\n",
        bm == 128 ? 6u : 5u);

    if (is_splitk) {
        ops_sb_add(&s,
            "    ld.param.u32 %%r31, [ka+56];\n"         /* split_k */
            "    mov.u32 %%r32, %%ctaid.z;\n"            /* sk */
            "    div.u32 %%r33, %%r2, %%r31;\n"          /* k_chunk = K / split_k */
            "    mul.lo.u32 %%r36, %%r32, %%r33;\n"      /* k_start */
            "    cvt.u64.u32 %%rd13, %%r36; shl.b64 %%rd13, %%rd13, %u;\n"
            "    add.u64 %%rd4, %%rd4, %%rd13; add.u64 %%rd5, %%rd5, %%rd13;\n"
            "    add.u64 %%rd6, %%rd6, %%rd13; add.u64 %%rd7, %%rd7, %%rd13;\n"
            "    mul.wide.u32 %%rd14, %%r0, %%r1; cvt.u64.u32 %%rd15, %%r32;\n"
            "    mul.lo.u64 %%rd14, %%rd14, %%rd15; shl.b64 %%rd14, %%rd14, 2;\n"
            "    add.u64 %%rd2, %%rd2, %%rd14;\n"        /* partial_c_va + sk * M * N * 4 */
            "    shr.u32 %%r36, %%r33, %u;\n"            /* num_stages = k_chunk / bk */
            "    mov.u32 %%r37, 0; mov.u32 %%r38, 0; mov.u32 %%r39, 0;\n",
            is_fp8 ? 0u : 1u, is_fp8 ? 6u : 5u);
    } else {
        ops_sb_add(&s,
            "    shr.u32 %%r36, %%r2, %u;\n"
            "    mov.u32 %%r37, 0;\n"
            "    mov.u32 %%r38, 0;\n"
            "    mov.u32 %%r39, 0;\n",
            is_fp8 ? 6u : 5u);
    }

    /* Helper macro-like emission for 1 cp.async stage into (wr_a, wr_b) + advance pointers */
    #define EMIT_CP_ASYNC_STAGE() do { \
        ops_sb_puts(&s, "    cp.async.cg.shared.global [%r40], [%rd4], 16;\n"); \
        if (bm == 128) ops_sb_puts(&s, "    cp.async.cg.shared.global [%r40+4096], [%rd5], 16;\n"); \
        ops_sb_puts(&s, \
            "    cp.async.cg.shared.global [%r41], [%rd6], 16;\n" \
            "    @%p10 cp.async.cg.shared.global [%r41+4096], [%rd7], 16;\n" \
            "    cp.async.commit_group;\n" \
            "    add.u64 %rd4, %rd4, 64;\n" \
            "    add.u64 %rd5, %rd5, 64;\n" \
            "    add.u64 %rd6, %rd6, 64;\n" \
            "    add.u64 %rd7, %rd7, 64;\n"); \
    } while (0)

    /* Prologue: issue stage 0 (and stage 1 if num_stages >= 2) */
    ops_sb_puts(&s,
        "    mov.u32 %r40, %r22; mov.u32 %r41, %r23;\n");
    EMIT_CP_ASYNC_STAGE();
    ops_sb_add(&s,
        "    add.u32 %%r40, %%r40, %u; add.u32 %%r41, %%r41, %u;\n"
        "    mov.u32 %%r38, 1;\n"
        "    setp.ge.u32 %%p0, %%r36, 2;\n"
        "    @!%%p0 bra.uni $Lpro_done;\n",
        stage_a, stage_b);
    EMIT_CP_ASYNC_STAGE();
    ops_sb_add(&s,
        "    add.u32 %%r40, %%r40, %u; add.u32 %%r41, %%r41, %u;\n"
        "    mov.u32 %%r38, 2;\n"
        "$Lpro_done:\n"
        "    mov.u32 %%r42, %%r34;\n" /* cur_rd_a */
        "    mov.u32 %%r43, %%r35;\n" /* cur_rd_b */
        "    mov.u32 %%r44, %u;\n"    /* end_a = sh_a + 3*stage_a (offset limit) */
        "    mov.u32 %%r45, %u;\n",   /* end_b = sh_b + 3*stage_b */
        stage_a, stage_b, sh_a_sz, sh_b_sz);

    /* Main K-loop split into branchless hot body (step < num_stages - 2) + tail! */
    const char *mma_op = is_fp8
        ? "mma.sync.aligned.m16n8k32.row.col.f32.e4m3.e4m3.f32"
        : "mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32";

    #define EMIT_COMPUTE_STAGE() do { \
        /* Load k_sub=0 B[0..3] and A[0] */ \
        ops_sb_puts(&s, \
            "    xor.b32 %r46, %r42, 32; xor.b32 %r47, %r43, 32;\n" \
            "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%b0,%b1,%b2,%b3}, [%r43];\n" \
            "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%b4,%b5,%b6,%b7}, [%r43+1024];\n" \
            "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%a0,%a1,%a2,%a3}, [%r42];\n"); \
        for (int mi = 0; mi < nm; ++mi) { \
            int abase = (mi & 1) * 4; \
            int nbase = ((mi + 1) & 1) * 4; \
            if (mi + 1 < nm) { \
                ops_sb_add(&s, \
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%%a%d,%%a%d,%%a%d,%%a%d}, [%%r42+%u];\n", \
                    nbase, nbase + 1, nbase + 2, nbase + 3, (unsigned)((mi + 1) * 1024)); \
            } else { \
                /* Overlap A[0] load for k_sub=1 with final M-tile of k_sub=0! */ \
                ops_sb_add(&s, \
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%%a%d,%%a%d,%%a%d,%%a%d}, [%%r46];\n", \
                    nbase, nbase + 1, nbase + 2, nbase + 3); \
            } \
            for (int ni = 0; ni < 4; ++ni) { \
                int f0 = (mi * 4 + ni) * 4; \
                int b0 = ni * 2; \
                ops_sb_add(&s, \
                    "    %s {%%f%d,%%f%d,%%f%d,%%f%d}, {%%a%d,%%a%d,%%a%d,%%a%d}, {%%b%d,%%b%d}, {%%f%d,%%f%d,%%f%d,%%f%d};\n", \
                    mma_op, f0, f0 + 1, f0 + 2, f0 + 3, abase, abase + 1, abase + 2, abase + 3, \
                    b0, b0 + 1, f0, f0 + 1, f0 + 2, f0 + 3); \
            } \
        } \
        /* k_sub=1: A[0] already loaded into %a0..3 (since nm is even!) */ \
        ops_sb_puts(&s, \
            "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%b0,%b1,%b2,%b3}, [%r47];\n" \
            "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%b4,%b5,%b6,%b7}, [%r47+1024];\n"); \
        for (int mi = 0; mi < nm; ++mi) { \
            int abase = (mi & 1) * 4; \
            int nbase = ((mi + 1) & 1) * 4; \
            if (mi + 1 < nm) { \
                ops_sb_add(&s, \
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%%a%d,%%a%d,%%a%d,%%a%d}, [%%r46+%u];\n", \
                    nbase, nbase + 1, nbase + 2, nbase + 3, (unsigned)((mi + 1) * 1024)); \
            } \
            for (int ni = 0; ni < 4; ++ni) { \
                int f0 = (mi * 4 + ni) * 4; \
                int b0 = ni * 2; \
                ops_sb_add(&s, \
                    "    %s {%%f%d,%%f%d,%%f%d,%%f%d}, {%%a%d,%%a%d,%%a%d,%%a%d}, {%%b%d,%%b%d}, {%%f%d,%%f%d,%%f%d,%%f%d};\n", \
                    mma_op, f0, f0 + 1, f0 + 2, f0 + 3, abase, abase + 1, abase + 2, abase + 3, \
                    b0, b0 + 1, f0, f0 + 1, f0 + 2, f0 + 3); \
            } \
        } \
        ops_sb_add(&s, \
            "    add.u32 %%r37, %%r37, 1;\n" \
            "    add.u32 %%r42, %%r42, %u; add.u32 %%r43, %%r43, %u;\n" \
            "    setp.eq.u32 %%p3, %%r37, 3;\n" \
            "    @%%p3 mov.u32 %%r37, 0;\n" \
            "    @%%p3 sub.u32 %%r42, %%r42, %%r44;\n" \
            "    @%%p3 sub.u32 %%r43, %%r43, %%r45;\n", \
            stage_a, stage_b); \
    } while (0)

    ops_sb_puts(&s,
        "    setp.le.u32 %p0, %r36, 2;\n"
        "    @%p0 bra.uni $Lk_tail;\n"
        "    sub.u32 %r31, %r36, 2;\n" /* hot_iters = num_stages - 2 */
        "$Lk_hot:\n"
        "    cp.async.wait_group 1;\n"
        "    bar.sync 0;\n");
    EMIT_CP_ASYNC_STAGE();
    ops_sb_add(&s,
        "    add.u32 %%r38, %%r38, 1;\n"
        "    add.u32 %%r40, %%r40, %u; add.u32 %%r41, %%r41, %u;\n"
        "    setp.eq.u32 %%p3, %%r38, 3;\n"
        "    @%%p3 mov.u32 %%r38, 0;\n"
        "    @%%p3 sub.u32 %%r40, %%r40, %%r44;\n"
        "    @%%p3 sub.u32 %%r41, %%r41, %%r45;\n",
        stage_a, stage_b);
    EMIT_COMPUTE_STAGE();
    ops_sb_puts(&s,
        "    add.u32 %r39, %r39, 1;\n"
        "    setp.lt.u32 %p0, %r39, %r31;\n"
        "    @%p0 bra.uni $Lk_hot;\n"
        "$Lk_tail:\n"
        "    setp.ge.u32 %p0, %r39, %r36;\n"
        "    @%p0 bra.uni $Lk_done;\n"
        "    add.u32 %r46, %r39, 1;\n"
        "    setp.lt.u32 %p1, %r46, %r36;\n"
        "    @%p1 bra.uni $Ltw1;\n"
        "    cp.async.wait_group 0;\n"
        "    bra.uni $Ltwd;\n"
        "$Ltw1:\n"
        "    cp.async.wait_group 1;\n"
        "$Ltwd:\n"
        "    bar.sync 0;\n");
    EMIT_COMPUTE_STAGE();
    ops_sb_puts(&s,
        "    add.u32 %r39, %r39, 1;\n"
        "    bra.uni $Lk_tail;\n"
        "$Lk_done:\n");

    #undef EMIT_CP_ASYNC_STAGE
    #undef EMIT_COMPUTE_STAGE

    /* Vectorized Epilogue:
     * Lane mapping of mma.sync.m16n8k16 / m16n8k32 C/D fragment:
     *   grp = lane >> 2 (0..7), t2 = (lane & 3) << 1 (0,2,4,6)
     *   c0,c1 -> (row0, col0), (row0, col0+1)
     *   c2,c3 -> (row0+8, col0), (row0+8, col0+1)
     * Fast-path when BF16 out, alpha=1 (applied unconditionally via mul or fast check),
     * beta==0, no bias, no activation -> direct cvt.rn.bf16x2.f32 + st.global.b32! */
    ops_sb_puts(&s,
        "    shr.u32 %r17, %r28, 2;\n"
        "    and.b32 %r18, %r28, 3; shl.b32 %r18, %r18, 1;\n"
        "    add.u32 %r19, %r9,  %r29; add.u32 %r19, %r19, %r17;\n"
        "    add.u32 %r20, %r10, %r30; add.u32 %r20, %r20, %r18;\n"
        "    setp.ge.u32 %p11, %r20, %r1; @%p11 bra $Lepi_exit;\n");
    if (is_splitk) {
        /* Split-K partial store: always raw F32x2 (no alpha/beta; reduce applies alpha & BF16!) */
        for (int mi = 0; mi < nm; ++mi) {
            ops_sb_add(&s,
                "    add.u32 %%r24, %%r19, %u;\n"
                "    add.u32 %%r25, %%r24, 8;\n"
                "    mad.lo.u32 %%r26, %%r24, %%r1, %%r20;\n"
                "    mad.lo.u32 %%r27, %%r25, %%r1, %%r20;\n"
                "    mad.wide.u32 %%rd8, %%r26, 4, %%rd2;\n"
                "    mad.wide.u32 %%rd9, %%r27, 4, %%rd2;\n",
                (unsigned)(mi * 16));
            for (int ni = 0; ni < 4; ++ni) {
                int f0 = (mi * 4 + ni) * 4;
                unsigned boff = (unsigned)(ni * 32);
                ops_sb_add(&s,
                    "    st.global.v2.f32 [%%rd8+%u], {%%f%d, %%f%d};\n"
                    "    st.global.v2.f32 [%%rd9+%u], {%%f%d, %%f%d};\n",
                    boff, f0, f0 + 1, boff, f0 + 2, f0 + 3);
            }
        }
        ops_sb_puts(&s, "$Lepi_exit:\n    ret;\n}\n");
        return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
    }
    ops_sb_puts(&s,
        "    and.b32 %r21, %r3, 4;  setp.ne.u32 %p4, %r21, 0;\n"
        "    setp.ne.f32 %p5, %ft1, 0F00000000;\n"                  /* has_beta */
        "    and.b32 %r22, %r3, 64; setp.ne.u32 %p6, %r22, 0;\n"    /* has_bias */
        "    shr.u32 %r23, %r3, 4;  and.b32 %r23, %r23, 3;\n"       /* epi */
        "    setp.ne.u32 %p7, %r23, 0;\n"                           /* has_epi */
        "    or.pred %p8, %p5, %p6; or.pred %p8, %p8, %p7;\n"       /* any_extra */
        "    @%p8 bra.uni $Lepi_slow;\n"
        "    /* ---- Fast path: pure alpha * acc -> vectorized BF16x2 or F32x2 store ---- */\n"
        "    setp.ne.f32 %p9, %ft0, 0F3f800000;\n"
        "    @!%p4 bra.uni $Lfast_f32;\n");

    /* Fast BF16x2 vectorized store (no alpha mul if alpha == 1.0!) */
    ops_sb_puts(&s, "    @%p9 bra.uni $Lfast_bf16_a;\n");
    for (int mi = 0; mi < nm; ++mi) {
        ops_sb_add(&s,
            "    add.u32 %%r24, %%r19, %u;\n"
            "    add.u32 %%r25, %%r24, 8;\n"
            "    mad.lo.u32 %%r26, %%r24, %%r1, %%r20;\n"
            "    mad.lo.u32 %%r27, %%r25, %%r1, %%r20;\n"
            "    mad.wide.u32 %%rd8, %%r26, 2, %%rd2;\n"
            "    mad.wide.u32 %%rd9, %%r27, 2, %%rd2;\n",
            (unsigned)(mi * 16));
        for (int ni = 0; ni < 4; ++ni) {
            int f0 = (mi * 4 + ni) * 4;
            unsigned boff = (unsigned)(ni * 16); /* 8 bf16 cols = 16 bytes */
            ops_sb_add(&s,
                "    cvt.rn.bf16x2.f32 %%pk0, %%f%d, %%f%d; st.global.b32 [%%rd8+%u], %%pk0;\n"
                "    cvt.rn.bf16x2.f32 %%pk1, %%f%d, %%f%d; st.global.b32 [%%rd9+%u], %%pk1;\n",
                f0 + 1, f0, boff, f0 + 3, f0 + 2, boff);
        }
    }
    ops_sb_puts(&s, "    ret;\n$Lfast_bf16_a:\n");
    for (int mi = 0; mi < nm; ++mi) {
        ops_sb_add(&s,
            "    add.u32 %%r24, %%r19, %u;\n"
            "    add.u32 %%r25, %%r24, 8;\n"
            "    mad.lo.u32 %%r26, %%r24, %%r1, %%r20;\n"
            "    mad.lo.u32 %%r27, %%r25, %%r1, %%r20;\n"
            "    mad.wide.u32 %%rd8, %%r26, 2, %%rd2;\n"
            "    mad.wide.u32 %%rd9, %%r27, 2, %%rd2;\n",
            (unsigned)(mi * 16));
        for (int ni = 0; ni < 4; ++ni) {
            int f0 = (mi * 4 + ni) * 4;
            unsigned boff = (unsigned)(ni * 16);
            ops_sb_add(&s,
                "    mul.f32 %%f%d, %%f%d, %%ft0; mul.f32 %%f%d, %%f%d, %%ft0;\n"
                "    cvt.rn.bf16x2.f32 %%pk0, %%f%d, %%f%d; st.global.b32 [%%rd8+%u], %%pk0;\n"
                "    mul.f32 %%f%d, %%f%d, %%ft0; mul.f32 %%f%d, %%f%d, %%ft0;\n"
                "    cvt.rn.bf16x2.f32 %%pk1, %%f%d, %%f%d; st.global.b32 [%%rd9+%u], %%pk1;\n",
                f0, f0, f0 + 1, f0 + 1, f0 + 1, f0, boff,
                f0 + 2, f0 + 2, f0 + 3, f0 + 3, f0 + 3, f0 + 2, boff);
        }
    }
    ops_sb_puts(&s, "    ret;\n$Lfast_f32:\n");
    for (int mi = 0; mi < nm; ++mi) {
        ops_sb_add(&s,
            "    add.u32 %%r24, %%r19, %u;\n"
            "    add.u32 %%r25, %%r24, 8;\n"
            "    mad.lo.u32 %%r26, %%r24, %%r1, %%r20;\n"
            "    mad.lo.u32 %%r27, %%r25, %%r1, %%r20;\n"
            "    mad.wide.u32 %%rd8, %%r26, 4, %%rd2;\n"
            "    mad.wide.u32 %%rd9, %%r27, 4, %%rd2;\n",
            (unsigned)(mi * 16));
        for (int ni = 0; ni < 4; ++ni) {
            int f0 = (mi * 4 + ni) * 4;
            unsigned boff = (unsigned)(ni * 32); /* 8 f32 cols = 32 bytes */
            ops_sb_add(&s,
                "    mul.f32 %%f%d, %%f%d, %%ft0; mul.f32 %%f%d, %%f%d, %%ft0;\n"
                "    st.global.v2.f32 [%%rd8+%u], {%%f%d, %%f%d};\n"
                "    mul.f32 %%f%d, %%f%d, %%ft0; mul.f32 %%f%d, %%f%d, %%ft0;\n"
                "    st.global.v2.f32 [%%rd9+%u], {%%f%d, %%f%d};\n",
                f0, f0, f0 + 1, f0 + 1, boff, f0, f0 + 1,
                f0 + 2, f0 + 2, f0 + 3, f0 + 3, boff, f0 + 2, f0 + 3);
        }
    }
    ops_sb_puts(&s, "    ret;\n$Lepi_slow:\n");

    /* General epilogue supporting beta + bias + SiLU/ReLU^2 + BF16/F32 */
    for (int mi = 0; mi < nm; ++mi) {
        for (int ni = 0; ni < 4; ++ni) {
            int f0 = (mi * 4 + ni) * 4;
            int id = mi * 4 + ni;
            ops_sb_add(&s,
                "    add.u32 %%r24, %%r19, %u; add.u32 %%r25, %%r24, 8; add.u32 %%r26, %%r20, %u;\n"
                "    mad.lo.u32 %%r27, %%r24, %%r1, %%r26; mad.lo.u32 %%r28, %%r25, %%r1, %%r26;\n"
                "    mul.f32 %%f%d, %%f%d, %%ft0; mul.f32 %%f%d, %%f%d, %%ft0;\n"
                "    mul.f32 %%f%d, %%f%d, %%ft0; mul.f32 %%f%d, %%f%d, %%ft0;\n"
                "    @!%%p5 bra $Lnb_%d;\n"
                "    @%%p4 bra $Lbb_%d;\n"
                "    mad.wide.u32 %%rd8, %%r27, 4, %%rd2; ld.global.v2.f32 {%%ft2,%%ft3}, [%%rd8];\n"
                "    mad.wide.u32 %%rd9, %%r28, 4, %%rd2; ld.global.v2.f32 {%%ft4,%%ft5}, [%%rd9]; bra $Lba_%d;\n"
                "$Lbb_%d:\n"
                "    mad.wide.u32 %%rd8, %%r27, 2, %%rd2; ld.global.b32 %%pk0, [%%rd8];\n"
                "    shl.b32 %%r31, %%pk0, 16; mov.b32 %%ft2, %%r31; and.b32 %%r32, %%pk0, 0xffff0000; mov.b32 %%ft3, %%r32;\n"
                "    mad.wide.u32 %%rd9, %%r28, 2, %%rd2; ld.global.b32 %%pk1, [%%rd9];\n"
                "    shl.b32 %%r31, %%pk1, 16; mov.b32 %%ft4, %%r31; and.b32 %%r32, %%pk1, 0xffff0000; mov.b32 %%ft5, %%r32;\n"
                "$Lba_%d:\n"
                "    fma.rn.f32 %%f%d, %%ft1, %%ft2, %%f%d; fma.rn.f32 %%f%d, %%ft1, %%ft3, %%f%d;\n"
                "    fma.rn.f32 %%f%d, %%ft1, %%ft4, %%f%d; fma.rn.f32 %%f%d, %%ft1, %%ft5, %%f%d;\n"
                "$Lnb_%d:\n"
                "    @!%%p6 bra $Lnbi_%d;\n"
                "    mad.wide.u32 %%rd10, %%r26, 4, %%rd3; ld.global.v2.f32 {%%ft2,%%ft3}, [%%rd10];\n"
                "    add.f32 %%f%d, %%f%d, %%ft2; add.f32 %%f%d, %%f%d, %%ft3;\n"
                "    add.f32 %%f%d, %%f%d, %%ft2; add.f32 %%f%d, %%f%d, %%ft3;\n"
                "$Lnbi_%d:\n",
                (unsigned)(mi * 16), (unsigned)(ni * 8),
                f0, f0, f0 + 1, f0 + 1, f0 + 2, f0 + 2, f0 + 3, f0 + 3,
                id, id, id, id, id,
                f0, f0, f0 + 1, f0 + 1, f0 + 2, f0 + 2, f0 + 3, f0 + 3,
                id, id,
                f0, f0, f0 + 1, f0 + 1, f0 + 2, f0 + 2, f0 + 3, f0 + 3,
                id);
            for (int e = 0; e < 4; ++e) {
                char fn[16], ln[24];
                snprintf(fn, sizeof(fn), "%%f%d", f0 + e);
                snprintf(ln, sizeof(ln), "ef_%d_%d", id, e);
                ops_nv_emit_epilogue(&s, fn, "%r23", ln);
            }
            ops_sb_add(&s,
                "    @%%p4 bra $Lsbf_%d;\n"
                "    mad.wide.u32 %%rd8, %%r27, 4, %%rd2; st.global.v2.f32 [%%rd8], {%%f%d,%%f%d};\n"
                "    mad.wide.u32 %%rd9, %%r28, 4, %%rd2; st.global.v2.f32 [%%rd9], {%%f%d,%%f%d};\n"
                "    bra $Lsd_%d;\n"
                "$Lsbf_%d:\n"
                "    mad.wide.u32 %%rd8, %%r27, 2, %%rd2; cvt.rn.bf16x2.f32 %%pk0, %%f%d, %%f%d; st.global.b32 [%%rd8], %%pk0;\n"
                "    mad.wide.u32 %%rd9, %%r28, 2, %%rd2; cvt.rn.bf16x2.f32 %%pk1, %%f%d, %%f%d; st.global.b32 [%%rd9], %%pk1;\n"
                "$Lsd_%d:\n",
                id, f0, f0 + 1, f0 + 2, f0 + 3, id,
                id, f0 + 1, f0, f0 + 3, f0 + 2, id);
        }
    }
    ops_sb_puts(&s, "$Lepi_exit:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

/* ---- Vectorized 128-bit Warp-Cooperative Small-M (M=1..16) BF16 GEMV/GEMM ----
 * Block: 128 threads (4 warps).
 * Grid:  (ceil(N / 4), 1, 1) -> 1 warp per output column n!
 * Each warp loads weight row B[n, k..k+7] ONCE via 128-bit ld.global.v4.b32
 * (8 BF16 elements = 16 bytes/thread = 512 bytes/warp/iter) and multiplies
 * against up to 8 tokens m=m0..m0+7 in registers!
 * For M=1, unrolls 2x in K (16 BF16 = 32B/thread = 1 KiB/warp/iter) to saturate
 * Blackwell's 1.79 TB/s GDDR7 and 4+ TB/s L2 cache! */
static char *gen_nv_fast_bf16_small_m(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_nv_fast_bf16_small_m", 64u, 128u);
    ops_sb_puts(&s,
        "    .reg .pred %p<10>, %p_rt0;\n"
        "    .reg .b16  %h<4>;\n"
        "    .reg .b32  %wb<8>, %wa<4>;\n"
        "    .reg .u32  %r<28>, %r_rt<3>;\n"
        "    .reg .u64  %rd<20>;\n"
        "    .reg .f32  %f<24>, %acc<8>, %f_rt0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* a_va */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* b_va (N x K) */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* c_va */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* bias_va */
        "    ld.param.u32 %r0,  [ka+32];\n"  /* M (1..16) */
        "    ld.param.u32 %r1,  [ka+36];\n"  /* N */
        "    ld.param.u32 %r2,  [ka+40];\n"  /* K (multiple of 8) */
        "    ld.param.u32 %r3,  [ka+44];\n"  /* flags */
        "    ld.param.f32 %f0,  [ka+48];\n"  /* alpha */
        "    ld.param.f32 %f1,  [ka+52];\n"  /* beta */
        "    mov.u32 %r4, %tid.x;\n"
        "    shr.u32 %r5, %r4, 5;\n"         /* warp 0..3 */
        "    and.b32 %r6, %r4, 31;\n"        /* lane 0..31 */
        "    mov.u32 %r7, %ctaid.x; shl.b32 %r7, %r7, 2; add.u32 %r7, %r7, %r5;\n" /* n = cta*4 + warp */
        "    setp.ge.u32 %p0, %r7, %r1; @%p0 bra $Ldone;\n"
        "    and.b32 %r8, %r3, 4; setp.ne.u32 %p2, %r8, 0;\n" /* out_bf16 */
        "    shl.b32 %r9, %r2, 1; cvt.u64.u32 %rd4, %r9;\n"   /* row_bytes = K * 2 */
        "    mad.wide.u32 %rd5, %r7, %r9, %rd1;\n"            /* b_row = b_va + n * K * 2 */
        "    setp.eq.u32 %p1, %r0, 1; @!%p1 bra $Lmulti_m;\n"
        "    /* ---- Ultra-fast M=1 GEMV (128-bit v4.b32, 2x unrolled = 1 KiB/warp/iter) ---- */\n"
        "    mov.f32 %acc0, 0F00000000; mov.f32 %acc1, 0F00000000;\n"
        "    shl.b32 %r10, %r6, 3;\n"        /* k = lane * 8 */
        "    cvt.u64.u32 %rd6, %r10; shl.b64 %rd6, %rd6, 1;\n"
        "    add.u64 %rd7, %rd0, %rd6;\n"    /* a_ptr */
        "    add.u64 %rd8, %rd5, %rd6;\n"    /* b_ptr */
        "    add.u32 %r11, %r10, 256;\n"
        "$Lm1_u2:\n"
        "    setp.ge.u32 %p0, %r11, %r2; @%p0 bra $Lm1_tail;\n"
        "    ld.global.nc.v4.b32 {%wa0,%wa1,%wa2,%wa3}, [%rd7];\n"
        "    ld.global.cs.v4.b32 {%wb0,%wb1,%wb2,%wb3}, [%rd8];\n"
        "    ld.global.nc.v4.b32 {%wb4,%wb5,%wb6,%wb7}, [%rd7+512];\n");
    /* First 8 BF16s -> %acc0 */
    for (int i = 0; i < 4; ++i) {
        ops_sb_add(&s,
            "    shl.b32 %%r12, %%wa%d, 16; mov.b32 %%f2, %%r12; shl.b32 %%r13, %%wb%d, 16; mov.b32 %%f3, %%r13; fma.rn.f32 %%acc0, %%f2, %%f3, %%acc0;\n"
            "    and.b32 %%r12, %%wa%d, 0xffff0000; mov.b32 %%f4, %%r12; and.b32 %%r13, %%wb%d, 0xffff0000; mov.b32 %%f5, %%r13; fma.rn.f32 %%acc1, %%f4, %%f5, %%acc1;\n",
            i, i, i, i);
    }
    ops_sb_puts(&s,
        "    ld.global.cs.v4.b32 {%wb0,%wb1,%wb2,%wb3}, [%rd8+512];\n");
    for (int i = 0; i < 4; ++i) {
        ops_sb_add(&s,
            "    shl.b32 %%r12, %%wb%d, 16; mov.b32 %%f2, %%r12; shl.b32 %%r13, %%wb%d, 16; mov.b32 %%f3, %%r13; fma.rn.f32 %%acc0, %%f2, %%f3, %%acc0;\n"
            "    and.b32 %%r12, %%wb%d, 0xffff0000; mov.b32 %%f4, %%r12; and.b32 %%r13, %%wb%d, 0xffff0000; mov.b32 %%f5, %%r13; fma.rn.f32 %%acc1, %%f4, %%f5, %%acc1;\n",
            i + 4, i, i + 4, i);
    }
    ops_sb_puts(&s,
        "    add.u64 %rd7, %rd7, 1024; add.u64 %rd8, %rd8, 1024;\n"
        "    add.u32 %r10, %r10, 512;  add.u32 %r11, %r11, 512; bra $Lm1_u2;\n"
        "$Lm1_tail:\n"
        "    setp.ge.u32 %p0, %r10, %r2; @%p0 bra $Lm1_red;\n"
        "    ld.global.nc.v4.b32 {%wa0,%wa1,%wa2,%wa3}, [%rd7];\n"
        "    ld.global.cs.v4.b32 {%wb0,%wb1,%wb2,%wb3}, [%rd8];\n");
    for (int i = 0; i < 4; ++i) {
        ops_sb_add(&s,
            "    shl.b32 %%r12, %%wa%d, 16; mov.b32 %%f2, %%r12; shl.b32 %%r13, %%wb%d, 16; mov.b32 %%f3, %%r13; fma.rn.f32 %%acc0, %%f2, %%f3, %%acc0;\n"
            "    and.b32 %%r12, %%wa%d, 0xffff0000; mov.b32 %%f4, %%r12; and.b32 %%r13, %%wb%d, 0xffff0000; mov.b32 %%f5, %%r13; fma.rn.f32 %%acc1, %%f4, %%f5, %%acc1;\n",
            i, i, i, i);
    }
    ops_sb_puts(&s,
        "    add.u64 %rd7, %rd7, 512; add.u64 %rd8, %rd8, 512; add.u32 %r10, %r10, 256; bra $Lm1_tail;\n"
        "$Lm1_red:\n"
        "    add.f32 %acc0, %acc0, %acc1;\n"
        "    mov.b32 %r12, %acc0; shfl.sync.bfly.b32 %r13, %r12, 16, 0x1f, 0xffffffff; mov.b32 %f2, %r13; add.f32 %acc0, %acc0, %f2;\n"
        "    mov.b32 %r12, %acc0; shfl.sync.bfly.b32 %r13, %r12, 8,  0x1f, 0xffffffff; mov.b32 %f2, %r13; add.f32 %acc0, %acc0, %f2;\n"
        "    mov.b32 %r12, %acc0; shfl.sync.bfly.b32 %r13, %r12, 4,  0x1f, 0xffffffff; mov.b32 %f2, %r13; add.f32 %acc0, %acc0, %f2;\n"
        "    mov.b32 %r12, %acc0; shfl.sync.bfly.b32 %r13, %r12, 2,  0x1f, 0xffffffff; mov.b32 %f2, %r13; add.f32 %acc0, %acc0, %f2;\n"
        "    mov.b32 %r12, %acc0; shfl.sync.bfly.b32 %r13, %r12, 1,  0x1f, 0xffffffff; mov.b32 %f2, %r13; add.f32 %acc0, %acc0, %f2;\n"
        "    setp.ne.u32 %p0, %r6, 0; @%p0 bra $Ldone;\n"
        "    mul.f32 %acc0, %acc0, %f0;\n"
        "    setp.ne.f32 %p3, %f1, 0F00000000; @!%p3 bra $Lm1_nb;\n"
        "    @%p2 bra $Lm1_bbf;\n"
        "    mad.wide.u32 %rd9, %r7, 4, %rd2; ld.global.f32 %f3, [%rd9]; bra $Lm1_ba;\n"
        "$Lm1_bbf:\n"
        "    mad.wide.u32 %rd9, %r7, 2, %rd2; ld.global.u16 %h0, [%rd9]; cvt.u32.u16 %r14, %h0; shl.b32 %r14, %r14, 16; mov.b32 %f3, %r14;\n"
        "$Lm1_ba:\n    fma.rn.f32 %acc0, %f1, %f3, %acc0;\n"
        "$Lm1_nb:\n"
        "    and.b32 %r15, %r3, 64; setp.eq.u32 %p4, %r15, 0; @%p4 bra $Lm1_nbi;\n"
        "    mad.wide.u32 %rd9, %r7, 4, %rd3; ld.global.f32 %f3, [%rd9]; add.f32 %acc0, %acc0, %f3;\n"
        "$Lm1_nbi:\n"
        "    shr.u32 %r16, %r3, 4; and.b32 %r16, %r16, 3;\n");
    ops_nv_emit_epilogue(&s, "%acc0", "%r16", "sm1");
    ops_sb_puts(&s,
        "    @%p2 bra $Lm1_sbf;\n"
        "    mad.wide.u32 %rd9, %r7, 4, %rd2; st.global.f32 [%rd9], %acc0; ret;\n"
        "$Lm1_sbf:\n"
        "    cvt.rn.bf16.f32 %h0, %acc0; mad.wide.u32 %rd9, %r7, 2, %rd2; st.global.u16 [%rd9], %h0; ret;\n"
        "    /* ---- Multi-M (M = 2..16): 1 pass over weight row B[n] per 8 tokens! ---- */\n"
        "$Lmulti_m:\n"
        "    mov.u32 %r20, 0;\n" /* m0 = 0, step 8 */
        "$Lm0_loop:\n"
        "    setp.ge.u32 %p0, %r20, %r0; @%p0 bra $Ldone;\n"
        "    sub.u32 %r21, %r0, %r20; min.u32 %r21, %r21, 8;\n" /* mb = min(8, M - m0) */
        "    mov.f32 %acc0, 0F00000000; mov.f32 %acc1, 0F00000000; mov.f32 %acc2, 0F00000000; mov.f32 %acc3, 0F00000000;\n"
        "    mov.f32 %acc4, 0F00000000; mov.f32 %acc5, 0F00000000; mov.f32 %acc6, 0F00000000; mov.f32 %acc7, 0F00000000;\n"
        "    shl.b32 %r10, %r6, 3;\n" /* k = lane * 8 */
        "    cvt.u64.u32 %rd6, %r10; shl.b64 %rd6, %rd6, 1;\n"
        "    add.u64 %rd8, %rd5, %rd6;\n" /* b_ptr */
        "    mad.wide.u32 %rd7, %r20, %r9, %rd0; add.u64 %rd7, %rd7, %rd6;\n" /* a_ptr[m0] */
        "    /* Precompute a_ptr[m0+0..7] once before K-loop and reuse! */\n"
        "    add.u64 %rd11, %rd7,  %rd4;\n"
        "    add.u64 %rd12, %rd11, %rd4;\n"
        "    add.u64 %rd13, %rd12, %rd4;\n"
        "    add.u64 %rd14, %rd13, %rd4;\n"
        "    add.u64 %rd15, %rd14, %rd4;\n"
        "    add.u64 %rd16, %rd15, %rd4;\n"
        "    add.u64 %rd17, %rd16, %rd4;\n"
        "    setp.eq.u32 %p6, %r21, 8; @%p6 bra $Lmm8_k;\n"
        "    setp.eq.u32 %p6, %r21, 4; @%p6 bra $Lmm4_k;\n"
        "    setp.eq.u32 %p6, %r21, 5; @%p6 bra $Lmm5_k;\n"
        "    bra $Lmm_k;\n"
        "$Lmm8_k:\n"
        "    setp.ge.u32 %p0, %r10, %r2; @%p0 bra $Lmm_red;\n"
        "    ld.global.cs.v4.b32 {%wb0,%wb1,%wb2,%wb3}, [%rd8];\n");
    for (int i = 0; i < 4; ++i) {
        ops_sb_add(&s,
            "    shl.b32 %%r12, %%wb%d, 16; mov.b32 %%f%d, %%r12;\n"
            "    and.b32 %%r13, %%wb%d, 0xffff0000; mov.b32 %%f%d, %%r13;\n",
            i, 8 + i * 2, i, 9 + i * 2);
    }
    static const int a_rd[8] = { 7, 11, 12, 13, 14, 15, 16, 17 };
    for (int m = 0; m < 8; ++m) {
        ops_sb_add(&s, "    ld.global.nc.v4.b32 {%%wa0,%%wa1,%%wa2,%%wa3}, [%%rd%d];\n", a_rd[m]);
        for (int i = 0; i < 4; ++i) {
            ops_sb_add(&s,
                "    shl.b32 %%r12, %%wa%d, 16; mov.b32 %%f2, %%r12; fma.rn.f32 %%acc%d, %%f2, %%f%d, %%acc%d;\n"
                "    and.b32 %%r13, %%wa%d, 0xffff0000; mov.b32 %%f3, %%r13; fma.rn.f32 %%acc%d, %%f3, %%f%d, %%acc%d;\n",
                i, m, 8 + i * 2, m, i, m, 9 + i * 2, m);
        }
        ops_sb_add(&s, "    add.u64 %%rd%d, %%rd%d, 512;\n", a_rd[m], a_rd[m]);
    }
    ops_sb_puts(&s,
        "    add.u64 %rd8, %rd8, 512; add.u32 %r10, %r10, 256; bra $Lmm8_k;\n");
    /* Dedicated branchless MTP-3 (M=4) and MTP-4 (M=5) K-loops! */
    for (int mk = 4; mk <= 5; ++mk) {
        ops_sb_add(&s,
            "$Lmm%d_k:\n"
            "    setp.ge.u32 %%p0, %%r10, %%r2; @%%p0 bra $Lmm_red;\n"
            "    ld.global.cs.v4.b32 {%%wb0,%%wb1,%%wb2,%%wb3}, [%%rd8];\n", mk);
        for (int i = 0; i < 4; ++i) {
            ops_sb_add(&s,
                "    shl.b32 %%r12, %%wb%d, 16; mov.b32 %%f%d, %%r12;\n"
                "    and.b32 %%r13, %%wb%d, 0xffff0000; mov.b32 %%f%d, %%r13;\n",
                i, 8 + i * 2, i, 9 + i * 2);
        }
        for (int m = 0; m < mk; ++m) {
            ops_sb_add(&s, "    ld.global.nc.v4.b32 {%%wa0,%%wa1,%%wa2,%%wa3}, [%%rd%d];\n", a_rd[m]);
            for (int i = 0; i < 4; ++i) {
                ops_sb_add(&s,
                    "    shl.b32 %%r12, %%wa%d, 16; mov.b32 %%f2, %%r12; fma.rn.f32 %%acc%d, %%f2, %%f%d, %%acc%d;\n"
                    "    and.b32 %%r13, %%wa%d, 0xffff0000; mov.b32 %%f3, %%r13; fma.rn.f32 %%acc%d, %%f3, %%f%d, %%acc%d;\n",
                    i, m, 8 + i * 2, m, i, m, 9 + i * 2, m);
            }
            ops_sb_add(&s, "    add.u64 %%rd%d, %%rd%d, 512;\n", a_rd[m], a_rd[m]);
        }
        ops_sb_add(&s,
            "    add.u64 %%rd8, %%rd8, 512; add.u32 %%r10, %%r10, 256; bra $Lmm%d_k;\n", mk);
    }
    ops_sb_puts(&s,
        "$Lmm_k:\n"
        "    setp.ge.u32 %p0, %r10, %r2; @%p0 bra $Lmm_red;\n"
        "    ld.global.cs.v4.b32 {%wb0,%wb1,%wb2,%wb3}, [%rd8];\n");
    /* Unpack B[n, k..k+7] into %f8..%f15 ONCE! */
    for (int i = 0; i < 4; ++i) {
        ops_sb_add(&s,
            "    shl.b32 %%r12, %%wb%d, 16; mov.b32 %%f%d, %%r12;\n"
            "    and.b32 %%r13, %%wb%d, 0xffff0000; mov.b32 %%f%d, %%r13;\n",
            i, 8 + i * 2, i, 9 + i * 2);
    }
    ops_sb_puts(&s, "    mov.u64 %rd10, %rd7;\n");
    for (int m = 0; m < 8; ++m) {
        ops_sb_add(&s,
            "    setp.le.u32 %%p5, %%r21, %d; @%%p5 bra $Lmm_kd;\n"
            "    ld.global.nc.v4.b32 {%%wa0,%%wa1,%%wa2,%%wa3}, [%%rd10];\n", m);
        for (int i = 0; i < 4; ++i) {
            ops_sb_add(&s,
                "    shl.b32 %%r12, %%wa%d, 16; mov.b32 %%f2, %%r12; fma.rn.f32 %%acc%d, %%f2, %%f%d, %%acc%d;\n"
                "    and.b32 %%r13, %%wa%d, 0xffff0000; mov.b32 %%f3, %%r13; fma.rn.f32 %%acc%d, %%f3, %%f%d, %%acc%d;\n",
                i, m, 8 + i * 2, m, i, m, 9 + i * 2, m);
        }
        ops_sb_puts(&s, "    add.u64 %rd10, %rd10, %rd4;\n");
    }
    ops_sb_puts(&s,
        "$Lmm_kd:\n"
        "    add.u64 %rd7, %rd7, 512; add.u64 %rd8, %rd8, 512; add.u32 %r10, %r10, 256; bra $Lmm_k;\n"
        "$Lmm_red:\n");
    for (int m = 0; m < 8; ++m) {
        ops_sb_add(&s,
            "    setp.le.u32 %%p5, %%r21, %d; @%%p5 bra $Lmm_next;\n"
            "    mov.b32 %%r12, %%acc%d; shfl.sync.bfly.b32 %%r13, %%r12, 16, 0x1f, 0xffffffff; mov.b32 %%f2, %%r13; add.f32 %%acc%d, %%acc%d, %%f2;\n"
            "    mov.b32 %%r12, %%acc%d; shfl.sync.bfly.b32 %%r13, %%r12, 8,  0x1f, 0xffffffff; mov.b32 %%f2, %%r13; add.f32 %%acc%d, %%acc%d, %%f2;\n"
            "    mov.b32 %%r12, %%acc%d; shfl.sync.bfly.b32 %%r13, %%r12, 4,  0x1f, 0xffffffff; mov.b32 %%f2, %%r13; add.f32 %%acc%d, %%acc%d, %%f2;\n"
            "    mov.b32 %%r12, %%acc%d; shfl.sync.bfly.b32 %%r13, %%r12, 2,  0x1f, 0xffffffff; mov.b32 %%f2, %%r13; add.f32 %%acc%d, %%acc%d, %%f2;\n"
            "    mov.b32 %%r12, %%acc%d; shfl.sync.bfly.b32 %%r13, %%r12, 1,  0x1f, 0xffffffff; mov.b32 %%f2, %%r13; add.f32 %%acc%d, %%acc%d, %%f2;\n"
            "    setp.ne.u32 %%p6, %%r6, 0; @%%p6 bra $Lmm_st_%d;\n"
            "    mul.f32 %%acc%d, %%acc%d, %%f0;\n"
            "    add.u32 %%r22, %%r20, %d; mad.lo.u32 %%r23, %%r22, %%r1, %%r7;\n"
            "    and.b32 %%r15, %%r3, 64; setp.eq.u32 %%p4, %%r15, 0; @%%p4 bra $Lmm_nbi_%d;\n"
            "    mad.wide.u32 %%rd9, %%r7, 4, %%rd3; ld.global.f32 %%f3, [%%rd9]; add.f32 %%acc%d, %%acc%d, %%f3;\n"
            "$Lmm_nbi_%d:\n"
            "    shr.u32 %%r16, %%r3, 4; and.b32 %%r16, %%r16, 3;\n",
            m,
            m, m, m, m, m, m, m, m, m, m, m, m, m, m, m,
            m, m, m, m, m, m, m, m);
        char fn[16], ln[24];
        snprintf(fn, sizeof(fn), "%%acc%d", m);
        snprintf(ln, sizeof(ln), "smm_%d", m);
        ops_nv_emit_epilogue(&s, fn, "%r16", ln);
        ops_sb_add(&s,
            "    @%%p2 bra $Lmm_sbf_%d;\n"
            "    mad.wide.u32 %%rd9, %%r23, 4, %%rd2; st.global.f32 [%%rd9], %%acc%d; bra $Lmm_st_%d;\n"
            "$Lmm_sbf_%d:\n"
            "    cvt.rn.bf16.f32 %%h0, %%acc%d; mad.wide.u32 %%rd9, %%r23, 2, %%rd2; st.global.u16 [%%rd9], %%h0;\n"
            "$Lmm_st_%d:\n",
            m, m, m, m, m, m);
    }
    ops_sb_puts(&s,
        "$Lmm_next:\n"
        "    add.u32 %r20, %r20, 8; bra $Lm0_loop;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

/* ---- Blackwell Tensor Core FlashAttention-2/3 Forward (D=128, BF16) ----
 * Block: 128 threads (4 warps), Br=64 (16 Q-rows/warp), Bc=64, D=128.
 * SMEM:  sh_k[16 KiB] + sh_v[16 KiB] = 32 KiB (2 CTAs/SM on 100 KiB SMEM!).
 * Q stays 100% resident in warp registers (%qa0..31); K and V are double-buffered
 * via cp.async.cg.shared.global overlapped with 64+64 Tensor Core MMAs per tile.
 * Supports causal, non-causal, sliding-window, and arbitrary GQA ratios (16:1, 9:1, 8:1). */
static char *gen_nv_fast_fa_fwd_mma_d128(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_nv_fa_fwd_mma_d128", 112u, 128u);
    ops_sb_puts(&s,
        "    .shared .align 128 .b8 sh_k[16384];\n"
        "    .shared .align 128 .b8 sh_v[16384];\n"
        "    .reg .pred %p<10>;\n"
        "    .reg .b32  %qa<32>, %kb<8>, %pa<16>, %pk<2>;\n"
        "    .reg .u32  %r<44>;\n"
        "    .reg .u64  %rd<16>;\n"
        "    .reg .f32  %o<64>, %s<32>, %m<4>, %l<4>, %ft<10>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* Q */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* K */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* V */
        "    ld.param.u64 %rd4, [ka+32];\n"  /* O */
        "    ld.param.u64 %rd5, [ka+40];\n"  /* LSE */
        "    ld.param.u32 %r0,  [ka+84];\n"  /* Hq */
        "    ld.param.u32 %r1,  [ka+88];\n"  /* Hkv */
        "    ld.param.u32 %r2,  [ka+92];\n"  /* S (multiple of 64) */
        "    ld.param.u32 %r4,  [ka+100];\n" /* window_size */
        "    ld.param.f32 %ft0, [ka+104];\n" /* sm_scale */
        "    ld.param.u32 %r5,  [ka+108];\n" /* flags: bit1=causal */
        "    mul.f32 %ft1, %ft0, 0F3fb8aa3b;\n" /* sm_scale * log2(e) */
        "    mov.u32 %r6, %tid.x;\n"
        "    shr.u32 %r7, %r6, 5;\n"         /* warp 0..3 */
        "    and.b32 %r8, %r6, 31;\n"        /* lane 0..31 */
        "    /* Reverse Q-tile scheduling for causal wave load balancing */\n"
        "    shr.u32 %r9, %r2, 6;\n"         /* num_qt = S / 64 */
        "    mov.u32 %r10, %ctaid.x;\n"
        "    sub.u32 %r11, %r9, 1; sub.u32 %r10, %r11, %r10;\n" /* qt = (num_qt - 1) - ctaid.x */
        "    shl.b32 %r12, %r10, 6;\n"       /* q_row0 = qt * 64 */
        "    mov.u32 %r13, %ctaid.y;\n"      /* hq */
        "    mov.u32 %r14, %ctaid.z;\n"      /* b */
        "    div.u32 %r15, %r0, %r1; div.u32 %r15, %r13, %r15;\n" /* hkv */
        "    /* KV block range [kv_lo, kv_hi) */\n"
        "    mov.u32 %r16, 0; mov.u32 %r17, %r9;\n"
        "    and.b32 %r18, %r5, 2; setp.ne.u32 %p1, %r18, 0;\n" /* is_causal */
        "    @%p1 add.u32 %r17, %r10, 1;\n"
        "    setp.ne.u32 %p2, %r4, 0;\n"     /* has_window */
        "    @!%p2 bra.uni $Lno_win;\n"
        "    setp.gt.u32 %p3, %r12, %r4;\n"
        "    mov.u32 %r19, 0;\n"
        "    @%p3 sub.u32 %r19, %r12, %r4;\n"
        "    shr.u32 %r16, %r19, 6;\n"
        "$Lno_win:\n"
        "    /* Compute base pointers for Q[b, hq, q_row0, 0] and K/V[b, hkv, kv_lo*64, 0] */\n"
        "    mad.lo.u32 %r20, %r14, %r0, %r13; mad.lo.u32 %r21, %r20, %r2, %r12;\n" /* q_tok_off */
        "    cvt.u64.u32 %rd6, %r21; shl.b64 %rd6, %rd6, 8;\n" /* * 256 bytes (128 bf16) */
        "    add.u64 %rd7, %rd0, %rd6;\n"    /* q_tile_ptr */
        "    add.u64 %rd8, %rd4, %rd6;\n"    /* o_tile_ptr */
        "    mad.lo.u32 %r22, %r14, %r1, %r15; mul.lo.u32 %r22, %r22, %r2;\n"
        "    shl.b32 %r23, %r16, 6; add.u32 %r22, %r22, %r23;\n"
        "    cvt.u64.u32 %rd6, %r22; shl.b64 %rd6, %rd6, 8;\n"
        "    add.u64 %rd9,  %rd1, %rd6;\n"   /* k_ptr */
        "    add.u64 %rd10, %rd2, %rd6;\n"   /* v_ptr */
        "    /* Cooperative 128-thread cp.async offsets: r_base = tid>>4 (0..7), c = tid&15 (0..15) */\n"
        "    shr.u32 %r24, %r6, 4;\n"        /* r_base 0..7 */
        "    and.b32 %r25, %r6, 15;\n"       /* c 0..15 */
        "    xor.b32 %r26, %r25, %r24;\n"    /* c_swiz = c ^ r_base */
        "    shl.b32 %r27, %r24, 8; shl.b32 %r28, %r26, 4; add.u32 %r27, %r27, %r28;\n" /* s_wr_off */
        "    mov.u32 %r29, sh_k; add.u32 %r29, %r29, %r27;\n" /* sh_k_wr */
        "    mov.u32 %r30, sh_v; add.u32 %r30, %r30, %r27;\n" /* sh_v_wr */
        "    shl.b32 %r27, %r24, 8; shl.b32 %r28, %r25, 4; add.u32 %r27, %r27, %r28;\n" /* g_ld_off */
        "    cvt.u64.u32 %rd11, %r27;\n"
        "    add.u64 %rd7,  %rd7,  %rd11;\n" /* q_ld_ptr */
        "    add.u64 %rd9,  %rd9,  %rd11;\n" /* k_ld_ptr */
        "    add.u64 %rd10, %rd10, %rd11;\n" /* v_ld_ptr */
        "    /* Prologue: cp.async Q into sh_k, load into %qa0..31 */\n");
    for (int st = 0; st < 8; ++st) {
        unsigned off = (unsigned)(st * 2048);
        ops_sb_add(&s, "    cp.async.cg.shared.global [%%r29+%u], [%%rd7+%u], 16;\n", off, off);
    }
    ops_sb_puts(&s,
        "    cp.async.commit_group; cp.async.wait_group 0; bar.sync 0;\n"
        "    /* Load Q[w*16..w*16+15, 0..127] into %qa0..31 via 8x ldmatrix.x4 */\n"
        "    shl.b32 %r31, %r7, 4; and.b32 %r32, %r8, 15; add.u32 %r31, %r31, %r32;\n" /* qr = w*16 + (lane&15) */
        "    shr.u32 %r33, %r8, 4;\n"                                                  /* qc = (lane>>4)&1 */
        "    and.b32 %r34, %r31, 7; xor.b32 %r34, %r34, %r33;\n"                       /* base_c = qc ^ (qr&7) */
        "    shl.b32 %r31, %r31, 8; mov.u32 %r35, sh_k; add.u32 %r35, %r35, %r31;\n"); /* q_row_sh */
    for (int dt = 0; dt < 8; ++dt) {
        ops_sb_add(&s,
            "    xor.b32 %%r36, %%r34, %u; shl.b32 %%r36, %%r36, 4; add.u32 %%r36, %%r35, %%r36;\n"
            "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%%qa%d,%%qa%d,%%qa%d,%%qa%d}, [%%r36];\n",
            (unsigned)(dt * 2), dt * 4, dt * 4 + 1, dt * 4 + 2, dt * 4 + 3);
    }
    /* Zero O[0..63], init m0=m1=-inf, l0=l1=0, and wait bar.sync before reusing sh_k for K[kv_lo] */
    for (int i = 0; i < 64; i += 4) {
        ops_sb_add(&s,
            "    mov.f32 %%o%d, 0F00000000; mov.f32 %%o%d, 0F00000000; mov.f32 %%o%d, 0F00000000; mov.f32 %%o%d, 0F00000000;\n",
            i, i + 1, i + 2, i + 3);
    }
    ops_sb_puts(&s,
        "    mov.f32 %m0, 0Fff7fffff; mov.f32 %m1, 0Fff7fffff;\n"
        "    mov.f32 %l0, 0F00000000; mov.f32 %l1, 0F00000000;\n"
        "    bar.sync 0;\n"
        "    /* Precompute K ldmatrix base (r_k = (l&7)+((l>>4)<<3), c_k = (l>>3)&1) & V trans base (vr=l&15, vc=l>>4) */\n"
        "    and.b32 %r31, %r8, 7; shr.u32 %r32, %r8, 4; shl.b32 %r32, %r32, 3; add.u32 %r31, %r31, %r32;\n" /* r_k 0..15 */
        "    shr.u32 %r33, %r8, 3; and.b32 %r33, %r33, 1;\n"                                                  /* c_k 0..1 */
        "    and.b32 %r34, %r31, 7; xor.b32 %r34, %r34, %r33;\n"                                              /* k_base_c */
        "    shl.b32 %r31, %r31, 8; mov.u32 %r35, sh_k; add.u32 %r35, %r35, %r31;\n"                          /* k_row_sh */
        "    and.b32 %r31, %r8, 15; shr.u32 %r33, %r8, 4;\n"                                                  /* vr, vc */
        "    and.b32 %r37, %r31, 7; xor.b32 %r37, %r37, %r33;\n"                                              /* v_base_c */
        "    shl.b32 %r31, %r31, 8; mov.u32 %r38, sh_v; add.u32 %r38, %r38, %r31;\n"                          /* v_row_sh */
        "    /* Precompute this thread's row0, row1, and col_t2 for causal/window masking */\n"
        "    shr.u32 %r39, %r8, 2; shl.b32 %r40, %r7, 4; add.u32 %r39, %r39, %r40; add.u32 %r39, %r39, %r12;\n" /* q_row_a */
        "    add.u32 %r40, %r39, 8;\n"                                                                          /* q_row_b */
        "    and.b32 %r41, %r8, 3; shl.b32 %r41, %r41, 1;\n"                                                    /* t2 = 0,2,4,6 */
        "    /* Issue first K[kv_lo] into sh_k */\n");
    for (int st = 0; st < 8; ++st) {
        unsigned off = (unsigned)(st * 2048);
        ops_sb_add(&s, "    cp.async.cg.shared.global [%%r29+%u], [%%rd9+%u], 16;\n", off, off);
    }
    ops_sb_puts(&s,
        "    cp.async.commit_group; cp.async.wait_group 0; bar.sync 0;\n"
        "    add.u64 %rd9, %rd9, 16384;\n"
        "    mov.u32 %r42, %r16;\n" /* kv = kv_lo */
        "$Lkv_loop:\n"
        "    setp.ge.u32 %p0, %r42, %r17; @%p0 bra.uni $Lkv_done;\n"
        "    /* 1. Start async load of V[kv] into sh_v overlapped with Q*K^T */\n");
    for (int st = 0; st < 8; ++st) {
        unsigned off = (unsigned)(st * 2048);
        ops_sb_add(&s, "    cp.async.cg.shared.global [%%r30+%u], [%%rd10+%u], 16;\n", off, off);
    }
    ops_sb_puts(&s,
        "    cp.async.commit_group;\n"
        "    add.u64 %rd10, %rd10, 16384;\n");
    /* 2. Zero S[0..31] and compute S = Q * K^T (64x mma.sync.m16n8k16) */
    for (int i = 0; i < 32; i += 4) {
        ops_sb_add(&s,
            "    mov.f32 %%s%d, 0F00000000; mov.f32 %%s%d, 0F00000000; mov.f32 %%s%d, 0F00000000; mov.f32 %%s%d, 0F00000000;\n",
            i, i + 1, i + 2, i + 3);
    }
    for (int dt = 0; dt < 8; ++dt) {
        ops_sb_add(&s,
            "    xor.b32 %%r36, %%r34, %u; shl.b32 %%r36, %%r36, 4; add.u32 %%r36, %%r35, %%r36;\n",
            (unsigned)(dt * 2));
        for (int kp = 0; kp < 4; ++kp) {
            int j0 = kp * 2, j1 = kp * 2 + 1;
            int s0 = j0 * 4, s1 = j1 * 4;
            int q0 = dt * 4;
            ops_sb_add(&s,
                "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%%kb0,%%kb1,%%kb2,%%kb3}, [%%r36+%u];\n"
                "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%%s%d,%%s%d,%%s%d,%%s%d}, {%%qa%d,%%qa%d,%%qa%d,%%qa%d}, {%%kb0,%%kb1}, {%%s%d,%%s%d,%%s%d,%%s%d};\n"
                "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%%s%d,%%s%d,%%s%d,%%s%d}, {%%qa%d,%%qa%d,%%qa%d,%%qa%d}, {%%kb2,%%kb3}, {%%s%d,%%s%d,%%s%d,%%s%d};\n",
                (unsigned)(kp * 4096),
                s0, s0 + 1, s0 + 2, s0 + 3, q0, q0 + 1, q0 + 2, q0 + 3, s0, s0 + 1, s0 + 2, s0 + 3,
                s1, s1 + 1, s1 + 2, s1 + 3, q0, q0 + 1, q0 + 2, q0 + 3, s1, s1 + 1, s1 + 2, s1 + 3);
        }
    }
    /* 3. Wait for V[kv], sync, and immediately prefetch K[kv+1] into sh_k! */
    ops_sb_puts(&s,
        "    cp.async.wait_group 0; bar.sync 0;\n"
        "    add.u32 %r43, %r42, 1;\n"
        "    setp.lt.u32 %p4, %r43, %r17;\n"
        "    @!%p4 bra.uni $Lno_kpf;\n");
    for (int st = 0; st < 8; ++st) {
        unsigned off = (unsigned)(st * 2048);
        ops_sb_add(&s, "    cp.async.cg.shared.global [%%r29+%u], [%%rd9+%u], 16;\n", off, off);
    }
    ops_sb_puts(&s,
        "    cp.async.commit_group;\n"
        "    add.u64 %rd9, %rd9, 16384;\n"
        "$Lno_kpf:\n");
    /* 4. Scale S by sm_scale * log2(e) */
    for (int i = 0; i < 32; ++i) {
        ops_sb_add(&s, "    mul.f32 %%s%d, %%s%d, %%ft1;\n", i, i);
    }
    /* Optional causal mask ONLY on diagonal block (kv == qt), plus window boundary */
    ops_sb_puts(&s,
        "    setp.eq.u32 %p5, %r42, %r10; and.pred %p5, %p5, %p1;\n"
        "    @!%p5 bra.uni $Lno_cmask;\n"
        "    shl.b32 %r43, %r42, 6; add.u32 %r43, %r43, %r41;\n"); /* kv_col0 */
    for (int j = 0; j < 8; ++j) {
        int f0 = j * 4;
        ops_sb_add(&s,
            "    add.u32 %%r36, %%r43, %u;\n"
            "    setp.gt.u32 %%p6, %%r36, %%r39; @%%p6 mov.f32 %%s%d, 0Ff149f2ca;\n"
            "    setp.gt.u32 %%p6, %%r36, %%r40; @%%p6 mov.f32 %%s%d, 0Ff149f2ca;\n"
            "    add.u32 %%r36, %%r36, 1;\n"
            "    setp.gt.u32 %%p6, %%r36, %%r39; @%%p6 mov.f32 %%s%d, 0Ff149f2ca;\n"
            "    setp.gt.u32 %%p6, %%r36, %%r40; @%%p6 mov.f32 %%s%d, 0Ff149f2ca;\n",
            (unsigned)(j * 8), f0, f0 + 2, f0 + 1, f0 + 3);
    }
    ops_sb_puts(&s,
        "$Lno_cmask:\n"
        "    @!%p2 bra.uni $Lno_wmask;\n"
        "    setp.ne.u32 %p5, %r42, %r16; @%p5 bra.uni $Lno_wmask;\n"
        "    shl.b32 %r43, %r42, 6; add.u32 %r43, %r43, %r41;\n");
    for (int j = 0; j < 8; ++j) {
        int f0 = j * 4;
        ops_sb_add(&s,
            "    add.u32 %%r36, %%r43, %u; add.u32 %%r36, %%r36, %%r4;\n"
            "    setp.lt.u32 %%p6, %%r36, %%r39; @%%p6 mov.f32 %%s%d, 0Ff149f2ca;\n"
            "    setp.lt.u32 %%p6, %%r36, %%r40; @%%p6 mov.f32 %%s%d, 0Ff149f2ca;\n"
            "    add.u32 %%r36, %%r36, 1;\n"
            "    setp.lt.u32 %%p6, %%r36, %%r39; @%%p6 mov.f32 %%s%d, 0Ff149f2ca;\n"
            "    setp.lt.u32 %%p6, %%r36, %%r40; @%%p6 mov.f32 %%s%d, 0Ff149f2ca;\n",
            (unsigned)(j * 8), f0, f0 + 2, f0 + 1, f0 + 3);
    }
    ops_sb_puts(&s, "$Lno_wmask:\n");
    /* 5. Warp-register online softmax (ONLY 2 shfl.sync.bfly per row, zero SMEM!) */
    ops_sb_puts(&s,
        "    mov.f32 %m2, %m0; mov.f32 %m3, %m1;\n");
    for (int j = 0; j < 8; ++j) {
        int f0 = j * 4;
        ops_sb_add(&s,
            "    max.f32 %%m2, %%m2, %%s%d; max.f32 %%m2, %%m2, %%s%d;\n"
            "    max.f32 %%m3, %%m3, %%s%d; max.f32 %%m3, %%m3, %%s%d;\n",
            f0, f0 + 1, f0 + 2, f0 + 3);
    }
    ops_sb_puts(&s,
        "    mov.b32 %r36, %m2; shfl.sync.bfly.b32 %r43, %r36, 1, 0x1f, 0xffffffff; mov.b32 %ft2, %r43; max.f32 %m2, %m2, %ft2;\n"
        "    mov.b32 %r36, %m2; shfl.sync.bfly.b32 %r43, %r36, 2, 0x1f, 0xffffffff; mov.b32 %ft2, %r43; max.f32 %m2, %m2, %ft2;\n"
        "    mov.b32 %r36, %m3; shfl.sync.bfly.b32 %r43, %r36, 1, 0x1f, 0xffffffff; mov.b32 %ft2, %r43; max.f32 %m3, %m3, %ft2;\n"
        "    mov.b32 %r36, %m3; shfl.sync.bfly.b32 %r43, %r36, 2, 0x1f, 0xffffffff; mov.b32 %ft2, %r43; max.f32 %m3, %m3, %ft2;\n"
        "    sub.f32 %ft2, %m0, %m2; ex2.approx.ftz.f32 %ft2, %ft2;\n" /* alpha0 */
        "    sub.f32 %ft3, %m1, %m3; ex2.approx.ftz.f32 %ft3, %ft3;\n" /* alpha1 */
        "    mov.f32 %m0, %m2; mov.f32 %m1, %m3;\n"
        "    mul.f32 %l0, %l0, %ft2; mul.f32 %l1, %l1, %ft3;\n");
    for (int i = 0; i < 64; i += 4) {
        ops_sb_add(&s,
            "    mul.f32 %%o%d, %%o%d, %%ft2; mul.f32 %%o%d, %%o%d, %%ft2;\n"
            "    mul.f32 %%o%d, %%o%d, %%ft3; mul.f32 %%o%d, %%o%d, %%ft3;\n",
            i, i, i + 1, i + 1, i + 2, i + 2, i + 3, i + 3);
    }
    /* Compute P = exp2(S - m_new), update l0/l1, and pack directly into %pa0..15 */
    for (int kb = 0; kb < 4; ++kb) {
        int je = kb * 2, jo = kb * 2 + 1;
        int se = je * 4, so = jo * 4;
        int p0 = kb * 4;
        ops_sb_add(&s,
            "    sub.f32 %%s%d, %%s%d, %%m0; ex2.approx.ftz.f32 %%s%d, %%s%d;\n"
            "    sub.f32 %%s%d, %%s%d, %%m0; ex2.approx.ftz.f32 %%s%d, %%s%d;\n"
            "    sub.f32 %%s%d, %%s%d, %%m1; ex2.approx.ftz.f32 %%s%d, %%s%d;\n"
            "    sub.f32 %%s%d, %%s%d, %%m1; ex2.approx.ftz.f32 %%s%d, %%s%d;\n"
            "    add.f32 %%l0, %%l0, %%s%d; add.f32 %%l0, %%l0, %%s%d;\n"
            "    add.f32 %%l1, %%l1, %%s%d; add.f32 %%l1, %%l1, %%s%d;\n"
            "    cvt.rn.bf16x2.f32 %%pa%d, %%s%d, %%s%d;\n"
            "    cvt.rn.bf16x2.f32 %%pa%d, %%s%d, %%s%d;\n"
            "    sub.f32 %%s%d, %%s%d, %%m0; ex2.approx.ftz.f32 %%s%d, %%s%d;\n"
            "    sub.f32 %%s%d, %%s%d, %%m0; ex2.approx.ftz.f32 %%s%d, %%s%d;\n"
            "    sub.f32 %%s%d, %%s%d, %%m1; ex2.approx.ftz.f32 %%s%d, %%s%d;\n"
            "    sub.f32 %%s%d, %%s%d, %%m1; ex2.approx.ftz.f32 %%s%d, %%s%d;\n"
            "    add.f32 %%l0, %%l0, %%s%d; add.f32 %%l0, %%l0, %%s%d;\n"
            "    add.f32 %%l1, %%l1, %%s%d; add.f32 %%l1, %%l1, %%s%d;\n"
            "    cvt.rn.bf16x2.f32 %%pa%d, %%s%d, %%s%d;\n"
            "    cvt.rn.bf16x2.f32 %%pa%d, %%s%d, %%s%d;\n",
            se, se, se, se, se + 1, se + 1, se + 1, se + 1,
            se + 2, se + 2, se + 2, se + 2, se + 3, se + 3, se + 3, se + 3,
            se, se + 1, se + 2, se + 3,
            p0, se + 1, se, p0 + 1, se + 3, se + 2,
            so, so, so, so, so + 1, so + 1, so + 1, so + 1,
            so + 2, so + 2, so + 2, so + 2, so + 3, so + 3, so + 3, so + 3,
            so, so + 1, so + 2, so + 3,
            p0 + 2, so + 1, so, p0 + 3, so + 3, so + 2);
    }
    /* 6. Compute O += P * V via ldmatrix.x4.trans + 64x mma.sync.m16n8k16 */
    for (int dp = 0; dp < 8; ++dp) {
        int o0 = dp * 8, o1 = dp * 8 + 4;
        ops_sb_add(&s,
            "    xor.b32 %%r36, %%r37, %u; shl.b32 %%r36, %%r36, 4; add.u32 %%r36, %%r38, %%r36;\n",
            (unsigned)(dp * 2));
        for (int kb = 0; kb < 4; ++kb) {
            int p0 = kb * 4;
            ops_sb_add(&s,
                "    ldmatrix.sync.aligned.m8n8.x4.trans.shared.b16 {%%kb0,%%kb1,%%kb2,%%kb3}, [%%r36+%u];\n"
                "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%%o%d,%%o%d,%%o%d,%%o%d}, {%%pa%d,%%pa%d,%%pa%d,%%pa%d}, {%%kb0,%%kb1}, {%%o%d,%%o%d,%%o%d,%%o%d};\n"
                "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%%o%d,%%o%d,%%o%d,%%o%d}, {%%pa%d,%%pa%d,%%pa%d,%%pa%d}, {%%kb2,%%kb3}, {%%o%d,%%o%d,%%o%d,%%o%d};\n",
                (unsigned)(kb * 4096),
                o0, o0 + 1, o0 + 2, o0 + 3, p0, p0 + 1, p0 + 2, p0 + 3, o0, o0 + 1, o0 + 2, o0 + 3,
                o1, o1 + 1, o1 + 2, o1 + 3, p0, p0 + 1, p0 + 2, p0 + 3, o1, o1 + 1, o1 + 2, o1 + 3);
        }
    }
    /* 7. Wait for K[kv+1] and loop */
    ops_sb_puts(&s,
        "    @%p4 cp.async.wait_group 0;\n"
        "    bar.sync 0;\n"
        "    add.u32 %r42, %r42, 1;\n"
        "    bra.uni $Lkv_loop;\n"
        "$Lkv_done:\n"
        "    /* Reduce l0, l1 across 4 lanes & normalize O */\n"
        "    mov.b32 %r36, %l0; shfl.sync.bfly.b32 %r43, %r36, 1, 0x1f, 0xffffffff; mov.b32 %ft2, %r43; add.f32 %l0, %l0, %ft2;\n"
        "    mov.b32 %r36, %l0; shfl.sync.bfly.b32 %r43, %r36, 2, 0x1f, 0xffffffff; mov.b32 %ft2, %r43; add.f32 %l0, %l0, %ft2;\n"
        "    mov.b32 %r36, %l1; shfl.sync.bfly.b32 %r43, %r36, 1, 0x1f, 0xffffffff; mov.b32 %ft2, %r43; add.f32 %l1, %l1, %ft2;\n"
        "    mov.b32 %r36, %l1; shfl.sync.bfly.b32 %r43, %r36, 2, 0x1f, 0xffffffff; mov.b32 %ft2, %r43; add.f32 %l1, %l1, %ft2;\n"
        "    rcp.approx.ftz.f32 %ft4, %l0;\n"
        "    rcp.approx.ftz.f32 %ft5, %l1;\n"
        "    /* Store O[w*16+grp / +8, d=0..127] vectorized BF16x2 */\n"
        "    shr.u32 %r31, %r8, 2; shl.b32 %r32, %r7, 4; add.u32 %r31, %r31, %r32;\n" /* local row0 */
        "    shl.b32 %r33, %r31, 8; shl.b32 %r34, %r41, 1; add.u32 %r33, %r33, %r34;\n"
        "    cvt.u64.u32 %rd12, %r33; add.u64 %rd12, %rd8, %rd12;\n"   /* o_row0_ptr */
        "    add.u64 %rd13, %rd12, 2048;\n");                          /* o_row0+8 ptr */
    for (int d = 0; d < 16; ++d) {
        int o0 = d * 4;
        unsigned boff = (unsigned)(d * 16);
        ops_sb_add(&s,
            "    mul.f32 %%o%d, %%o%d, %%ft4; mul.f32 %%o%d, %%o%d, %%ft4;\n"
            "    cvt.rn.bf16x2.f32 %%pk0, %%o%d, %%o%d; st.global.b32 [%%rd12+%u], %%pk0;\n"
            "    mul.f32 %%o%d, %%o%d, %%ft5; mul.f32 %%o%d, %%o%d, %%ft5;\n"
            "    cvt.rn.bf16x2.f32 %%pk1, %%o%d, %%o%d; st.global.b32 [%%rd13+%u], %%pk1;\n",
            o0, o0, o0 + 1, o0 + 1, o0 + 1, o0, boff,
            o0 + 2, o0 + 2, o0 + 3, o0 + 3, o0 + 3, o0 + 2, boff);
    }
    ops_sb_puts(&s,
        "    /* Store LSE = (m + log2(l)) * ln(2) */\n"
        "    setp.eq.u64 %p0, %rd5, 0; @%p0 bra $Ldone;\n"
        "    setp.ne.u32 %p0, %r41, 0; @%p0 bra $Ldone;\n"
        "    lg2.approx.ftz.f32 %ft6, %l0; add.f32 %ft6, %ft6, %m0; mul.f32 %ft6, %ft6, 0F3f317218;\n"
        "    lg2.approx.ftz.f32 %ft7, %l1; add.f32 %ft7, %ft7, %m1; mul.f32 %ft7, %ft7, 0F3f317218;\n"
        "    add.u32 %r35, %r21, %r31;\n"
        "    mad.wide.u32 %rd14, %r35, 4, %rd5; st.global.f32 [%rd14], %ft6;\n"
        "    st.global.f32 [%rd14+32], %ft7;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

/* ---- 4-Q-Head Register-Shared x 8-Warp Parallel Split-K FlashDecoding (D=128) ----
 * S1: Grid = (split_k, Hq/4, 1), Block = 256 threads (8 warps).
 * Each warp holds 4 Q-heads sharing the SAME KV head in registers, unrolls 4x
 * in S (issuing 4 K loads in flight, then lazy block-wise softmax with only ONE
 * O-rescale per 4 tokens, then 4 V loads in flight!) with ZERO loop barriers.
 * S2: Grid = (Hq, 1, 1), Block = 32 threads (1 warp), single-pass register-cached
 * plse reduction (when split_k <= 32) + 4x unrolled 128-bit v4.f32 accumulation. */
static char *gen_nv_fast_decode_gqa_grp(int is_s2) {
    struct ops_sb s = {0};
    if (!is_s2) {
        ops_nv_ptx_header(&s, "ops_nv_dec_gqa_grp_s1", 72u, 256u);
        ops_sb_puts(&s,
            "    .shared .align 16 .b8 sh_o[16384];\n"
            "    .shared .align 16 .b8 sh_m[128];\n"
            "    .shared .align 16 .b8 sh_l[128];\n"
            "    .reg .pred %p<4>;\n"
            "    .reg .u32  %r<26>;\n"
            "    .reg .u64  %rd<12>;\n"
            "    .reg .f32  %q<16>, %o<16>, %k<16>, %v<16>, %sc<16>, %m<4>, %l<4>, %f<12>;\n"
            "    ld.param.u64 %rd0, [ka+0];\n"
            "    ld.param.u64 %rd1, [ka+8];\n"
            "    ld.param.u64 %rd2, [ka+16];\n"
            "    ld.param.u64 %rd3, [ka+24];\n"
            "    ld.param.u64 %rd4, [ka+32];\n"
            "    ld.param.u32 %r0,  [ka+48];\n"
            "    ld.param.u32 %r1,  [ka+52];\n"
            "    ld.param.u32 %r2,  [ka+56];\n"
            "    ld.param.u32 %r4,  [ka+64];\n"
            "    ld.param.f32 %f0,  [ka+68];\n"
            "    mul.f32 %f1, %f0, 0F3fb8aa3b;\n"
            "    mov.u32 %r5, %ctaid.x;\n"
            "    mov.u32 %r6, %tid.x; shr.u32 %r7, %r6, 5; and.b32 %r8, %r6, 31;\n"
            "    /* Universal GQA grouping: G = Hq/Hkv, cpkv = ceil(G/4), hkv = ctaid.y/cpkv, lh = (ctaid.y%cpkv)*4 */\n"
            "    div.u32 %r24, %r0, %r1;\n"                         /* G */
            "    add.u32 %r25, %r24, 3; shr.u32 %r25, %r25, 2;\n"   /* cpkv */
            "    mov.u32 %r9, %ctaid.y;\n"
            "    div.u32 %r10, %r9, %r25;\n"                        /* hkv */
            "    rem.u32 %r9, %r9, %r25; shl.b32 %r9, %r9, 2;\n"    /* lh */
            "    sub.u32 %r25, %r24, %r9; min.u32 %r25, %r25, 4;\n" /* n_valid (1..4) */
            "    mad.lo.u32 %r9, %r10, %r24, %r9;\n"                /* hq0 = hkv*G + lh */
            "    add.u32 %r11, %r2, %r4; sub.u32 %r11, %r11, 1; div.u32 %r11, %r11, %r4;\n"
            "    mul.lo.u32 %r12, %r5, %r11; add.u32 %r13, %r12, %r11; min.u32 %r13, %r13, %r2;\n"
            "    shl.b32 %r14, %r8, 4; cvt.u64.u32 %rd5, %r14;\n"
            "    cvt.u64.u32 %rd6, %r9; shl.b64 %rd6, %rd6, 9; add.u64 %rd6, %rd6, %rd5; add.u64 %rd6, %rd0, %rd6;\n");
        for (int h = 0; h < 4; ++h) {
            ops_sb_add(&s,
                "    mov.f32 %%q%d, 0F00000000; mov.f32 %%q%d, 0F00000000; mov.f32 %%q%d, 0F00000000; mov.f32 %%q%d, 0F00000000;\n"
                "    setp.gt.u32 %%p2, %%r25, %d; @!%%p2 bra $Lsq_%d;\n"
                "    ld.global.nc.v4.f32 {%%q%d,%%q%d,%%q%d,%%q%d}, [%%rd6+%u];\n"
                "    mul.f32 %%q%d, %%q%d, %%f1; mul.f32 %%q%d, %%q%d, %%f1;\n"
                "    mul.f32 %%q%d, %%q%d, %%f1; mul.f32 %%q%d, %%q%d, %%f1;\n"
                "$Lsq_%d:\n"
                "    mov.f32 %%o%d, 0F00000000; mov.f32 %%o%d, 0F00000000; mov.f32 %%o%d, 0F00000000; mov.f32 %%o%d, 0F00000000;\n"
                "    mov.f32 %%m%d, 0Ff149f2ca; mov.f32 %%l%d, 0F00000000;\n",
                h * 4, h * 4 + 1, h * 4 + 2, h * 4 + 3, h, h,
                h * 4, h * 4 + 1, h * 4 + 2, h * 4 + 3, (unsigned)(h * 512),
                h * 4, h * 4, h * 4 + 1, h * 4 + 1, h * 4 + 2, h * 4 + 2, h * 4 + 3, h * 4 + 3, h,
                h * 4, h * 4 + 1, h * 4 + 2, h * 4 + 3, h, h);
        }
        ops_sb_puts(&s,
            "    add.u32 %r16, %r12, %r7;\n"
            "    mad.lo.u32 %r15, %r10, %r2, %r16;\n"
            "    cvt.u64.u32 %rd7, %r15; shl.b64 %rd7, %rd7, 9; add.u64 %rd7, %rd7, %rd5;\n"
            "    add.u64 %rd8, %rd1, %rd7;\n"
            "    add.u64 %rd9, %rd2, %rd7;\n"
            "    add.u32 %r17, %r16, 24;\n"
            "$Lsl_u4:\n"
            "    setp.ge.u32 %p0, %r17, %r13; @%p0 bra $Lsl_tail;\n"
            "    /* Issue 4 K loads + 4 V loads simultaneously to hide L2 latency! */\n"
            "    ld.global.nc.v4.f32 {%k0,%k1,%k2,%k3},     [%rd8+0];\n"
            "    ld.global.nc.v4.f32 {%k4,%k5,%k6,%k7},     [%rd8+4096];\n"
            "    ld.global.nc.v4.f32 {%k8,%k9,%k10,%k11},   [%rd8+8192];\n"
            "    ld.global.nc.v4.f32 {%k12,%k13,%k14,%k15}, [%rd8+12288];\n"
            "    ld.global.nc.v4.f32 {%v0,%v1,%v2,%v3},     [%rd9+0];\n"
            "    ld.global.nc.v4.f32 {%v4,%v5,%v6,%v7},     [%rd9+4096];\n"
            "    ld.global.nc.v4.f32 {%v8,%v9,%v10,%v11},   [%rd9+8192];\n"
            "    ld.global.nc.v4.f32 {%v12,%v13,%v14,%v15}, [%rd9+12288];\n");
        /* 4 heads x 4 tokens dot products -> %sc[h*4 + t] */
        for (int h = 0; h < 4; ++h) {
            for (int t = 0; t < 4; ++t) {
                int sc = h * 4 + t;
                ops_sb_add(&s,
                    "    mul.f32 %%sc%d, %%q%d, %%k%d; fma.rn.f32 %%sc%d, %%q%d, %%k%d, %%sc%d;\n"
                    "    fma.rn.f32 %%sc%d, %%q%d, %%k%d, %%sc%d; fma.rn.f32 %%sc%d, %%q%d, %%k%d, %%sc%d;\n",
                    sc, h * 4, t * 4, sc, h * 4 + 1, t * 4 + 1, sc,
                    sc, h * 4 + 2, t * 4 + 2, sc, sc, h * 4 + 3, t * 4 + 3, sc);
            }
        }
        /* Interleaved warp butterfly reduction across all 16 scores */
        for (int sh = 16; sh >= 1; sh >>= 1) {
            for (int sc = 0; sc < 16; ++sc) {
                ops_sb_add(&s,
                    "    mov.b32 %%r18, %%sc%d; shfl.sync.bfly.b32 %%r19, %%r18, %d, 0x1f, 0xffffffff; mov.b32 %%f6, %%r19; add.f32 %%sc%d, %%sc%d, %%f6;\n",
                    sc, sh, sc, sc);
            }
        }
        /* Lazy 4-token block softmax: ONE rescale per 4 tokens per head! */
        for (int h = 0; h < 4; ++h) {
            int s0 = h * 4;
            ops_sb_add(&s,
                "    max.f32 %%f7, %%m%d, %%sc%d; max.f32 %%f7, %%f7, %%sc%d; max.f32 %%f7, %%f7, %%sc%d; max.f32 %%f7, %%f7, %%sc%d;\n"
                "    sub.f32 %%f8, %%m%d, %%f7; ex2.approx.ftz.f32 %%f8, %%f8;\n"
                "    sub.f32 %%sc%d, %%sc%d, %%f7; ex2.approx.ftz.f32 %%sc%d, %%sc%d;\n"
                "    sub.f32 %%sc%d, %%sc%d, %%f7; ex2.approx.ftz.f32 %%sc%d, %%sc%d;\n"
                "    sub.f32 %%sc%d, %%sc%d, %%f7; ex2.approx.ftz.f32 %%sc%d, %%sc%d;\n"
                "    sub.f32 %%sc%d, %%sc%d, %%f7; ex2.approx.ftz.f32 %%sc%d, %%sc%d;\n"
                "    add.f32 %%f9, %%sc%d, %%sc%d; add.f32 %%f10, %%sc%d, %%sc%d; add.f32 %%f9, %%f9, %%f10;\n"
                "    fma.rn.f32 %%l%d, %%l%d, %%f8, %%f9; mov.f32 %%m%d, %%f7;\n",
                h, s0, s0 + 1, s0 + 2, s0 + 3,
                h,
                s0, s0, s0, s0, s0 + 1, s0 + 1, s0 + 1, s0 + 1,
                s0 + 2, s0 + 2, s0 + 2, s0 + 2, s0 + 3, s0 + 3, s0 + 3, s0 + 3,
                s0, s0 + 1, s0 + 2, s0 + 3,
                h, h, h);
            for (int d = 0; d < 4; ++d) {
                int od = h * 4 + d;
                ops_sb_add(&s,
                    "    mul.f32 %%o%d, %%o%d, %%f8;\n"
                    "    fma.rn.f32 %%o%d, %%sc%d, %%v%d, %%o%d; fma.rn.f32 %%o%d, %%sc%d, %%v%d, %%o%d;\n"
                    "    fma.rn.f32 %%o%d, %%sc%d, %%v%d, %%o%d; fma.rn.f32 %%o%d, %%sc%d, %%v%d, %%o%d;\n",
                    od, od,
                    od, s0, d, od, od, s0 + 1, 4 + d, od,
                    od, s0 + 2, 8 + d, od, od, s0 + 3, 12 + d, od);
            }
        }
        ops_sb_puts(&s,
            "    add.u64 %rd8, %rd8, 16384; add.u64 %rd9, %rd9, 16384;\n"
            "    add.u32 %r16, %r16, 32; add.u32 %r17, %r17, 32; bra $Lsl_u4;\n"
            "$Lsl_tail:\n"
            "    setp.ge.u32 %p0, %r16, %r13; @%p0 bra $Lsld;\n"
            "    ld.global.nc.v4.f32 {%k0,%k1,%k2,%k3}, [%rd8];\n"
            "    ld.global.nc.v4.f32 {%v0,%v1,%v2,%v3}, [%rd9];\n");
        for (int h = 0; h < 4; ++h) {
            ops_sb_add(&s,
                "    mul.f32 %%sc%d, %%q%d, %%k0; fma.rn.f32 %%sc%d, %%q%d, %%k1, %%sc%d;\n"
                "    fma.rn.f32 %%sc%d, %%q%d, %%k2, %%sc%d; fma.rn.f32 %%sc%d, %%q%d, %%k3, %%sc%d;\n",
                h, h * 4, h, h * 4 + 1, h, h, h * 4 + 2, h, h, h * 4 + 3, h);
        }
        for (int h = 0; h < 4; ++h) {
            ops_sb_add(&s,
                "    mov.b32 %%r18, %%sc%d; shfl.sync.bfly.b32 %%r19, %%r18, 16, 0x1f, 0xffffffff; mov.b32 %%f6, %%r19; add.f32 %%sc%d, %%sc%d, %%f6;\n"
                "    mov.b32 %%r18, %%sc%d; shfl.sync.bfly.b32 %%r19, %%r18, 8,  0x1f, 0xffffffff; mov.b32 %%f6, %%r19; add.f32 %%sc%d, %%sc%d, %%f6;\n"
                "    mov.b32 %%r18, %%sc%d; shfl.sync.bfly.b32 %%r19, %%r18, 4,  0x1f, 0xffffffff; mov.b32 %%f6, %%r19; add.f32 %%sc%d, %%sc%d, %%f6;\n"
                "    mov.b32 %%r18, %%sc%d; shfl.sync.bfly.b32 %%r19, %%r18, 2,  0x1f, 0xffffffff; mov.b32 %%f6, %%r19; add.f32 %%sc%d, %%sc%d, %%f6;\n"
                "    mov.b32 %%r18, %%sc%d; shfl.sync.bfly.b32 %%r19, %%r18, 1,  0x1f, 0xffffffff; mov.b32 %%f6, %%r19; add.f32 %%sc%d, %%sc%d, %%f6;\n"
                "    max.f32 %%f7, %%m%d, %%sc%d; sub.f32 %%f8, %%m%d, %%f7; ex2.approx.ftz.f32 %%f8, %%f8;\n"
                "    sub.f32 %%f9, %%sc%d, %%f7; ex2.approx.ftz.f32 %%f9, %%f9;\n"
                "    fma.rn.f32 %%l%d, %%l%d, %%f8, %%f9; mov.f32 %%m%d, %%f7;\n"
                "    mul.f32 %%o%d, %%o%d, %%f8; fma.rn.f32 %%o%d, %%f9, %%v0, %%o%d;\n"
                "    mul.f32 %%o%d, %%o%d, %%f8; fma.rn.f32 %%o%d, %%f9, %%v1, %%o%d;\n"
                "    mul.f32 %%o%d, %%o%d, %%f8; fma.rn.f32 %%o%d, %%f9, %%v2, %%o%d;\n"
                "    mul.f32 %%o%d, %%o%d, %%f8; fma.rn.f32 %%o%d, %%f9, %%v3, %%o%d;\n",
                h, h, h, h, h, h, h, h, h, h, h, h, h, h, h,
                h, h, h, h, h, h, h,
                h * 4, h * 4, h * 4, h * 4, h * 4 + 1, h * 4 + 1, h * 4 + 1, h * 4 + 1,
                h * 4 + 2, h * 4 + 2, h * 4 + 2, h * 4 + 2, h * 4 + 3, h * 4 + 3, h * 4 + 3, h * 4 + 3);
        }
        ops_sb_puts(&s,
            "    add.u64 %rd8, %rd8, 4096; add.u64 %rd9, %rd9, 4096; add.u32 %r16, %r16, 8; bra $Lsl_tail;\n"
            "$Lsld:\n"
            "    shl.b32 %r18, %r7, 9; add.u32 %r18, %r18, %r14;\n"
            "    mov.u32 %r19, sh_o; add.u32 %r19, %r19, %r18;\n"
            "    st.shared.v4.f32 [%r19+0],     {%o0,%o1,%o2,%o3};\n"
            "    st.shared.v4.f32 [%r19+4096],  {%o4,%o5,%o6,%o7};\n"
            "    st.shared.v4.f32 [%r19+8192],  {%o8,%o9,%o10,%o11};\n"
            "    st.shared.v4.f32 [%r19+12288], {%o12,%o13,%o14,%o15};\n"
            "    setp.eq.u32 %p1, %r8, 0; @!%p1 bra $Lskip_ml;\n"
            "    shl.b32 %r20, %r7, 2;\n"
            "    mov.u32 %r21, sh_m; add.u32 %r21, %r21, %r20;\n"
            "    st.shared.f32 [%r21+0], %m0; st.shared.f32 [%r21+32], %m1; st.shared.f32 [%r21+64], %m2; st.shared.f32 [%r21+96], %m3;\n"
            "    mov.u32 %r21, sh_l; add.u32 %r21, %r21, %r20;\n"
            "    st.shared.f32 [%r21+0], %l0; st.shared.f32 [%r21+32], %l1; st.shared.f32 [%r21+64], %l2; st.shared.f32 [%r21+96], %l3;\n"
            "$Lskip_ml:\n"
            "    bar.sync 0;\n"
            "    setp.ge.u32 %p1, %r7, %r25; @%p1 bra $Ldone;\n"
            "    shl.b32 %r20, %r7, 5;\n"
            "    mov.u32 %r21, sh_m; add.u32 %r21, %r21, %r20;\n"
            "    mov.u32 %r22, sh_l; add.u32 %r22, %r22, %r20;\n"
            "    shl.b32 %r23, %r7, 12; add.u32 %r23, %r23, %r14; mov.u32 %r19, sh_o; add.u32 %r19, %r19, %r23;\n"
            "    mov.f32 %f6, 0Ff149f2ca;\n");
        for (int w = 0; w < 8; ++w) {
            ops_sb_add(&s, "    ld.shared.f32 %%f7, [%%r21+%u]; max.f32 %%f6, %%f6, %%f7;\n", (unsigned)(w * 4));
        }
        ops_sb_puts(&s,
            "    mov.f32 %o0, 0F00000000; mov.f32 %o1, 0F00000000; mov.f32 %o2, 0F00000000; mov.f32 %o3, 0F00000000;\n"
            "    mov.f32 %l0, 0F00000000;\n");
        for (int w = 0; w < 8; ++w) {
            ops_sb_add(&s,
                "    ld.shared.f32 %%f7, [%%r21+%u]; ld.shared.f32 %%f8, [%%r22+%u];\n"
                "    sub.f32 %%f7, %%f7, %%f6; ex2.approx.ftz.f32 %%f7, %%f7;\n"
                "    fma.rn.f32 %%l0, %%f8, %%f7, %%l0;\n"
                "    ld.shared.v4.f32 {%%v0,%%v1,%%v2,%%v3}, [%%r19+%u];\n"
                "    fma.rn.f32 %%o0, %%f7, %%v0, %%o0; fma.rn.f32 %%o1, %%f7, %%v1, %%o1;\n"
                "    fma.rn.f32 %%o2, %%f7, %%v2, %%o2; fma.rn.f32 %%o3, %%f7, %%v3, %%o3;\n",
                (unsigned)(w * 4), (unsigned)(w * 4), (unsigned)(w * 512));
        }
        ops_sb_puts(&s,
            "    add.u32 %r18, %r9, %r7; mad.lo.u32 %r18, %r18, %r4, %r5;\n"
            "    rcp.approx.ftz.f32 %f7, %l0;\n"
            "    mul.f32 %o0, %o0, %f7; mul.f32 %o1, %o1, %f7; mul.f32 %o2, %o2, %f7; mul.f32 %o3, %o3, %f7;\n"
            "    cvt.u64.u32 %rd10, %r18; shl.b64 %rd10, %rd10, 9; add.u64 %rd10, %rd10, %rd5; add.u64 %rd10, %rd3, %rd10;\n"
            "    st.global.v4.f32 [%rd10], {%o0,%o1,%o2,%o3};\n"
            "    setp.ne.u32 %p1, %r8, 0; @%p1 bra $Ldone;\n"
            "    lg2.approx.ftz.f32 %f8, %l0; add.f32 %f8, %f8, %f6; mul.f32 %f8, %f8, 0F3f317218;\n"
            "    mad.wide.u32 %rd11, %r18, 4, %rd4; st.global.f32 [%rd11], %f8;\n"
            "$Ldone:\n    ret;\n}\n");
    } else {
        ops_nv_ptx_header(&s, "ops_nv_dec_gqa_grp_s2", 72u, 32u);
        ops_sb_puts(&s,
            "    .reg .pred %p<3>;\n"
            "    .reg .u32  %r<14>;\n"
            "    .reg .u64  %rd<8>;\n"
            "    .reg .f32  %o<4>, %v<16>, %w<4>, %f<10>;\n"
            "    ld.param.u64 %rd0, [ka+24];\n"  /* po */
            "    ld.param.u64 %rd1, [ka+32];\n"  /* plse */
            "    ld.param.u64 %rd2, [ka+40];\n"  /* out */
            "    ld.param.u32 %r0,  [ka+64];\n"  /* split_k */
            "    mov.u32 %r1, %ctaid.x;\n"       /* hq */
            "    mov.u32 %r2, %tid.x;\n"         /* lane 0..31 */
            "    shl.b32 %r3, %r2, 4;\n"         /* lane * 16 bytes */
            "    mul.lo.u32 %r4, %r1, %r0;\n"    /* hq * split_k */
            "    setp.gt.u32 %p0, %r0, 32; @%p0 bra $Ls2_gen;\n"
            "    /* Fast single-pass warp-parallel plse softmax when split_k <= 32! */\n"
            "    mov.f32 %f0, 0Ff149f2ca;\n"
            "    setp.lt.u32 %p1, %r2, %r0;\n"
            "    @!%p1 bra $Ls2_sk0;\n"
            "    add.u32 %r6, %r4, %r2; mad.wide.u32 %rd3, %r6, 4, %rd1; ld.global.f32 %f0, [%rd3];\n"
            "$Ls2_sk0:\n"
            "    mov.f32 %f1, %f0;\n"
            "    mov.b32 %r7, %f1; shfl.sync.bfly.b32 %r8, %r7, 16, 0x1f, 0xffffffff; mov.b32 %f2, %r8; max.f32 %f1, %f1, %f2;\n"
            "    mov.b32 %r7, %f1; shfl.sync.bfly.b32 %r8, %r7, 8,  0x1f, 0xffffffff; mov.b32 %f2, %r8; max.f32 %f1, %f1, %f2;\n"
            "    mov.b32 %r7, %f1; shfl.sync.bfly.b32 %r8, %r7, 4,  0x1f, 0xffffffff; mov.b32 %f2, %r8; max.f32 %f1, %f1, %f2;\n"
            "    mov.b32 %r7, %f1; shfl.sync.bfly.b32 %r8, %r7, 2,  0x1f, 0xffffffff; mov.b32 %f2, %r8; max.f32 %f1, %f1, %f2;\n"
            "    mov.b32 %r7, %f1; shfl.sync.bfly.b32 %r8, %r7, 1,  0x1f, 0xffffffff; mov.b32 %f2, %r8; max.f32 %f1, %f1, %f2;\n"
            "    sub.f32 %f3, %f0, %f1; mul.f32 %f3, %f3, 0F3fb8aa3b; ex2.approx.ftz.f32 %f3, %f3;\n"
            "    @!%p1 mov.f32 %f3, 0F00000000;\n"
            "    mov.f32 %f4, %f3;\n"
            "    mov.b32 %r7, %f4; shfl.sync.bfly.b32 %r8, %r7, 16, 0x1f, 0xffffffff; mov.b32 %f2, %r8; add.f32 %f4, %f4, %f2;\n"
            "    mov.b32 %r7, %f4; shfl.sync.bfly.b32 %r8, %r7, 8,  0x1f, 0xffffffff; mov.b32 %f2, %r8; add.f32 %f4, %f4, %f2;\n"
            "    mov.b32 %r7, %f4; shfl.sync.bfly.b32 %r8, %r7, 4,  0x1f, 0xffffffff; mov.b32 %f2, %r8; add.f32 %f4, %f4, %f2;\n"
            "    mov.b32 %r7, %f4; shfl.sync.bfly.b32 %r8, %r7, 2,  0x1f, 0xffffffff; mov.b32 %f2, %r8; add.f32 %f4, %f4, %f2;\n"
            "    mov.b32 %r7, %f4; shfl.sync.bfly.b32 %r8, %r7, 1,  0x1f, 0xffffffff; mov.b32 %f2, %r8; add.f32 %f4, %f4, %f2;\n"
            "    rcp.approx.ftz.f32 %f4, %f4; mul.f32 %f3, %f3, %f4;\n" /* w_norm in lane l */
            "    mov.b32 %r9, %f3;\n"
            "    mov.f32 %o0, 0F00000000; mov.f32 %o1, 0F00000000; mov.f32 %o2, 0F00000000; mov.f32 %o3, 0F00000000;\n"
            "    cvt.u64.u32 %rd4, %r4; shl.b64 %rd4, %rd4, 9; cvt.u64.u32 %rd5, %r3; add.u64 %rd4, %rd4, %rd5; add.u64 %rd4, %rd0, %rd4;\n"
            "    mov.u32 %r5, 0; add.u32 %r10, %r5, 3;\n"
            "$Ls2_u4:\n"
            "    setp.ge.u32 %p0, %r10, %r0; @%p0 bra $Ls2_t;\n"
            "    ld.global.nc.v4.f32 {%v0,%v1,%v2,%v3},     [%rd4+0];\n"
            "    ld.global.nc.v4.f32 {%v4,%v5,%v6,%v7},     [%rd4+512];\n"
            "    ld.global.nc.v4.f32 {%v8,%v9,%v10,%v11},   [%rd4+1024];\n"
            "    ld.global.nc.v4.f32 {%v12,%v13,%v14,%v15}, [%rd4+1536];\n"
            "    shfl.sync.idx.b32 %r11, %r9, %r5, 0x1f, 0xffffffff; mov.b32 %w0, %r11;\n"
            "    add.u32 %r12, %r5, 1; shfl.sync.idx.b32 %r11, %r9, %r12, 0x1f, 0xffffffff; mov.b32 %w1, %r11;\n"
            "    add.u32 %r12, %r5, 2; shfl.sync.idx.b32 %r11, %r9, %r12, 0x1f, 0xffffffff; mov.b32 %w2, %r11;\n"
            "    add.u32 %r12, %r5, 3; shfl.sync.idx.b32 %r11, %r9, %r12, 0x1f, 0xffffffff; mov.b32 %w3, %r11;\n"
            "    fma.rn.f32 %o0, %w0, %v0,  %o0; fma.rn.f32 %o1, %w0, %v1,  %o1; fma.rn.f32 %o2, %w0, %v2,  %o2; fma.rn.f32 %o3, %w0, %v3,  %o3;\n"
            "    fma.rn.f32 %o0, %w1, %v4,  %o0; fma.rn.f32 %o1, %w1, %v5,  %o1; fma.rn.f32 %o2, %w1, %v6,  %o2; fma.rn.f32 %o3, %w1, %v7,  %o3;\n"
            "    fma.rn.f32 %o0, %w2, %v8,  %o0; fma.rn.f32 %o1, %w2, %v9,  %o1; fma.rn.f32 %o2, %w2, %v10, %o2; fma.rn.f32 %o3, %w2, %v11, %o3;\n"
            "    fma.rn.f32 %o0, %w3, %v12, %o0; fma.rn.f32 %o1, %w3, %v13, %o1; fma.rn.f32 %o2, %w3, %v14, %o2; fma.rn.f32 %o3, %w3, %v15, %o3;\n"
            "    add.u64 %rd4, %rd4, 2048; add.u32 %r5, %r5, 4; add.u32 %r10, %r10, 4; bra $Ls2_u4;\n");
        ops_sb_puts(&s,
            "$Ls2_t:\n"
            "    setp.ge.u32 %p0, %r5, %r0; @%p0 bra $Ls2_st;\n"
            "    ld.global.nc.v4.f32 {%v0,%v1,%v2,%v3}, [%rd4];\n"
            "    shfl.sync.idx.b32 %r11, %r9, %r5, 0x1f, 0xffffffff; mov.b32 %w0, %r11;\n"
            "    fma.rn.f32 %o0, %w0, %v0, %o0; fma.rn.f32 %o1, %w0, %v1, %o1;\n"
            "    fma.rn.f32 %o2, %w0, %v2, %o2; fma.rn.f32 %o3, %w0, %v3, %o3;\n"
            "    add.u64 %rd4, %rd4, 512; add.u32 %r5, %r5, 1; bra $Ls2_t;\n"
            "$Ls2_st:\n"
            "    cvt.u64.u32 %rd6, %r1; shl.b64 %rd6, %rd6, 9; add.u64 %rd6, %rd6, %rd5; add.u64 %rd6, %rd2, %rd6;\n"
            "    st.global.v4.f32 [%rd6], {%o0,%o1,%o2,%o3}; ret;\n"
            "$Ls2_gen:\n"
            "    mov.f32 %f0, 0Fff7fffff; mov.u32 %r5, 0;\n"
            "$Lm:\n"
            "    setp.ge.u32 %p0, %r5, %r0; @%p0 bra $Lmd;\n"
            "    add.u32 %r6, %r4, %r5; mad.wide.u32 %rd3, %r6, 4, %rd1; ld.global.f32 %f1, [%rd3];\n"
            "    max.f32 %f0, %f0, %f1; add.u32 %r5, %r5, 1; bra $Lm;\n"
            "$Lmd:\n"
            "    mov.f32 %o0, 0F00000000; mov.f32 %o1, 0F00000000; mov.f32 %o2, 0F00000000; mov.f32 %o3, 0F00000000;\n"
            "    mov.f32 %f2, 0F00000000; mov.u32 %r5, 0;\n"
            "$Ls:\n"
            "    setp.ge.u32 %p0, %r5, %r0; @%p0 bra $Lsd;\n"
            "    add.u32 %r6, %r4, %r5; mad.wide.u32 %rd3, %r6, 4, %rd1; ld.global.f32 %f1, [%rd3];\n"
            "    sub.f32 %f3, %f1, %f0; mul.f32 %f3, %f3, 0F3fb8aa3b; ex2.approx.ftz.f32 %f3, %f3;\n"
            "    cvt.u64.u32 %rd4, %r6; shl.b64 %rd4, %rd4, 9; cvt.u64.u32 %rd5, %r3; add.u64 %rd4, %rd4, %rd5; add.u64 %rd4, %rd0, %rd4;\n"
            "    ld.global.v4.f32 {%v0,%v1,%v2,%v3}, [%rd4];\n"
            "    fma.rn.f32 %o0, %f3, %v0, %o0; fma.rn.f32 %o1, %f3, %v1, %o1;\n"
            "    fma.rn.f32 %o2, %f3, %v2, %o2; fma.rn.f32 %o3, %f3, %v3, %o3;\n"
            "    add.f32 %f2, %f2, %f3; add.u32 %r5, %r5, 1; bra $Ls;\n"
            "$Lsd:\n"
            "    rcp.approx.ftz.f32 %f4, %f2;\n"
            "    mul.f32 %o0, %o0, %f4; mul.f32 %o1, %o1, %f4; mul.f32 %o2, %o2, %f4; mul.f32 %o3, %o3, %f4;\n"
            "    cvt.u64.u32 %rd6, %r1; shl.b64 %rd6, %rd6, 9; cvt.u64.u32 %rd5, %r3; add.u64 %rd6, %rd6, %rd5; add.u64 %rd6, %rd2, %rd6;\n"
            "    st.global.v4.f32 [%rd6], {%o0,%o1,%o2,%o3};\n"
            "    ret;\n}\n");
    }
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

/* ---- Single-Pass 128-bit Vectorized BF16 RMSNorm (up to 8192 cols!) ----
 * Block: 256 threads (8 warps), Grid: (rows, 1, 1).
 * Each thread caches up to 4 chunks x 8 BF16s (32 elems -> 8192 cols/CTA)
 * in registers via 128-bit ld.global.v4.b32 (SINGLE read of X!), reduces
 * across 8 warps in 32B SMEM, scales by weight_f32 (v4.f32), packs BF16x2,
 * and writes via 128-bit st.global.v4.b32. */
static char *gen_nv_fast_rmsnorm_bf16(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_nv_fast_rmsnorm_bf16", 48u, 256u);
    ops_sb_puts(&s,
        "    .shared .align 16 .b8 sh_sum[32];\n"
        "    .reg .pred %p<6>;\n"
        "    .reg .b32  %x<16>, %y<4>;\n"
        "    .reg .u32  %r<16>;\n"
        "    .reg .u64  %rd<10>;\n"
        "    .reg .f32  %f<16>, %w<8>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* x */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* w (f32) */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* y */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* rstd */
        "    ld.param.u32 %r0,  [ka+32];\n"  /* rows */
        "    ld.param.u32 %r1,  [ka+36];\n"  /* cols (multiple of 8, <= 8192) */
        "    ld.param.f32 %f0,  [ka+40];\n"  /* eps */
        "    mov.u32 %r2, %ctaid.x;\n"       /* row */
        "    mov.u32 %r3, %tid.x;\n"         /* tid 0..255 */
        "    shr.u32 %r4, %r3, 5;\n"         /* warp 0..7 */
        "    and.b32 %r5, %r3, 31;\n"        /* lane 0..31 */
        "    setp.ge.u32 %p0, %r2, %r0; @%p0 bra $Ldone;\n"
        "    mul.wide.u32 %rd4, %r2, %r1; shl.b64 %rd4, %rd4, 1;\n"
        "    add.u64 %rd5, %rd0, %rd4;\n"    /* x_row */
        "    add.u64 %rd6, %rd2, %rd4;\n"    /* y_row */
        "    shl.b32 %r6, %r3, 3;\n"         /* col0 = tid * 8 */
        "    mov.f32 %f1, 0F00000000;\n");   /* ss */
    for (int c = 0; c < 4; ++c) {
        unsigned coff = (unsigned)(c * 2048);
        ops_sb_add(&s,
            "    add.u32 %%r7, %%r6, %u;\n"
            "    setp.lt.u32 %%p%d, %%r7, %%r1;\n"
            "    @!%%p%d bra $Lrd_skip_%d;\n"
            "    cvt.u64.u32 %%rd7, %%r7; shl.b64 %%rd7, %%rd7, 1; add.u64 %%rd8, %%rd5, %%rd7;\n"
            "    ld.global.v4.b32 {%%x%d,%%x%d,%%x%d,%%x%d}, [%%rd8];\n",
            coff, c + 1, c + 1, c, c * 4, c * 4 + 1, c * 4 + 2, c * 4 + 3);
        for (int i = 0; i < 4; ++i) {
            int xr = c * 4 + i;
            ops_sb_add(&s,
                "    shl.b32 %%r8, %%x%d, 16; mov.b32 %%f2, %%r8; fma.rn.f32 %%f1, %%f2, %%f2, %%f1;\n"
                "    and.b32 %%r9, %%x%d, 0xffff0000; mov.b32 %%f3, %%r9; fma.rn.f32 %%f1, %%f3, %%f3, %%f1;\n",
                xr, xr);
        }
        ops_sb_add(&s, "$Lrd_skip_%d:\n", c);
    }
    /* Warp butterfly sum + 8-warp SMEM reduction */
    ops_sb_puts(&s,
        "    mov.b32 %r8, %f1; shfl.sync.bfly.b32 %r9, %r8, 16, 0x1f, 0xffffffff; mov.b32 %f2, %r9; add.f32 %f1, %f1, %f2;\n"
        "    mov.b32 %r8, %f1; shfl.sync.bfly.b32 %r9, %r8, 8,  0x1f, 0xffffffff; mov.b32 %f2, %r9; add.f32 %f1, %f1, %f2;\n"
        "    mov.b32 %r8, %f1; shfl.sync.bfly.b32 %r9, %r8, 4,  0x1f, 0xffffffff; mov.b32 %f2, %r9; add.f32 %f1, %f1, %f2;\n"
        "    mov.b32 %r8, %f1; shfl.sync.bfly.b32 %r9, %r8, 2,  0x1f, 0xffffffff; mov.b32 %f2, %r9; add.f32 %f1, %f1, %f2;\n"
        "    mov.b32 %r8, %f1; shfl.sync.bfly.b32 %r9, %r8, 1,  0x1f, 0xffffffff; mov.b32 %f2, %r9; add.f32 %f1, %f1, %f2;\n"
        "    setp.eq.u32 %p5, %r5, 0; @!%p5 bra $Lns;\n"
        "    shl.b32 %r10, %r4, 2; mov.u32 %r11, sh_sum; add.u32 %r11, %r11, %r10; st.shared.f32 [%r11], %f1;\n"
        "$Lns:\n    bar.sync 0;\n"
        "    mov.u32 %r11, sh_sum;\n"
        "    ld.shared.f32 %f1, [%r11+0];  ld.shared.f32 %f2, [%r11+4];  add.f32 %f1, %f1, %f2;\n"
        "    ld.shared.f32 %f3, [%r11+8];  ld.shared.f32 %f4, [%r11+12]; add.f32 %f3, %f3, %f4; add.f32 %f1, %f1, %f3;\n"
        "    ld.shared.f32 %f2, [%r11+16]; ld.shared.f32 %f3, [%r11+20]; add.f32 %f2, %f2, %f3;\n"
        "    ld.shared.f32 %f4, [%r11+24]; ld.shared.f32 %f5, [%r11+28]; add.f32 %f4, %f4, %f5; add.f32 %f2, %f2, %f4;\n"
        "    add.f32 %f1, %f1, %f2;\n"
        "    cvt.rn.f32.u32 %f6, %r1; rcp.approx.ftz.f32 %f6, %f6;\n"
        "    fma.rn.f32 %f1, %f1, %f6, %f0; rsqrt.approx.ftz.f32 %f1, %f1;\n"
        "    setp.ne.u32 %p5, %r3, 0; @%p5 bra $Lwr;\n"
        "    setp.eq.u64 %p5, %rd3, 0; @%p5 bra $Lwr;\n"
        "    mad.wide.u32 %rd7, %r2, 4, %rd3; st.global.f32 [%rd7], %f1;\n"
        "$Lwr:\n");
    for (int c = 0; c < 4; ++c) {
        unsigned coff = (unsigned)(c * 2048);
        ops_sb_add(&s,
            "    @!%%p%d bra $Lwr_skip_%d;\n"
            "    add.u32 %%r7, %%r6, %u;\n"
            "    mad.wide.u32 %%rd8, %%r7, 4, %%rd1;\n"
            "    ld.global.nc.v4.f32 {%%w0,%%w1,%%w2,%%w3}, [%%rd8];\n"
            "    ld.global.nc.v4.f32 {%%w4,%%w5,%%w6,%%w7}, [%%rd8+16];\n",
            c + 1, c, coff);
        for (int i = 0; i < 4; ++i) {
            int xr = c * 4 + i;
            ops_sb_add(&s,
                "    shl.b32 %%r8, %%x%d, 16; mov.b32 %%f2, %%r8; mul.f32 %%f2, %%f2, %%f1; mul.f32 %%f2, %%f2, %%w%d;\n"
                "    and.b32 %%r9, %%x%d, 0xffff0000; mov.b32 %%f3, %%r9; mul.f32 %%f3, %%f3, %%f1; mul.f32 %%f3, %%f3, %%w%d;\n"
                "    cvt.rn.bf16x2.f32 %%y%d, %%f3, %%f2;\n",
                xr, i * 2, xr, i * 2 + 1, i);
        }
        ops_sb_add(&s,
            "    cvt.u64.u32 %%rd7, %%r7; shl.b64 %%rd7, %%rd7, 1; add.u64 %%rd9, %%rd6, %%rd7;\n"
            "    st.global.v4.b32 [%%rd9], {%%y0,%%y1,%%y2,%%y3};\n"
            "$Lwr_skip_%d:\n", c);
    }
    ops_sb_puts(&s, "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

/* ---- 128-bit Vectorized BF16 SwiGLU (8 BF16s/thread = 2048/CTA!) ---- */
static char *gen_nv_fast_swiglu_bf16(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_nv_fast_swiglu_bf16", 48u, 256u);
    ops_sb_puts(&s,
        "    .reg .pred %p0;\n"
        "    .reg .b32  %g<4>, %u<4>, %o<4>;\n"
        "    .reg .u32  %r<6>;\n"
        "    .reg .u64  %rd<8>;\n"
        "    .reg .f32  %f<8>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* gate */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* up */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* out */
        "    ld.param.u32 %r0,  [ka+40];\n"  /* count (multiple of 8) */
        "    mov.u32 %r1, %ctaid.x; shl.b32 %r1, %r1, 8; mov.u32 %r2, %tid.x; add.u32 %r1, %r1, %r2;\n"
        "    shl.b32 %r1, %r1, 3;\n"         /* elem = tid_global * 8 */
        "    setp.ge.u32 %p0, %r1, %r0; @%p0 bra $Ldone;\n"
        "    cvt.u64.u32 %rd3, %r1; shl.b64 %rd3, %rd3, 1;\n"
        "    add.u64 %rd4, %rd0, %rd3; ld.global.v4.b32 {%g0,%g1,%g2,%g3}, [%rd4];\n"
        "    add.u64 %rd5, %rd1, %rd3; ld.global.v4.b32 {%u0,%u1,%u2,%u3}, [%rd5];\n");
    for (int i = 0; i < 4; ++i) {
        ops_sb_add(&s,
            "    shl.b32 %%r3, %%g%d, 16; mov.b32 %%f0, %%r3; shl.b32 %%r4, %%u%d, 16; mov.b32 %%f1, %%r4;\n"
            "    mul.f32 %%f2, %%f0, 0Fbfb8aa3b; ex2.approx.ftz.f32 %%f2, %%f2; add.f32 %%f2, %%f2, 0F3f800000; rcp.approx.ftz.f32 %%f2, %%f2;\n"
            "    mul.f32 %%f0, %%f0, %%f2; mul.f32 %%f0, %%f0, %%f1;\n"
            "    and.b32 %%r3, %%g%d, 0xffff0000; mov.b32 %%f3, %%r3; and.b32 %%r4, %%u%d, 0xffff0000; mov.b32 %%f4, %%r4;\n"
            "    mul.f32 %%f5, %%f3, 0Fbfb8aa3b; ex2.approx.ftz.f32 %%f5, %%f5; add.f32 %%f5, %%f5, 0F3f800000; rcp.approx.ftz.f32 %%f5, %%f5;\n"
            "    mul.f32 %%f3, %%f3, %%f5; mul.f32 %%f3, %%f3, %%f4;\n"
            "    cvt.rn.bf16x2.f32 %%o%d, %%f3, %%f0;\n",
            i, i, i, i, i);
    }
    ops_sb_puts(&s,
        "    add.u64 %rd6, %rd2, %rd3; st.global.v4.b32 [%rd6], {%o0,%o1,%o2,%o3};\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

/* ---- Vectorized 128-bit Split-K Reduction Kernel (F32 partials -> BF16/F32) ---- */
static char *gen_nv_fast_splitk_reduce(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_nv_fast_splitk_reduce", 32u, 256u);
    ops_sb_puts(&s,
        "    .reg .pred %p<3>;\n"
        "    .reg .b32  %o<4>;\n"
        "    .reg .u32  %r<8>;\n"
        "    .reg .u64  %rd<8>;\n"
        "    .reg .f32  %s<8>, %v<8>, %f0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* partial_va (F32[sk, mn]) */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* c_va */
        "    ld.param.u32 %r0,  [ka+16];\n"  /* mn (multiple of 8) */
        "    ld.param.u32 %r1,  [ka+20];\n"  /* split_k */
        "    ld.param.u32 %r2,  [ka+24];\n"  /* flags: bit2=out_bf16 */
        "    ld.param.f32 %f0,  [ka+28];\n"  /* alpha */
        "    mov.u32 %r3, %ctaid.x; shl.b32 %r3, %r3, 8; mov.u32 %r4, %tid.x; add.u32 %r3, %r3, %r4;\n"
        "    shl.b32 %r3, %r3, 3;\n"         /* elem = tid_global * 8 */
        "    setp.ge.u32 %p0, %r3, %r0; @%p0 bra $Ldone;\n"
        "    cvt.u64.u32 %rd2, %r0; shl.b64 %rd2, %rd2, 2;\n" /* slice_bytes = mn * 4 */
        "    cvt.u64.u32 %rd3, %r3; shl.b64 %rd4, %rd3, 2; add.u64 %rd4, %rd0, %rd4;\n"
        "    mov.f32 %s0, 0F00000000; mov.f32 %s1, 0F00000000; mov.f32 %s2, 0F00000000; mov.f32 %s3, 0F00000000;\n"
        "    mov.f32 %s4, 0F00000000; mov.f32 %s5, 0F00000000; mov.f32 %s6, 0F00000000; mov.f32 %s7, 0F00000000;\n"
        "    mov.u32 %r5, 0;\n"
        "$Lsk:\n"
        "    setp.ge.u32 %p0, %r5, %r1; @%p0 bra $Lsk_d;\n"
        "    ld.global.cs.v4.f32 {%v0,%v1,%v2,%v3}, [%rd4];\n"
        "    ld.global.cs.v4.f32 {%v4,%v5,%v6,%v7}, [%rd4+16];\n"
        "    add.f32 %s0, %s0, %v0; add.f32 %s1, %s1, %v1; add.f32 %s2, %s2, %v2; add.f32 %s3, %s3, %v3;\n"
        "    add.f32 %s4, %s4, %v4; add.f32 %s5, %s5, %v5; add.f32 %s6, %s6, %v6; add.f32 %s7, %s7, %v7;\n"
        "    add.u64 %rd4, %rd4, %rd2; add.u32 %r5, %r5, 1; bra $Lsk;\n"
        "$Lsk_d:\n"
        "    mul.f32 %s0, %s0, %f0; mul.f32 %s1, %s1, %f0; mul.f32 %s2, %s2, %f0; mul.f32 %s3, %s3, %f0;\n"
        "    mul.f32 %s4, %s4, %f0; mul.f32 %s5, %s5, %f0; mul.f32 %s6, %s6, %f0; mul.f32 %s7, %s7, %f0;\n"
        "    and.b32 %r6, %r2, 4; setp.ne.u32 %p1, %r6, 0; @!%p1 bra $Lsf32;\n"
        "    cvt.rn.bf16x2.f32 %o0, %s1, %s0; cvt.rn.bf16x2.f32 %o1, %s3, %s2;\n"
        "    cvt.rn.bf16x2.f32 %o2, %s5, %s4; cvt.rn.bf16x2.f32 %o3, %s7, %s6;\n"
        "    shl.b64 %rd5, %rd3, 1; add.u64 %rd5, %rd1, %rd5;\n"
        "    st.global.v4.b32 [%rd5], {%o0,%o1,%o2,%o3}; ret;\n"
        "$Lsf32:\n"
        "    shl.b64 %rd5, %rd3, 2; add.u64 %rd5, %rd1, %rd5;\n"
        "    st.global.v4.f32 [%rd5], {%s0,%s1,%s2,%s3}; st.global.v4.f32 [%rd5+16], {%s4,%s5,%s6,%s7};\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

/* ---- Blackwell 3-Stage Full-Cache-Line Tensor Core Grouped MoE BF16 (16x64x64) ----
 * Grid: (N/64, E, 1), Block: 128 threads (4 warps).
 * BK=64 BF16 = 128 bytes/row = ONE FULL 128B L2/GDDR7 CACHE LINE per row!
 * 3-stage cp.async.cg: sh_a[6 KiB] + sh_b[24 KiB] = 30 KiB -> 3 CTAs/SM!
 * 0-way bank-conflict XOR swizzle: c_swiz = c ^ (r & 7), k_sub = addr ^ {0,32,64,96}. */
static char *gen_nv_fast_moe_bf16_mma(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_nv_fast_moe_bf16_mma", 88u, 128u);
    ops_sb_puts(&s,
        "    .shared .align 128 .b8 sh_a[6144];\n"
        "    .shared .align 128 .b8 sh_b[24576];\n"
        "    .shared .align 16  .b8 sh_tok[64];\n"
        "    .reg .pred %p<10>;\n"
        "    .reg .b32  %a<8>, %b<8>, %pk<2>;\n"
        "    .reg .u32  %r<48>;\n"
        "    .reg .u64  %rd<24>;\n"
        "    .reg .f32  %f<8>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* x */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* w */
        "    ld.param.u64 %rd2, [ka+32];\n"  /* offsets */
        "    ld.param.u64 %rd3, [ka+40];\n"  /* sorted_tok */
        "    ld.param.u64 %rd4, [ka+48];\n"  /* y */
        "    ld.param.u32 %r0,  [ka+64];\n"  /* N (multiple of 64) */
        "    ld.param.u32 %r1,  [ka+68];\n"  /* K (multiple of 64) */
        "    ld.param.u32 %r2,  [ka+80];\n"  /* flags: bit2=has_sorted_tok */
        "    mov.u32 %r3, %ctaid.y;\n"       /* e */
        "    mad.wide.u32 %rd5, %r3, 4, %rd2;\n"
        "    ld.global.u32 %r4, [%rd5]; ld.global.u32 %r5, [%rd5+4];\n"
        "    setp.ge.u32 %p0, %r4, %r5; @%p0 bra $Ldone;\n"
        "    mov.u32 %r6, %tid.x; shr.u32 %r7, %r6, 5; and.b32 %r8, %r6, 31;\n"
        "    mov.u32 %r9, %ctaid.x; shl.b32 %r9, %r9, 6;\n" /* n0 = ctaid.x * 64 */
        "    and.b32 %r10, %r2, 4; setp.ne.u32 %p1, %r10, 0;\n"
        "    shl.b32 %r11, %r1, 1; cvt.u64.u32 %rd6, %r11;\n" /* k_bytes */
        "    mul.wide.u32 %rd7, %r3, %r0; cvt.u64.u32 %rd8, %r9; add.u64 %rd7, %rd7, %rd8;\n"
        "    mul.lo.u64 %rd7, %rd7, %rd6; add.u64 %rd7, %rd1, %rd7;\n" /* w_base */
        "    /* 128 threads = 16 rows x 8 chunks of 16B (128B full cache line per row!) */\n"
        "    shr.u32 %r12, %r6, 3; and.b32 %r13, %r6, 7;\n"
        "    and.b32 %r14, %r12, 7; xor.b32 %r14, %r13, %r14;\n" /* c_swiz = c0 ^ (r0 & 7) */
        "    shl.b32 %r15, %r12, 7; shl.b32 %r16, %r14, 4; add.u32 %r15, %r15, %r16;\n"
        "    mov.u32 %r17, sh_a; add.u32 %r17, %r17, %r15;\n"
        "    mov.u32 %r18, sh_b; add.u32 %r18, %r18, %r15;\n"
        "    shl.b32 %r19, %r13, 4; cvt.u64.u32 %rd9, %r19;\n" /* c0 * 16 */
        "    mul.wide.u32 %rd10, %r12, %r11; add.u64 %rd10, %rd7, %rd10; add.u64 %rd10, %rd10, %rd9;\n" /* g_b0_init */
        "    shl.b64 %rd11, %rd6, 4;\n"                         /* 16 * k_bytes */
        "    add.u64 %rd12, %rd10, %rd11;\n"                    /* g_b1_init */
        "    add.u64 %rd13, %rd12, %rd11;\n"                    /* g_b2_init */
        "    add.u64 %rd20, %rd13, %rd11;\n"                    /* g_b3_init */
        "    /* Warp ldmatrix read bases (128B row stride, c_swiz = c ^ (r & 7)) */\n"
        "    and.b32 %r20, %r8, 15; shr.u32 %r21, %r8, 4;\n"
        "    and.b32 %r22, %r20, 7; xor.b32 %r21, %r21, %r22;\n"
        "    shl.b32 %r20, %r20, 7; shl.b32 %r21, %r21, 4; add.u32 %r20, %r20, %r21;\n"
        "    mov.u32 %r23, sh_a; add.u32 %r23, %r23, %r20;\n" /* rd_a_base */
        "    shl.b32 %r24, %r7, 4;\n"
        "    and.b32 %r20, %r8, 7; shr.u32 %r21, %r8, 4; shl.b32 %r21, %r21, 3;\n"
        "    add.u32 %r20, %r20, %r21; add.u32 %r20, %r24, %r20;\n"
        "    shr.u32 %r21, %r8, 3; and.b32 %r21, %r21, 1;\n"
        "    and.b32 %r22, %r20, 7; xor.b32 %r21, %r21, %r22;\n"
        "    shl.b32 %r20, %r20, 7; shl.b32 %r21, %r21, 4; add.u32 %r20, %r20, %r21;\n"
        "    mov.u32 %r25, sh_b; add.u32 %r25, %r25, %r20;\n" /* rd_b_base */
        "    shr.u32 %r26, %r1, 6;\n" /* num_stages = K / 64 */
        "    mov.u32 %r27, %r4;\n");  /* m0 = s0 */
    ops_sb_puts(&s,
        "$Lm_loop:\n"
        "    setp.ge.u32 %p0, %r27, %r5; @%p0 bra $Ldone;\n"
        "    setp.lt.u32 %p2, %r6, 16; @!%p2 bra $Lntok;\n"
        "    add.u32 %r28, %r27, %r6; mov.u32 %r29, 0;\n"
        "    setp.lt.u32 %p3, %r28, %r5; @!%p3 bra $Lstok;\n"
        "    mov.u32 %r29, %r28;\n"
        "    @!%p1 bra $Lstok;\n"
        "    mad.wide.u32 %rd14, %r28, 4, %rd3; ld.global.u32 %r29, [%rd14];\n"
        "$Lstok:\n"
        "    shl.b32 %r30, %r6, 2; mov.u32 %r31, sh_tok; add.u32 %r31, %r31, %r30;\n"
        "    st.shared.u32 [%r31], %r29;\n"
        "$Lntok:\n    bar.sync 0;\n"
        "    add.u32 %r28, %r27, %r12; setp.lt.u32 %p6, %r28, %r5;\n"
        "    mov.u64 %rd14, %rd0;\n"
        "    @%p6 bra $La_val;\n"
        "    st.shared.v4.u32 [%r17],      {0,0,0,0};\n"
        "    st.shared.v4.u32 [%r17+2048], {0,0,0,0};\n"
        "    st.shared.v4.u32 [%r17+4096], {0,0,0,0};\n"
        "    bra $La_done;\n"
        "$La_val:\n"
        "    shl.b32 %r30, %r12, 2; mov.u32 %r31, sh_tok; add.u32 %r31, %r31, %r30;\n"
        "    ld.shared.u32 %r29, [%r31];\n"
        "    mul.wide.u32 %rd14, %r29, %r11; add.u64 %rd14, %rd0, %rd14; add.u64 %rd14, %rd14, %rd9;\n"
        "$La_done:\n"
        "    mov.u64 %rd15, %rd10; mov.u64 %rd16, %rd12; mov.u64 %rd17, %rd13; mov.u64 %rd18, %rd20;\n"
        "    mov.f32 %f0, 0F00000000; mov.f32 %f1, 0F00000000; mov.f32 %f2, 0F00000000; mov.f32 %f3, 0F00000000;\n"
        "    mov.f32 %f4, 0F00000000; mov.f32 %f5, 0F00000000; mov.f32 %f6, 0F00000000; mov.f32 %f7, 0F00000000;\n"
        "    mov.u32 %r32, %r17; mov.u32 %r33, %r18;\n" /* wr_a, wr_b */
        "    mov.u32 %r34, %r23; mov.u32 %r35, %r25;\n" /* rd_a, rd_b */
        "    mov.u32 %r36, 0; mov.u32 %r37, 0; mov.u32 %r38, 0;\n"); /* step, rd_st, wr_st */
    #define EMIT_MOE_CP() do { \
        ops_sb_puts(&s, \
            "    @%p6 cp.async.cg.shared.global [%r32], [%rd14], 16;\n" \
            "    cp.async.cg.shared.global [%r33],      [%rd15], 16;\n" \
            "    cp.async.cg.shared.global [%r33+2048], [%rd16], 16;\n" \
            "    cp.async.cg.shared.global [%r33+4096], [%rd17], 16;\n" \
            "    cp.async.cg.shared.global [%r33+6144], [%rd18], 16;\n" \
            "    cp.async.commit_group;\n" \
            "    add.u64 %rd14, %rd14, 128; add.u64 %rd15, %rd15, 128;\n" \
            "    add.u64 %rd16, %rd16, 128; add.u64 %rd17, %rd17, 128; add.u64 %rd18, %rd18, 128;\n"); \
    } while (0)
    #define EMIT_MOE_COMP() do { \
        ops_sb_puts(&s, \
            "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%a0,%a1,%a2,%a3}, [%r34];\n" \
            "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%b0,%b1,%b2,%b3}, [%r35];\n" \
            "    xor.b32 %r44, %r34, 32; xor.b32 %r45, %r35, 32;\n" \
            "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%a4,%a5,%a6,%a7}, [%r44];\n" \
            "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%b4,%b5,%b6,%b7}, [%r45];\n" \
            "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%f0,%f1,%f2,%f3}, {%a0,%a1,%a2,%a3}, {%b0,%b1}, {%f0,%f1,%f2,%f3};\n" \
            "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%f4,%f5,%f6,%f7}, {%a0,%a1,%a2,%a3}, {%b2,%b3}, {%f4,%f5,%f6,%f7};\n" \
            "    xor.b32 %r44, %r34, 64; xor.b32 %r45, %r35, 64;\n" \
            "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%a0,%a1,%a2,%a3}, [%r44];\n" \
            "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%b0,%b1,%b2,%b3}, [%r45];\n" \
            "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%f0,%f1,%f2,%f3}, {%a4,%a5,%a6,%a7}, {%b4,%b5}, {%f0,%f1,%f2,%f3};\n" \
            "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%f4,%f5,%f6,%f7}, {%a4,%a5,%a6,%a7}, {%b6,%b7}, {%f4,%f5,%f6,%f7};\n" \
            "    xor.b32 %r44, %r34, 96; xor.b32 %r45, %r35, 96;\n" \
            "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%a4,%a5,%a6,%a7}, [%r44];\n" \
            "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%b4,%b5,%b6,%b7}, [%r45];\n" \
            "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%f0,%f1,%f2,%f3}, {%a0,%a1,%a2,%a3}, {%b0,%b1}, {%f0,%f1,%f2,%f3};\n" \
            "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%f4,%f5,%f6,%f7}, {%a0,%a1,%a2,%a3}, {%b2,%b3}, {%f4,%f5,%f6,%f7};\n" \
            "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%f0,%f1,%f2,%f3}, {%a4,%a5,%a6,%a7}, {%b4,%b5}, {%f0,%f1,%f2,%f3};\n" \
            "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%f4,%f5,%f6,%f7}, {%a4,%a5,%a6,%a7}, {%b6,%b7}, {%f4,%f5,%f6,%f7};\n" \
            "    add.u32 %r37, %r37, 1; add.u32 %r34, %r34, 2048; add.u32 %r35, %r35, 8192;\n" \
            "    setp.eq.u32 %p5, %r37, 3;\n" \
            "    @%p5 mov.u32 %r37, 0; @%p5 sub.u32 %r34, %r34, 6144; @%p5 sub.u32 %r35, %r35, 24576;\n"); \
    } while (0)
    EMIT_MOE_CP();
    ops_sb_puts(&s,
        "    add.u32 %r32, %r32, 2048; add.u32 %r33, %r33, 8192; mov.u32 %r38, 1;\n"
        "    setp.ge.u32 %p4, %r26, 2; @!%p4 bra.uni $Lpro_d;\n");
    EMIT_MOE_CP();
    ops_sb_puts(&s,
        "    add.u32 %r32, %r32, 2048; add.u32 %r33, %r33, 8192; mov.u32 %r38, 2;\n"
        "$Lpro_d:\n"
        "    setp.le.u32 %p4, %r26, 2; @%p4 bra.uni $Lk_tail;\n"
        "    sub.u32 %r39, %r26, 2;\n"
        "$Lk_hot:\n"
        "    cp.async.wait_group 1; bar.sync 0;\n");
    EMIT_MOE_CP();
    ops_sb_puts(&s,
        "    add.u32 %r38, %r38, 1; add.u32 %r32, %r32, 2048; add.u32 %r33, %r33, 8192;\n"
        "    setp.eq.u32 %p5, %r38, 3;\n"
        "    @%p5 mov.u32 %r38, 0; @%p5 sub.u32 %r32, %r32, 6144; @%p5 sub.u32 %r33, %r33, 24576;\n");
    EMIT_MOE_COMP();
    ops_sb_puts(&s,
        "    add.u32 %r36, %r36, 1; setp.lt.u32 %p4, %r36, %r39; @%p4 bra.uni $Lk_hot;\n"
        "$Lk_tail:\n"
        "    setp.ge.u32 %p4, %r36, %r26; @%p4 bra.uni $Lk_done;\n"
        "    add.u32 %r46, %r36, 1; setp.lt.u32 %p5, %r46, %r26; @%p5 bra.uni $Ltw1;\n"
        "    cp.async.wait_group 0; bra.uni $Ltwd;\n"
        "$Ltw1:\n    cp.async.wait_group 1;\n"
        "$Ltwd:\n    bar.sync 0;\n");
    EMIT_MOE_COMP();
    ops_sb_puts(&s,
        "    add.u32 %r36, %r36, 1; bra.uni $Lk_tail;\n"
        "$Lk_done:\n"
        "    shr.u32 %r40, %r8, 2; add.u32 %r40, %r27, %r40;\n"
        "    add.u32 %r41, %r40, 8;\n"
        "    and.b32 %r42, %r8, 3; shl.b32 %r42, %r42, 1; add.u32 %r42, %r42, %r24; add.u32 %r42, %r42, %r9;\n"
        "    setp.lt.u32 %p8, %r40, %r5; @!%p8 bra $Lskip_r0;\n"
        "    mul.wide.u32 %rd19, %r40, %r0; cvt.u64.u32 %rd8, %r42; add.u64 %rd19, %rd19, %rd8;\n"
        "    shl.b64 %rd19, %rd19, 1; add.u64 %rd19, %rd4, %rd19;\n"
        "    cvt.rn.bf16x2.f32 %pk0, %f1, %f0; st.global.b32 [%rd19],    %pk0;\n"
        "    cvt.rn.bf16x2.f32 %pk1, %f5, %f4; st.global.b32 [%rd19+16], %pk1;\n"
        "$Lskip_r0:\n"
        "    setp.lt.u32 %p9, %r41, %r5; @!%p9 bra $Lskip_r1;\n"
        "    mul.wide.u32 %rd19, %r41, %r0; cvt.u64.u32 %rd8, %r42; add.u64 %rd19, %rd19, %rd8;\n"
        "    shl.b64 %rd19, %rd19, 1; add.u64 %rd19, %rd4, %rd19;\n"
        "    cvt.rn.bf16x2.f32 %pk0, %f3, %f2; st.global.b32 [%rd19],    %pk0;\n"
        "    cvt.rn.bf16x2.f32 %pk1, %f7, %f6; st.global.b32 [%rd19+16], %pk1;\n"
        "$Lskip_r1:\n"
        "    bar.sync 0; add.u32 %r27, %r27, 16; bra $Lm_loop;\n"
        "$Ldone:\n    ret;\n}\n");
    #undef EMIT_MOE_CP
    #undef EMIT_MOE_COMP
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

/* ---- Blackwell 3-Stage High-Throughput Grouped MoE BF16 (64x64x64) ----
 * Grid: (N/64, E, 1), Block: 256 threads (8 warps arranged 4M x 2N -> 16M x 32N/warp).
 * Reads each expert's weights ONLY ONCE for up to 64 tokens/expert (eliminating 2x-4x
 * weight re-reads on pp1024 across Qwen4, NemoChonk, and Inkling-2-Mini!).
 * 3-stage cp.async.cg: sh_a[24 KiB] + sh_b[24 KiB] + sh_tok[256B] = 48.25 KiB -> 2 CTAs/SM. */
static char *gen_nv_fast_moe_bf16_mma_m64(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_nv_fast_moe_bf16_mma_m64", 88u, 256u);
    ops_sb_puts(&s,
        "    .shared .align 128 .b8 sh_a[24576];\n"
        "    .shared .align 128 .b8 sh_b[24576];\n"
        "    .shared .align 16  .b8 sh_tok[256];\n"
        "    .reg .pred %p<12>;\n"
        "    .reg .b32  %a<4>, %b<8>, %pk<4>;\n"
        "    .reg .u32  %r<52>;\n"
        "    .reg .u64  %rd<24>;\n"
        "    .reg .f32  %f<16>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* x */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* w */
        "    ld.param.u64 %rd2, [ka+32];\n"  /* offsets */
        "    ld.param.u64 %rd3, [ka+40];\n"  /* sorted_tok */
        "    ld.param.u64 %rd4, [ka+48];\n"  /* y */
        "    ld.param.u32 %r0,  [ka+64];\n"  /* N (multiple of 64) */
        "    ld.param.u32 %r1,  [ka+68];\n"  /* K (multiple of 64) */
        "    ld.param.u32 %r2,  [ka+80];\n"  /* flags: bit2=has_sorted_tok */
        "    mov.u32 %r3, %ctaid.y;\n"
        "    mad.wide.u32 %rd5, %r3, 4, %rd2;\n"
        "    ld.global.u32 %r4, [%rd5]; ld.global.u32 %r5, [%rd5+4];\n"
        "    setp.ge.u32 %p0, %r4, %r5; @%p0 bra $Ldone;\n"
        "    mov.u32 %r6, %tid.x; shr.u32 %r7, %r6, 5; and.b32 %r8, %r6, 31;\n"
        "    shr.u32 %r47, %r7, 1; and.b32 %r48, %r7, 1;\n" /* wm 0..3, wn 0..1 */
        "    mov.u32 %r9, %ctaid.x; shl.b32 %r9, %r9, 6;\n" /* n0 = ctaid.x * 64 */
        "    and.b32 %r10, %r2, 4; setp.ne.u32 %p1, %r10, 0;\n"
        "    shl.b32 %r11, %r1, 1; cvt.u64.u32 %rd6, %r11;\n" /* k_bytes */
        "    mul.wide.u32 %rd7, %r3, %r0; cvt.u64.u32 %rd8, %r9; add.u64 %rd7, %rd7, %rd8;\n"
        "    mul.lo.u64 %rd7, %rd7, %rd6; add.u64 %rd7, %rd1, %rd7;\n" /* w_base */
        "    /* 256 threads = 32 rows x 8 chunks of 16B (each thread loads row r0 & r0+32) */\n"
        "    shr.u32 %r12, %r6, 3; and.b32 %r13, %r6, 7;\n"
        "    and.b32 %r14, %r12, 7; xor.b32 %r14, %r13, %r14;\n"
        "    shl.b32 %r15, %r12, 7; shl.b32 %r16, %r14, 4; add.u32 %r15, %r15, %r16;\n"
        "    mov.u32 %r17, sh_a; add.u32 %r17, %r17, %r15;\n"
        "    mov.u32 %r18, sh_b; add.u32 %r18, %r18, %r15;\n"
        "    shl.b32 %r19, %r13, 4; cvt.u64.u32 %rd9, %r19;\n" /* c0 * 16 */
        "    mul.wide.u32 %rd10, %r12, %r11; add.u64 %rd10, %rd7, %rd10; add.u64 %rd10, %rd10, %rd9;\n" /* g_b0_init */
        "    shl.b64 %rd11, %rd6, 5; add.u64 %rd12, %rd10, %rd11;\n" /* g_b1_init = +32*k_bytes */
        "    /* Warp ldmatrix read bases (4M x 2N -> 16M x 32N/warp) */\n"
        "    shl.b32 %r49, %r47, 4;\n" /* wm * 16 */
        "    and.b32 %r20, %r8, 15; add.u32 %r20, %r49, %r20;\n"
        "    shr.u32 %r21, %r8, 4; and.b32 %r22, %r20, 7; xor.b32 %r21, %r21, %r22;\n"
        "    shl.b32 %r20, %r20, 7; shl.b32 %r21, %r21, 4; add.u32 %r20, %r20, %r21;\n"
        "    mov.u32 %r23, sh_a; add.u32 %r23, %r23, %r20;\n" /* rd_a_base */
        "    shl.b32 %r24, %r48, 5;\n" /* wn * 32 */
        "    and.b32 %r20, %r8, 7; shr.u32 %r21, %r8, 4; shl.b32 %r21, %r21, 3;\n"
        "    add.u32 %r20, %r20, %r21; add.u32 %r20, %r24, %r20;\n"
        "    shr.u32 %r21, %r8, 3; and.b32 %r21, %r21, 1;\n"
        "    and.b32 %r22, %r20, 7; xor.b32 %r21, %r21, %r22;\n"
        "    shl.b32 %r20, %r20, 7; shl.b32 %r21, %r21, 4; add.u32 %r20, %r20, %r21;\n"
        "    mov.u32 %r25, sh_b; add.u32 %r25, %r25, %r20;\n" /* rd_b_base (+2048 = B_hi) */
        "    shr.u32 %r26, %r1, 6;\n" /* num_stages = K / 64 */
        "    mov.u32 %r27, %r4;\n");  /* m0 = s0 */
    ops_sb_puts(&s,
        "$Lm_loop:\n"
        "    setp.ge.u32 %p0, %r27, %r5; @%p0 bra $Ldone;\n"
        "    add.u32 %r28, %r27, %r49; setp.lt.u32 %p10, %r28, %r5;\n" /* warp active */
        "    setp.lt.u32 %p2, %r6, 64; @!%p2 bra $Lntok;\n"
        "    add.u32 %r28, %r27, %r6; mov.u32 %r29, 0;\n"
        "    setp.lt.u32 %p3, %r28, %r5; @!%p3 bra $Lstok;\n"
        "    mov.u32 %r29, %r28;\n"
        "    @!%p1 bra $Lstok;\n"
        "    mad.wide.u32 %rd14, %r28, 4, %rd3; ld.global.u32 %r29, [%rd14];\n"
        "$Lstok:\n"
        "    shl.b32 %r30, %r6, 2; mov.u32 %r31, sh_tok; add.u32 %r31, %r31, %r30;\n"
        "    st.shared.u32 [%r31], %r29;\n"
        "$Lntok:\n    bar.sync 0;\n"
        "    add.u32 %r28, %r27, %r12; setp.lt.u32 %p6, %r28, %r5;\n"
        "    mov.u64 %rd14, %rd0;\n"
        "    @!%p6 bra $La0_dn;\n"
        "    shl.b32 %r30, %r12, 2; mov.u32 %r31, sh_tok; add.u32 %r31, %r31, %r30;\n"
        "    ld.shared.u32 %r29, [%r31];\n"
        "    mul.wide.u32 %rd14, %r29, %r11; add.u64 %rd14, %rd0, %rd14; add.u64 %rd14, %rd14, %rd9;\n"
        "$La0_dn:\n"
        "    add.u32 %r28, %r28, 32; setp.lt.u32 %p7, %r28, %r5;\n"
        "    mov.u64 %rd13, %rd0;\n"
        "    @!%p7 bra $La1_dn;\n"
        "    add.u32 %r30, %r12, 32; shl.b32 %r30, %r30, 2; mov.u32 %r31, sh_tok; add.u32 %r31, %r31, %r30;\n"
        "    ld.shared.u32 %r29, [%r31];\n"
        "    mul.wide.u32 %rd13, %r29, %r11; add.u64 %rd13, %rd0, %rd13; add.u64 %rd13, %rd13, %rd9;\n"
        "$La1_dn:\n"
        "    mov.u64 %rd15, %rd10; mov.u64 %rd16, %rd12;\n"
        "    mov.f32 %f0,  0F00000000; mov.f32 %f1,  0F00000000; mov.f32 %f2,  0F00000000; mov.f32 %f3,  0F00000000;\n"
        "    mov.f32 %f4,  0F00000000; mov.f32 %f5,  0F00000000; mov.f32 %f6,  0F00000000; mov.f32 %f7,  0F00000000;\n"
        "    mov.f32 %f8,  0F00000000; mov.f32 %f9,  0F00000000; mov.f32 %f10, 0F00000000; mov.f32 %f11, 0F00000000;\n"
        "    mov.f32 %f12, 0F00000000; mov.f32 %f13, 0F00000000; mov.f32 %f14, 0F00000000; mov.f32 %f15, 0F00000000;\n"
        "    mov.u32 %r32, %r17; mov.u32 %r33, %r18;\n" /* wr_a, wr_b */
        "    mov.u32 %r34, %r23; mov.u32 %r35, %r25;\n" /* rd_a, rd_b */
        "    mov.u32 %r36, 0; mov.u32 %r37, 0; mov.u32 %r38, 0;\n");
    #define EMIT_M64_CP() do { \
        ops_sb_puts(&s, \
            "    @%p6 cp.async.cg.shared.global [%r32],      [%rd14], 16;\n" \
            "    @%p7 cp.async.cg.shared.global [%r32+4096], [%rd13], 16;\n" \
            "    cp.async.cg.shared.global [%r33],      [%rd15], 16;\n" \
            "    cp.async.cg.shared.global [%r33+4096], [%rd16], 16;\n" \
            "    cp.async.commit_group;\n" \
            "    add.u64 %rd14, %rd14, 128; add.u64 %rd13, %rd13, 128;\n" \
            "    add.u64 %rd15, %rd15, 128; add.u64 %rd16, %rd16, 128;\n"); \
    } while (0)
    #define EMIT_M64_COMP(tag) do { \
        ops_sb_add(&s, "    @!%%p10 bra.uni $Lsk_%s;\n", tag); \
        for (int ks = 0; ks < 4; ++ks) { \
            unsigned xo = (unsigned)(ks * 32); \
            if (xo == 0u) { \
                ops_sb_puts(&s, \
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%a0,%a1,%a2,%a3}, [%r34];\n" \
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%b0,%b1,%b2,%b3}, [%r35];\n" \
                    "    add.u32 %r46, %r35, 2048;\n" \
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%b4,%b5,%b6,%b7}, [%r46];\n"); \
            } else { \
                ops_sb_add(&s, \
                    "    xor.b32 %%r44, %%r34, %u; xor.b32 %%r45, %%r35, %u; add.u32 %%r46, %%r45, 2048;\n" \
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%%a0,%%a1,%%a2,%%a3}, [%%r44];\n" \
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%%b0,%%b1,%%b2,%%b3}, [%%r45];\n" \
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%%b4,%%b5,%%b6,%%b7}, [%%r46];\n", xo, xo); \
            } \
            ops_sb_puts(&s, \
                "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%f0,%f1,%f2,%f3},     {%a0,%a1,%a2,%a3}, {%b0,%b1}, {%f0,%f1,%f2,%f3};\n" \
                "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%f4,%f5,%f6,%f7},     {%a0,%a1,%a2,%a3}, {%b2,%b3}, {%f4,%f5,%f6,%f7};\n" \
                "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%f8,%f9,%f10,%f11},   {%a0,%a1,%a2,%a3}, {%b4,%b5}, {%f8,%f9,%f10,%f11};\n" \
                "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%f12,%f13,%f14,%f15}, {%a0,%a1,%a2,%a3}, {%b6,%b7}, {%f12,%f13,%f14,%f15};\n"); \
        } \
        ops_sb_add(&s, \
            "$Lsk_%s:\n" \
            "    add.u32 %%r37, %%r37, 1; add.u32 %%r34, %%r34, 8192; add.u32 %%r35, %%r35, 8192;\n" \
            "    setp.eq.u32 %%p5, %%r37, 3;\n" \
            "    @%%p5 mov.u32 %%r37, 0; @%%p5 sub.u32 %%r34, %%r34, 24576; @%%p5 sub.u32 %%r35, %%r35, 24576;\n", tag); \
    } while (0)
    EMIT_M64_CP();
    ops_sb_puts(&s,
        "    add.u32 %r32, %r32, 8192; add.u32 %r33, %r33, 8192; mov.u32 %r38, 1;\n"
        "    setp.ge.u32 %p4, %r26, 2; @!%p4 bra.uni $Lpro_d;\n");
    EMIT_M64_CP();
    ops_sb_puts(&s,
        "    add.u32 %r32, %r32, 8192; add.u32 %r33, %r33, 8192; mov.u32 %r38, 2;\n"
        "$Lpro_d:\n"
        "    setp.le.u32 %p4, %r26, 2; @%p4 bra.uni $Lk_tail;\n"
        "    sub.u32 %r39, %r26, 2;\n"
        "$Lk_hot:\n"
        "    cp.async.wait_group 1; bar.sync 0;\n");
    EMIT_M64_CP();
    ops_sb_puts(&s,
        "    add.u32 %r38, %r38, 1; add.u32 %r32, %r32, 8192; add.u32 %r33, %r33, 8192;\n"
        "    setp.eq.u32 %p5, %r38, 3;\n"
        "    @%p5 mov.u32 %r38, 0; @%p5 sub.u32 %r32, %r32, 24576; @%p5 sub.u32 %r33, %r33, 24576;\n");
    EMIT_M64_COMP("h");
    ops_sb_puts(&s,
        "    add.u32 %r36, %r36, 1; setp.lt.u32 %p4, %r36, %r39; @%p4 bra.uni $Lk_hot;\n"
        "$Lk_tail:\n"
        "    setp.ge.u32 %p4, %r36, %r26; @%p4 bra.uni $Lk_done;\n"
        "    add.u32 %r46, %r36, 1; setp.lt.u32 %p5, %r46, %r26; @%p5 bra.uni $Ltw1;\n"
        "    cp.async.wait_group 0; bra.uni $Ltwd;\n"
        "$Ltw1:\n    cp.async.wait_group 1;\n"
        "$Ltwd:\n    bar.sync 0;\n");
    EMIT_M64_COMP("t");
    ops_sb_puts(&s,
        "    add.u32 %r36, %r36, 1; bra.uni $Lk_tail;\n"
        "$Lk_done:\n"
        "    @!%p10 bra.uni $Lskip_ep;\n"
        "    shr.u32 %r40, %r8, 2; add.u32 %r40, %r40, %r49; add.u32 %r40, %r27, %r40;\n"
        "    add.u32 %r41, %r40, 8;\n"
        "    and.b32 %r42, %r8, 3; shl.b32 %r42, %r42, 1; add.u32 %r42, %r42, %r24; add.u32 %r42, %r42, %r9;\n"
        "    setp.lt.u32 %p8, %r40, %r5; @!%p8 bra $Lskip_r0;\n"
        "    mul.wide.u32 %rd19, %r40, %r0; cvt.u64.u32 %rd8, %r42; add.u64 %rd19, %rd19, %rd8;\n"
        "    shl.b64 %rd19, %rd19, 1; add.u64 %rd19, %rd4, %rd19;\n"
        "    cvt.rn.bf16x2.f32 %pk0, %f1,  %f0;  st.global.b32 [%rd19],    %pk0;\n"
        "    cvt.rn.bf16x2.f32 %pk1, %f5,  %f4;  st.global.b32 [%rd19+16], %pk1;\n"
        "    cvt.rn.bf16x2.f32 %pk2, %f9,  %f8;  st.global.b32 [%rd19+32], %pk2;\n"
        "    cvt.rn.bf16x2.f32 %pk3, %f13, %f12; st.global.b32 [%rd19+48], %pk3;\n"
        "$Lskip_r0:\n"
        "    setp.lt.u32 %p9, %r41, %r5; @!%p9 bra $Lskip_ep;\n"
        "    mul.wide.u32 %rd19, %r41, %r0; cvt.u64.u32 %rd8, %r42; add.u64 %rd19, %rd19, %rd8;\n"
        "    shl.b64 %rd19, %rd19, 1; add.u64 %rd19, %rd4, %rd19;\n"
        "    cvt.rn.bf16x2.f32 %pk0, %f3,  %f2;  st.global.b32 [%rd19],    %pk0;\n"
        "    cvt.rn.bf16x2.f32 %pk1, %f7,  %f6;  st.global.b32 [%rd19+16], %pk1;\n"
        "    cvt.rn.bf16x2.f32 %pk2, %f11, %f10; st.global.b32 [%rd19+32], %pk2;\n"
        "    cvt.rn.bf16x2.f32 %pk3, %f15, %f14; st.global.b32 [%rd19+48], %pk3;\n"
        "$Lskip_ep:\n"
        "    bar.sync 0; add.u32 %r27, %r27, 64; bra $Lm_loop;\n"
        "$Ldone:\n    ret;\n}\n");
    #undef EMIT_M64_CP
    #undef EMIT_M64_COMP
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

/* ---- Native Blackwell 256-Thread Prefetched MXFP4 MoE GEMM (64x64x64) ----
 * Block: 256 threads (8 warps arranged 4M x 2N -> 16M x 32N/warp), 16.5 KiB SMEM!
 * Each thread loads 8B (16 MXFP4 elems) via ld.global.cs.v2.b32 -> 2x faster dequant
 * on decode AND single-pass weight read for up to 64 tokens/expert on pp1024!
 * Inactive M-warps cooperatively decode B and skip MMAs cleanly. */
static char *gen_nv_fast_moe_mxfp4_mma(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_nv_fast_moe_mxfp4_mma", 64u, 256u);
    ops_sb_puts(&s,
        "    .shared .align 128 .b8 sh_a[8192];\n"
        "    .shared .align 128 .b8 sh_b[8192];\n"
        "    .shared .align 16  .b8 sh_s[512];\n"
        "    .reg .pred %p<8>;\n"
        "    .reg .b8   %q<4>;\n"
        "    .reg .b32  %a<4>, %b<8>, %w<2>, %pw<2>, %d<4>;\n"
        "    .reg .u32  %r<50>;\n"
        "    .reg .u64  %rd<16>;\n"
        "    .reg .f32  %f<16>, %t<16>, %x<8>, %sc<8>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* x (f32) */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* wq (u8) */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* ws (u8) */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* off */
        "    ld.param.u64 %rd4, [ka+32];\n"  /* y (f32) */
        "    ld.param.u32 %r0,  [ka+44];\n"  /* N (multiple of 64) */
        "    ld.param.u32 %r1,  [ka+48];\n"  /* K (multiple of 64) */
        "    mov.u32 %r2, %ctaid.y;\n"
        "    mad.wide.u32 %rd5, %r2, 4, %rd3;\n"
        "    ld.global.u32 %r3, [%rd5]; ld.global.u32 %r4, [%rd5+4];\n"
        "    setp.ge.u32 %p0, %r3, %r4; @%p0 bra $Ldone;\n"
        "    mov.u32 %r5, %tid.x; shr.u32 %r6, %r5, 5; and.b32 %r7, %r5, 31;\n"
        "    shr.u32 %r44, %r6, 1; and.b32 %r45, %r6, 1;\n" /* wm 0..3, wn 0..1 */
        "    shl.b32 %r46, %r44, 4; shl.b32 %r32, %r45, 5;\n" /* wm*16, wn*32 */
        "    mov.u32 %r8, %ctaid.x; shl.b32 %r8, %r8, 6;\n" /* n0 */
        "    shr.u32 %r9, %r1, 5;\n"                        /* k_blks = K / 32 */
        "    shr.u32 %r40, %r1, 6;\n"                       /* num_stages = K / 64 */
        "    mul.wide.u32 %rd6, %r2, %r0; cvt.u64.u32 %rd7, %r8; add.u64 %rd6, %rd6, %rd7;\n"
        "    cvt.u64.u32 %rd8, %r9; mul.lo.u64 %rd6, %rd6, %rd8;\n"
        "    add.u64 %rd9, %rd2, %rd6;\n"                   /* ws_base */
        "    shl.b64 %rd10, %rd6, 4; add.u64 %rd10, %rd1, %rd10;\n" /* wq_base */
        "    /* 256 threads: row = tid>>2 (0..63), q_chunk = tid&3 (0..3 -> 8B MXFP4 = 16 elems) */\n"
        "    shr.u32 %r10, %r5, 2; and.b32 %r11, %r5, 3;\n"
        "    shr.u32 %r18, %r11, 1; and.b32 %r19, %r11, 1;\n" /* blk 0..1, half 0..1 */
        "    setp.eq.u32 %p6, %r19, 0;\n"                     /* only even threads load ws */
        "    shl.b32 %r12, %r11, 1; and.b32 %r13, %r10, 7; xor.b32 %r14, %r12, %r13;\n"
        "    shl.b32 %r15, %r10, 7; shl.b32 %r20, %r14, 4; add.u32 %r21, %r15, %r20;\n"
        "    xor.b32 %r22, %r14, 1; shl.b32 %r22, %r22, 4; add.u32 %r23, %r15, %r22;\n"
        "    mov.u32 %r16, sh_a; add.u32 %r16, %r16, %r21;\n" /* wr_a0 */
        "    mov.u32 %r17, sh_a; add.u32 %r17, %r17, %r23;\n" /* wr_a1 */
        "    mov.u32 %r25, sh_b; add.u32 %r25, %r25, %r21;\n" /* wr_b0 */
        "    mov.u32 %r26, sh_b; add.u32 %r26, %r26, %r23;\n" /* wr_b1 */
        "    shl.b32 %r22, %r18, 8; shl.b32 %r23, %r10, 2; add.u32 %r22, %r22, %r23;\n"
        "    mov.u32 %r43, sh_s; add.u32 %r43, %r43, %r22;\n" /* wr_s = sh_s + blk*256 + row*4 */
        "    mul.wide.u32 %rd11, %r10, %r9; cvt.u64.u32 %rd7, %r18; add.u64 %rd11, %rd11, %rd7;\n"
        "    add.u64 %rd12, %rd9, %rd11;\n"                   /* g_ws_init */
        "    shl.b64 %rd11, %rd11, 4; shl.b32 %r22, %r19, 3; cvt.u64.u32 %rd7, %r22;\n"
        "    add.u64 %rd11, %rd11, %rd7; add.u64 %rd11, %rd10, %rd11;\n" /* g_wq_init */
        "    /* Warp ldmatrix read bases (4M x 2N -> 16M x 32N/warp) */\n"
        "    and.b32 %r28, %r7, 15; add.u32 %r28, %r46, %r28;\n"
        "    shr.u32 %r29, %r7, 4; and.b32 %r30, %r28, 7; xor.b32 %r29, %r29, %r30;\n"
        "    shl.b32 %r28, %r28, 7; shl.b32 %r29, %r29, 4; add.u32 %r28, %r28, %r29;\n"
        "    mov.u32 %r31, sh_a; add.u32 %r31, %r31, %r28;\n" /* rd_a */
        "    and.b32 %r28, %r7, 7; shr.u32 %r29, %r7, 4; shl.b32 %r29, %r29, 3;\n"
        "    add.u32 %r28, %r28, %r29; add.u32 %r28, %r32, %r28;\n"
        "    shr.u32 %r29, %r7, 3; and.b32 %r29, %r29, 1;\n"
        "    and.b32 %r30, %r28, 7; xor.b32 %r29, %r29, %r30;\n"
        "    shl.b32 %r28, %r28, 7; shl.b32 %r29, %r29, 4; add.u32 %r28, %r28, %r29;\n"
        "    mov.u32 %r33, sh_b; add.u32 %r33, %r33, %r28;\n" /* rd_b (+2048 = B_hi) */
        "    and.b32 %r34, %r7, 3; shl.b32 %r34, %r34, 1; add.u32 %r34, %r32, %r34;\n"
        "    shl.b32 %r35, %r34, 2; mov.u32 %r36, sh_s; add.u32 %r36, %r36, %r35;\n"
        "    mov.u32 %r37, %r3;\n");
    ops_sb_puts(&s,
        "$Lm_loop:\n"
        "    setp.ge.u32 %p0, %r37, %r4; @%p0 bra $Ldone;\n"
        "    add.u32 %r28, %r37, %r46; setp.lt.u32 %p5, %r28, %r4;\n" /* warp active */
        "    add.u32 %r28, %r37, %r10; setp.lt.u32 %p1, %r28, %r4;\n" /* row_a valid */
        "    mul.wide.u32 %rd13, %r28, %r1; shl.b32 %r29, %r11, 4; cvt.u64.u32 %rd7, %r29;\n"
        "    add.u64 %rd13, %rd13, %rd7; shl.b64 %rd13, %rd13, 2; add.u64 %rd13, %rd0, %rd13;\n"
        "    mov.u64 %rd14, %rd11; mov.u64 %rd15, %rd12;\n"
        "    mov.f32 %f0,  0F00000000; mov.f32 %f1,  0F00000000; mov.f32 %f2,  0F00000000; mov.f32 %f3,  0F00000000;\n"
        "    mov.f32 %f4,  0F00000000; mov.f32 %f5,  0F00000000; mov.f32 %f6,  0F00000000; mov.f32 %f7,  0F00000000;\n"
        "    mov.f32 %f8,  0F00000000; mov.f32 %f9,  0F00000000; mov.f32 %f10, 0F00000000; mov.f32 %f11, 0F00000000;\n"
        "    mov.f32 %f12, 0F00000000; mov.f32 %f13, 0F00000000; mov.f32 %f14, 0F00000000; mov.f32 %f15, 0F00000000;\n"
        "    ld.global.cs.v2.b32 {%pw0,%pw1}, [%rd14];\n"
        "    @%p6 ld.global.cs.u8 %r39, [%rd15];\n"
        "    add.u64 %rd14, %rd14, 32; add.u64 %rd15, %rd15, 2;\n"
        "    mov.u32 %r38, 0;\n"
        "$Lk_loop:\n"
        "    @!%p1 bra $La_dn;\n"
        "    ld.global.nc.v4.f32 {%x0,%x1,%x2,%x3}, [%rd13];\n"
        "    ld.global.nc.v4.f32 {%x4,%x5,%x6,%x7}, [%rd13+16];\n"
        "    cvt.rn.f16x2.f32 %d0, %x1, %x0; cvt.rn.f16x2.f32 %d1, %x3, %x2;\n"
        "    cvt.rn.f16x2.f32 %d2, %x5, %x4; cvt.rn.f16x2.f32 %d3, %x7, %x6;\n"
        "    st.shared.v4.b32 [%r16], {%d0,%d1,%d2,%d3};\n"
        "    ld.global.nc.v4.f32 {%x0,%x1,%x2,%x3}, [%rd13+32];\n"
        "    ld.global.nc.v4.f32 {%x4,%x5,%x6,%x7}, [%rd13+48];\n"
        "    cvt.rn.f16x2.f32 %d0, %x1, %x0; cvt.rn.f16x2.f32 %d1, %x3, %x2;\n"
        "    cvt.rn.f16x2.f32 %d2, %x5, %x4; cvt.rn.f16x2.f32 %d3, %x7, %x6;\n"
        "    st.shared.v4.b32 [%r17], {%d0,%d1,%d2,%d3};\n"
        "$La_dn:\n"
        "    add.u64 %rd13, %rd13, 256;\n"
        "    mov.b32 %w0, %pw0; mov.b32 %w1, %pw1;\n"
        "    @!%p6 bra $Lno_ws;\n"
        "    shl.b32 %r29, %r39, 23; st.shared.u32 [%r43], %r29;\n"
        "$Lno_ws:\n"
        "    add.u32 %r30, %r38, 1; setp.lt.u32 %p2, %r30, %r40; @!%p2 bra $Lno_pf;\n"
        "    ld.global.cs.v2.b32 {%pw0,%pw1}, [%rd14];\n"
        "    @%p6 ld.global.cs.u8 %r39, [%rd15];\n"
        "    add.u64 %rd14, %rd14, 32; add.u64 %rd15, %rd15, 2;\n"
        "$Lno_pf:\n"
        "    mov.b32 {%q0,%q1,%q2,%q3}, %w0;\n"
        "    cvt.rn.f16x2.e2m1x2 %d0, %q0; cvt.rn.f16x2.e2m1x2 %d1, %q1; cvt.rn.f16x2.e2m1x2 %d2, %q2; cvt.rn.f16x2.e2m1x2 %d3, %q3;\n"
        "    st.shared.v4.b32 [%r25], {%d0,%d1,%d2,%d3};\n"
        "    mov.b32 {%q0,%q1,%q2,%q3}, %w1;\n"
        "    cvt.rn.f16x2.e2m1x2 %d0, %q0; cvt.rn.f16x2.e2m1x2 %d1, %q1; cvt.rn.f16x2.e2m1x2 %d2, %q2; cvt.rn.f16x2.e2m1x2 %d3, %q3;\n"
        "    st.shared.v4.b32 [%r26], {%d0,%d1,%d2,%d3};\n"
        "    bar.sync 0;\n"
        "    @!%p5 bra.uni $Lskip_mma;\n");
    for (int blk = 0; blk < 2; ++blk) {
        unsigned x0 = (unsigned)(blk * 64), x1 = x0 + 32u, sb = (unsigned)(blk * 256);
        ops_sb_puts(&s,
            "    mov.f32 %t0,  0F00000000; mov.f32 %t1,  0F00000000; mov.f32 %t2,  0F00000000; mov.f32 %t3,  0F00000000;\n"
            "    mov.f32 %t4,  0F00000000; mov.f32 %t5,  0F00000000; mov.f32 %t6,  0F00000000; mov.f32 %t7,  0F00000000;\n"
            "    mov.f32 %t8,  0F00000000; mov.f32 %t9,  0F00000000; mov.f32 %t10, 0F00000000; mov.f32 %t11, 0F00000000;\n"
            "    mov.f32 %t12, 0F00000000; mov.f32 %t13, 0F00000000; mov.f32 %t14, 0F00000000; mov.f32 %t15, 0F00000000;\n");
        for (int ks = 0; ks < 2; ++ks) {
            unsigned xo = ks == 0 ? x0 : x1;
            if (xo == 0u) {
                ops_sb_puts(&s,
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%a0,%a1,%a2,%a3}, [%r31];\n"
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%b0,%b1,%b2,%b3}, [%r33];\n"
                    "    add.u32 %r47, %r33, 2048;\n"
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%b4,%b5,%b6,%b7}, [%r47];\n");
            } else {
                ops_sb_add(&s,
                    "    xor.b32 %%r29, %%r31, %u; xor.b32 %%r30, %%r33, %u; add.u32 %%r47, %%r30, 2048;\n"
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%%a0,%%a1,%%a2,%%a3}, [%%r29];\n"
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%%b0,%%b1,%%b2,%%b3}, [%%r30];\n"
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%%b4,%%b5,%%b6,%%b7}, [%%r47];\n", xo, xo);
            }
            ops_sb_puts(&s,
                "    mma.sync.aligned.m16n8k16.row.col.f32.f16.f16.f32 {%t0,%t1,%t2,%t3},     {%a0,%a1,%a2,%a3}, {%b0,%b1}, {%t0,%t1,%t2,%t3};\n"
                "    mma.sync.aligned.m16n8k16.row.col.f32.f16.f16.f32 {%t4,%t5,%t6,%t7},     {%a0,%a1,%a2,%a3}, {%b2,%b3}, {%t4,%t5,%t6,%t7};\n"
                "    mma.sync.aligned.m16n8k16.row.col.f32.f16.f16.f32 {%t8,%t9,%t10,%t11},   {%a0,%a1,%a2,%a3}, {%b4,%b5}, {%t8,%t9,%t10,%t11};\n"
                "    mma.sync.aligned.m16n8k16.row.col.f32.f16.f16.f32 {%t12,%t13,%t14,%t15}, {%a0,%a1,%a2,%a3}, {%b6,%b7}, {%t12,%t13,%t14,%t15};\n");
        }
        ops_sb_add(&s,
            "    ld.shared.f32 %%sc0, [%%r36+%u]; ld.shared.f32 %%sc1, [%%r36+%u];\n"
            "    ld.shared.f32 %%sc2, [%%r36+%u]; ld.shared.f32 %%sc3, [%%r36+%u];\n"
            "    ld.shared.f32 %%sc4, [%%r36+%u]; ld.shared.f32 %%sc5, [%%r36+%u];\n"
            "    ld.shared.f32 %%sc6, [%%r36+%u]; ld.shared.f32 %%sc7, [%%r36+%u];\n",
            sb, sb + 4u, sb + 32u, sb + 36u, sb + 64u, sb + 68u, sb + 96u, sb + 100u);
        ops_sb_puts(&s,
            "    fma.rn.f32 %f0,  %t0,  %sc0, %f0;  fma.rn.f32 %f1,  %t1,  %sc1, %f1;\n"
            "    fma.rn.f32 %f2,  %t2,  %sc0, %f2;  fma.rn.f32 %f3,  %t3,  %sc1, %f3;\n"
            "    fma.rn.f32 %f4,  %t4,  %sc2, %f4;  fma.rn.f32 %f5,  %t5,  %sc3, %f5;\n"
            "    fma.rn.f32 %f6,  %t6,  %sc2, %f6;  fma.rn.f32 %f7,  %t7,  %sc3, %f7;\n"
            "    fma.rn.f32 %f8,  %t8,  %sc4, %f8;  fma.rn.f32 %f9,  %t9,  %sc5, %f9;\n"
            "    fma.rn.f32 %f10, %t10, %sc4, %f10; fma.rn.f32 %f11, %t11, %sc5, %f11;\n"
            "    fma.rn.f32 %f12, %t12, %sc6, %f12; fma.rn.f32 %f13, %t13, %sc7, %f13;\n"
            "    fma.rn.f32 %f14, %t14, %sc6, %f14; fma.rn.f32 %f15, %t15, %sc7, %f15;\n");
    }
    ops_sb_puts(&s,
        "$Lskip_mma:\n"
        "    bar.sync 0;\n"
        "    add.u32 %r38, %r38, 1; setp.lt.u32 %p0, %r38, %r40; @%p0 bra $Lk_loop;\n"
        "    @!%p5 bra.uni $Lskip_ep;\n"
        "    shr.u32 %r28, %r7, 2; add.u32 %r28, %r28, %r46; add.u32 %r28, %r37, %r28;\n"
        "    add.u32 %r29, %r28, 8;\n"
        "    add.u32 %r30, %r8, %r34;\n"
        "    setp.lt.u32 %p3, %r28, %r4; @!%p3 bra $Lsr0;\n"
        "    mul.wide.u32 %rd7, %r28, %r0; cvt.u64.u32 %rd8, %r30; add.u64 %rd7, %rd7, %rd8;\n"
        "    shl.b64 %rd7, %rd7, 2; add.u64 %rd7, %rd4, %rd7;\n"
        "    st.global.v2.f32 [%rd7],    {%f0,%f1};\n"
        "    st.global.v2.f32 [%rd7+32], {%f4,%f5};\n"
        "    st.global.v2.f32 [%rd7+64], {%f8,%f9};\n"
        "    st.global.v2.f32 [%rd7+96], {%f12,%f13};\n"
        "$Lsr0:\n"
        "    setp.lt.u32 %p4, %r29, %r4; @!%p4 bra $Lskip_ep;\n"
        "    mul.wide.u32 %rd7, %r29, %r0; cvt.u64.u32 %rd8, %r30; add.u64 %rd7, %rd7, %rd8;\n"
        "    shl.b64 %rd7, %rd7, 2; add.u64 %rd7, %rd4, %rd7;\n"
        "    st.global.v2.f32 [%rd7],    {%f2,%f3};\n"
        "    st.global.v2.f32 [%rd7+32], {%f6,%f7};\n"
        "    st.global.v2.f32 [%rd7+64], {%f10,%f11};\n"
        "    st.global.v2.f32 [%rd7+96], {%f14,%f15};\n"
        "$Lskip_ep:\n"
        "    add.u32 %r37, %r37, 64; bra $Lm_loop;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

/* ---- Native Blackwell FP8 E4M3 Small-M (M=1..16) Decode GEMV/GEMM ----
 * Block: 128 threads (4 warps), Grid: (ceil(N/4), 1, 1) -> 1 warp per output col n.
 * Each lane loads 16 FP8 bytes via 128-bit ld.global.cs.v4.b32 (512 bytes/warp/iter),
 * decodes using native Blackwell cvt.rn.f16x2.e4m3x2 -> F32 FMA, reading B[n] ONCE
 * across up to 8 query tokens (with dedicated branchless M=1, M=4, M=5, M=8 paths!). */
static void emit_fp8_decode16(struct ops_sb *s, const char *w_pfx, int base_w,
                              const char *f_pfx, int base_f) {
    for (int i = 0; i < 4; ++i) {
        ops_sb_add(s,
            "    mov.b32 {%%h0,%%h1}, %%%s%d;\n"
            "    cvt.rn.f16x2.e4m3x2 %%d0, %%h0; cvt.rn.f16x2.e4m3x2 %%d1, %%h1;\n"
            "    mov.b32 {%%h2,%%h3}, %%d0; cvt.f32.f16 %%%s%d, %%h2; cvt.f32.f16 %%%s%d, %%h3;\n"
            "    mov.b32 {%%h4,%%h5}, %%d1; cvt.f32.f16 %%%s%d, %%h4; cvt.f32.f16 %%%s%d, %%h5;\n",
            w_pfx, base_w + i,
            f_pfx, base_f + i * 4, f_pfx, base_f + i * 4 + 1,
            f_pfx, base_f + i * 4 + 2, f_pfx, base_f + i * 4 + 3);
    }
}

static void emit_fp8_dot16_from_wa(struct ops_sb *s, int m_acc) {
    for (int i = 0; i < 4; ++i) {
        int b = i * 4;
        ops_sb_add(s,
            "    mov.b32 {%%h0,%%h1}, %%wa%d;\n"
            "    cvt.rn.f16x2.e4m3x2 %%d0, %%h0; cvt.rn.f16x2.e4m3x2 %%d1, %%h1;\n"
            "    mov.b32 {%%h2,%%h3}, %%d0; cvt.f32.f16 %%f2, %%h2; cvt.f32.f16 %%f3, %%h3;\n"
            "    fma.rn.f32 %%acc%d, %%f2, %%fb%d, %%acc%d; fma.rn.f32 %%acc%d, %%f3, %%fb%d, %%acc%d;\n"
            "    mov.b32 {%%h4,%%h5}, %%d1; cvt.f32.f16 %%f4, %%h4; cvt.f32.f16 %%f5, %%h5;\n"
            "    fma.rn.f32 %%acc%d, %%f4, %%fb%d, %%acc%d; fma.rn.f32 %%acc%d, %%f5, %%fb%d, %%acc%d;\n",
            i,
            m_acc, b, m_acc, m_acc, b + 1, m_acc,
            m_acc, b + 2, m_acc, m_acc, b + 3, m_acc);
    }
}

static char *gen_nv_fast_fp8_small_m(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_nv_fast_fp8_small_m", 64u, 128u);
    ops_sb_puts(&s,
        "    .reg .pred %p<10>, %p_rt0;\n"
        "    .reg .b16  %h<6>;\n"
        "    .reg .b32  %wb<8>, %wa<4>, %d<4>;\n"
        "    .reg .u32  %r<28>, %r_rt<3>;\n"
        "    .reg .u64  %rd<20>;\n"
        "    .reg .f32  %f<8>, %fb<16>, %acc<8>, %f_rt0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* a_va */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* b_va (N x K) */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* c_va */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* bias_va */
        "    ld.param.u32 %r0,  [ka+32];\n"  /* M (1..16) */
        "    ld.param.u32 %r1,  [ka+36];\n"  /* N */
        "    ld.param.u32 %r2,  [ka+40];\n"  /* K (multiple of 16) */
        "    ld.param.f32 %f0,  [ka+44];\n"  /* scale_ab */
        "    ld.param.u32 %r3,  [ka+48];\n"  /* flags */
        "    mov.u32 %r4, %tid.x;\n"
        "    shr.u32 %r5, %r4, 5;\n"         /* warp 0..3 */
        "    and.b32 %r6, %r4, 31;\n"        /* lane 0..31 */
        "    mov.u32 %r7, %ctaid.x; shl.b32 %r7, %r7, 2; add.u32 %r7, %r7, %r5;\n"
        "    setp.ge.u32 %p0, %r7, %r1; @%p0 bra $Ldone;\n"
        "    and.b32 %r8, %r3, 4; setp.ne.u32 %p2, %r8, 0;\n" /* out_bf16 */
        "    cvt.u64.u32 %rd4, %r2;\n"                        /* row_bytes = K */
        "    mad.wide.u32 %rd5, %r7, %r2, %rd1;\n"            /* b_row = b_va + n * K */
        "    setp.eq.u32 %p1, %r0, 1; @!%p1 bra $Lmulti_m;\n"
        "    /* ---- Fast M=1 FP8 GEMV (128-bit v4.b32, 2x unrolled = 1 KiB/warp/iter) ---- */\n"
        "    mov.f32 %acc0, 0F00000000; mov.f32 %acc1, 0F00000000;\n"
        "    shl.b32 %r10, %r6, 4;\n"                         /* k = lane * 16 */
        "    cvt.u64.u32 %rd6, %r10;\n"
        "    add.u64 %rd7, %rd0, %rd6;\n"                     /* a_ptr */
        "    add.u64 %rd8, %rd5, %rd6;\n"                     /* b_ptr */
        "    add.u32 %r11, %r10, 512;\n"
        "$Lm1_u2:\n"
        "    setp.ge.u32 %p0, %r11, %r2; @%p0 bra $Lm1_tail;\n"
        "    ld.global.nc.v4.b32 {%wa0,%wa1,%wa2,%wa3}, [%rd7];\n"
        "    ld.global.cs.v4.b32 {%wb0,%wb1,%wb2,%wb3}, [%rd8];\n"
        "    ld.global.nc.v4.b32 {%wb4,%wb5,%wb6,%wb7}, [%rd7+512];\n");
    for (int i = 0; i < 4; ++i) {
        ops_sb_add(&s,
            "    mov.b32 {%%h0,%%h1}, %%wa%d; cvt.rn.f16x2.e4m3x2 %%d0, %%h0; cvt.rn.f16x2.e4m3x2 %%d1, %%h1;\n"
            "    mov.b32 {%%h0,%%h1}, %%wb%d; cvt.rn.f16x2.e4m3x2 %%d2, %%h0; cvt.rn.f16x2.e4m3x2 %%d3, %%h1;\n"
            "    mov.b32 {%%h0,%%h1}, %%d0; mov.b32 {%%h2,%%h3}, %%d2;\n"
            "    cvt.f32.f16 %%f2, %%h0; cvt.f32.f16 %%f3, %%h2; fma.rn.f32 %%acc0, %%f2, %%f3, %%acc0;\n"
            "    cvt.f32.f16 %%f4, %%h1; cvt.f32.f16 %%f5, %%h3; fma.rn.f32 %%acc1, %%f4, %%f5, %%acc1;\n"
            "    mov.b32 {%%h0,%%h1}, %%d1; mov.b32 {%%h2,%%h3}, %%d3;\n"
            "    cvt.f32.f16 %%f2, %%h0; cvt.f32.f16 %%f3, %%h2; fma.rn.f32 %%acc0, %%f2, %%f3, %%acc0;\n"
            "    cvt.f32.f16 %%f4, %%h1; cvt.f32.f16 %%f5, %%h3; fma.rn.f32 %%acc1, %%f4, %%f5, %%acc1;\n",
            i, i);
    }
    ops_sb_puts(&s,
        "    ld.global.cs.v4.b32 {%wb0,%wb1,%wb2,%wb3}, [%rd8+512];\n");
    for (int i = 0; i < 4; ++i) {
        ops_sb_add(&s,
            "    mov.b32 {%%h0,%%h1}, %%wb%d; cvt.rn.f16x2.e4m3x2 %%d0, %%h0; cvt.rn.f16x2.e4m3x2 %%d1, %%h1;\n"
            "    mov.b32 {%%h0,%%h1}, %%wb%d; cvt.rn.f16x2.e4m3x2 %%d2, %%h0; cvt.rn.f16x2.e4m3x2 %%d3, %%h1;\n"
            "    mov.b32 {%%h0,%%h1}, %%d0; mov.b32 {%%h2,%%h3}, %%d2;\n"
            "    cvt.f32.f16 %%f2, %%h0; cvt.f32.f16 %%f3, %%h2; fma.rn.f32 %%acc0, %%f2, %%f3, %%acc0;\n"
            "    cvt.f32.f16 %%f4, %%h1; cvt.f32.f16 %%f5, %%h3; fma.rn.f32 %%acc1, %%f4, %%f5, %%acc1;\n"
            "    mov.b32 {%%h0,%%h1}, %%d1; mov.b32 {%%h2,%%h3}, %%d3;\n"
            "    cvt.f32.f16 %%f2, %%h0; cvt.f32.f16 %%f3, %%h2; fma.rn.f32 %%acc0, %%f2, %%f3, %%acc0;\n"
            "    cvt.f32.f16 %%f4, %%h1; cvt.f32.f16 %%f5, %%h3; fma.rn.f32 %%acc1, %%f4, %%f5, %%acc1;\n",
            i + 4, i);
    }
    ops_sb_puts(&s,
        "    add.u64 %rd7, %rd7, 1024; add.u64 %rd8, %rd8, 1024;\n"
        "    add.u32 %r10, %r10, 1024; add.u32 %r11, %r11, 1024; bra $Lm1_u2;\n"
        "$Lm1_tail:\n"
        "    setp.ge.u32 %p0, %r10, %r2; @%p0 bra $Lm1_red;\n"
        "    ld.global.nc.v4.b32 {%wa0,%wa1,%wa2,%wa3}, [%rd7];\n"
        "    ld.global.cs.v4.b32 {%wb0,%wb1,%wb2,%wb3}, [%rd8];\n");
    for (int i = 0; i < 4; ++i) {
        ops_sb_add(&s,
            "    mov.b32 {%%h0,%%h1}, %%wa%d; cvt.rn.f16x2.e4m3x2 %%d0, %%h0; cvt.rn.f16x2.e4m3x2 %%d1, %%h1;\n"
            "    mov.b32 {%%h0,%%h1}, %%wb%d; cvt.rn.f16x2.e4m3x2 %%d2, %%h0; cvt.rn.f16x2.e4m3x2 %%d3, %%h1;\n"
            "    mov.b32 {%%h0,%%h1}, %%d0; mov.b32 {%%h2,%%h3}, %%d2;\n"
            "    cvt.f32.f16 %%f2, %%h0; cvt.f32.f16 %%f3, %%h2; fma.rn.f32 %%acc0, %%f2, %%f3, %%acc0;\n"
            "    cvt.f32.f16 %%f4, %%h1; cvt.f32.f16 %%f5, %%h3; fma.rn.f32 %%acc1, %%f4, %%f5, %%acc1;\n"
            "    mov.b32 {%%h0,%%h1}, %%d1; mov.b32 {%%h2,%%h3}, %%d3;\n"
            "    cvt.f32.f16 %%f2, %%h0; cvt.f32.f16 %%f3, %%h2; fma.rn.f32 %%acc0, %%f2, %%f3, %%acc0;\n"
            "    cvt.f32.f16 %%f4, %%h1; cvt.f32.f16 %%f5, %%h3; fma.rn.f32 %%acc1, %%f4, %%f5, %%acc1;\n",
            i, i);
    }
    ops_sb_puts(&s,
        "    add.u64 %rd7, %rd7, 512; add.u64 %rd8, %rd8, 512; add.u32 %r10, %r10, 512; bra $Lm1_tail;\n"
        "$Lm1_red:\n"
        "    add.f32 %acc0, %acc0, %acc1;\n"
        "    mov.b32 %r12, %acc0; shfl.sync.bfly.b32 %r13, %r12, 16, 0x1f, 0xffffffff; mov.b32 %f2, %r13; add.f32 %acc0, %acc0, %f2;\n"
        "    mov.b32 %r12, %acc0; shfl.sync.bfly.b32 %r13, %r12, 8,  0x1f, 0xffffffff; mov.b32 %f2, %r13; add.f32 %acc0, %acc0, %f2;\n"
        "    mov.b32 %r12, %acc0; shfl.sync.bfly.b32 %r13, %r12, 4,  0x1f, 0xffffffff; mov.b32 %f2, %r13; add.f32 %acc0, %acc0, %f2;\n"
        "    mov.b32 %r12, %acc0; shfl.sync.bfly.b32 %r13, %r12, 2,  0x1f, 0xffffffff; mov.b32 %f2, %r13; add.f32 %acc0, %acc0, %f2;\n"
        "    mov.b32 %r12, %acc0; shfl.sync.bfly.b32 %r13, %r12, 1,  0x1f, 0xffffffff; mov.b32 %f2, %r13; add.f32 %acc0, %acc0, %f2;\n"
        "    setp.ne.u32 %p0, %r6, 0; @%p0 bra $Ldone;\n"
        "    mul.f32 %acc0, %acc0, %f0;\n"
        "    and.b32 %r15, %r3, 64; setp.eq.u32 %p4, %r15, 0; @%p4 bra $Lm1_nbi;\n"
        "    mad.wide.u32 %rd9, %r7, 4, %rd3; ld.global.f32 %f3, [%rd9]; add.f32 %acc0, %acc0, %f3;\n"
        "$Lm1_nbi:\n"
        "    shr.u32 %r16, %r3, 4; and.b32 %r16, %r16, 3;\n");
    ops_nv_emit_epilogue(&s, "%acc0", "%r16", "fp8sm1");
    ops_sb_puts(&s,
        "    @%p2 bra $Lm1_sbf;\n"
        "    mad.wide.u32 %rd9, %r7, 4, %rd2; st.global.f32 [%rd9], %acc0; ret;\n"
        "$Lm1_sbf:\n"
        "    cvt.rn.bf16.f32 %h0, %acc0; mad.wide.u32 %rd9, %r7, 2, %rd2; st.global.u16 [%rd9], %h0; ret;\n"
        "    /* ---- Multi-M (M = 2..16): 1 pass over weight row B[n] per 8 tokens! ---- */\n"
        "$Lmulti_m:\n"
        "    mov.u32 %r20, 0;\n"
        "$Lm0_loop:\n"
        "    setp.ge.u32 %p0, %r20, %r0; @%p0 bra $Ldone;\n"
        "    sub.u32 %r21, %r0, %r20; min.u32 %r21, %r21, 8;\n"
        "    mov.f32 %acc0, 0F00000000; mov.f32 %acc1, 0F00000000; mov.f32 %acc2, 0F00000000; mov.f32 %acc3, 0F00000000;\n"
        "    mov.f32 %acc4, 0F00000000; mov.f32 %acc5, 0F00000000; mov.f32 %acc6, 0F00000000; mov.f32 %acc7, 0F00000000;\n"
        "    shl.b32 %r10, %r6, 4; cvt.u64.u32 %rd6, %r10;\n"
        "    add.u64 %rd8, %rd5, %rd6;\n"
        "    mad.wide.u32 %rd7, %r20, %r2, %rd0; add.u64 %rd7, %rd7, %rd6;\n"
        "    add.u64 %rd11, %rd7,  %rd4; add.u64 %rd12, %rd11, %rd4;\n"
        "    add.u64 %rd13, %rd12, %rd4; add.u64 %rd14, %rd13, %rd4;\n"
        "    add.u64 %rd15, %rd14, %rd4; add.u64 %rd16, %rd15, %rd4;\n"
        "    add.u64 %rd17, %rd16, %rd4;\n"
        "    setp.eq.u32 %p6, %r21, 8; @%p6 bra $Lmm8_k;\n"
        "    setp.eq.u32 %p6, %r21, 4; @%p6 bra $Lmm4_k;\n"
        "    setp.eq.u32 %p6, %r21, 5; @%p6 bra $Lmm5_k;\n"
        "    bra $Lmm_k;\n");
    static const int fp8_a_rd[8] = { 7, 11, 12, 13, 14, 15, 16, 17 };
    static const int fp8_spec_m[3] = { 8, 4, 5 };
    for (int si = 0; si < 3; ++si) {
        int mk = fp8_spec_m[si];
        ops_sb_add(&s,
            "$Lmm%d_k:\n"
            "    setp.ge.u32 %%p0, %%r10, %%r2; @%%p0 bra $Lmm_red;\n"
            "    ld.global.cs.v4.b32 {%%wb0,%%wb1,%%wb2,%%wb3}, [%%rd8];\n", mk);
        emit_fp8_decode16(&s, "wb", 0, "fb", 0);
        for (int m = 0; m < mk; ++m) {
            ops_sb_add(&s, "    ld.global.nc.v4.b32 {%%wa0,%%wa1,%%wa2,%%wa3}, [%%rd%d];\n", fp8_a_rd[m]);
            emit_fp8_dot16_from_wa(&s, m);
            ops_sb_add(&s, "    add.u64 %%rd%d, %%rd%d, 512;\n", fp8_a_rd[m], fp8_a_rd[m]);
        }
        ops_sb_add(&s,
            "    add.u64 %%rd8, %%rd8, 512; add.u32 %%r10, %%r10, 512; bra $Lmm%d_k;\n", mk);
    }
    ops_sb_puts(&s,
        "$Lmm_k:\n"
        "    setp.ge.u32 %p0, %r10, %r2; @%p0 bra $Lmm_red;\n"
        "    ld.global.cs.v4.b32 {%wb0,%wb1,%wb2,%wb3}, [%rd8];\n");
    emit_fp8_decode16(&s, "wb", 0, "fb", 0);
    ops_sb_puts(&s, "    mov.u64 %rd10, %rd7;\n");
    for (int m = 0; m < 8; ++m) {
        ops_sb_add(&s,
            "    setp.le.u32 %%p5, %%r21, %d; @%%p5 bra $Lmm_kd;\n"
            "    ld.global.nc.v4.b32 {%%wa0,%%wa1,%%wa2,%%wa3}, [%%rd10];\n", m);
        emit_fp8_dot16_from_wa(&s, m);
        ops_sb_puts(&s, "    add.u64 %rd10, %rd10, %rd4;\n");
    }
    ops_sb_puts(&s,
        "$Lmm_kd:\n"
        "    add.u64 %rd7, %rd7, 512; add.u64 %rd8, %rd8, 512; add.u32 %r10, %r10, 512; bra $Lmm_k;\n"
        "$Lmm_red:\n");
    for (int m = 0; m < 8; ++m) {
        ops_sb_add(&s,
            "    setp.le.u32 %%p5, %%r21, %d; @%%p5 bra $Lmm_next;\n"
            "    mov.b32 %%r12, %%acc%d; shfl.sync.bfly.b32 %%r13, %%r12, 16, 0x1f, 0xffffffff; mov.b32 %%f2, %%r13; add.f32 %%acc%d, %%acc%d, %%f2;\n"
            "    mov.b32 %%r12, %%acc%d; shfl.sync.bfly.b32 %%r13, %%r12, 8,  0x1f, 0xffffffff; mov.b32 %%f2, %%r13; add.f32 %%acc%d, %%acc%d, %%f2;\n"
            "    mov.b32 %%r12, %%acc%d; shfl.sync.bfly.b32 %%r13, %%r12, 4,  0x1f, 0xffffffff; mov.b32 %%f2, %%r13; add.f32 %%acc%d, %%acc%d, %%f2;\n"
            "    mov.b32 %%r12, %%acc%d; shfl.sync.bfly.b32 %%r13, %%r12, 2,  0x1f, 0xffffffff; mov.b32 %%f2, %%r13; add.f32 %%acc%d, %%acc%d, %%f2;\n"
            "    mov.b32 %%r12, %%acc%d; shfl.sync.bfly.b32 %%r13, %%r12, 1,  0x1f, 0xffffffff; mov.b32 %%f2, %%r13; add.f32 %%acc%d, %%acc%d, %%f2;\n"
            "    setp.ne.u32 %%p6, %%r6, 0; @%%p6 bra $Lmm_st_%d;\n"
            "    mul.f32 %%acc%d, %%acc%d, %%f0;\n"
            "    add.u32 %%r22, %%r20, %d; mad.lo.u32 %%r23, %%r22, %%r1, %%r7;\n"
            "    and.b32 %%r15, %%r3, 64; setp.eq.u32 %%p4, %%r15, 0; @%%p4 bra $Lmm_nbi_%d;\n"
            "    mad.wide.u32 %%rd9, %%r7, 4, %%rd3; ld.global.f32 %%f3, [%%rd9]; add.f32 %%acc%d, %%acc%d, %%f3;\n"
            "$Lmm_nbi_%d:\n"
            "    shr.u32 %%r16, %%r3, 4; and.b32 %%r16, %%r16, 3;\n",
            m,
            m, m, m, m, m, m, m, m, m, m, m, m, m, m, m,
            m, m, m, m, m, m, m, m);
        char fn[16], ln[24];
        snprintf(fn, sizeof(fn), "%%acc%d", m);
        snprintf(ln, sizeof(ln), "fp8smm_%d", m);
        ops_nv_emit_epilogue(&s, fn, "%r16", ln);
        ops_sb_add(&s,
            "    @%%p2 bra $Lmm_sbf_%d;\n"
            "    mad.wide.u32 %%rd9, %%r23, 4, %%rd2; st.global.f32 [%%rd9], %%acc%d; bra $Lmm_st_%d;\n"
            "$Lmm_sbf_%d:\n"
            "    cvt.rn.bf16.f32 %%h0, %%acc%d; mad.wide.u32 %%rd9, %%r23, 2, %%rd2; st.global.u16 [%%rd9], %%h0;\n"
            "$Lmm_st_%d:\n",
            m, m, m, m, m, m);
    }
    ops_sb_puts(&s,
        "$Lmm_next:\n"
        "    add.u32 %r20, %r20, 8; bra $Lm0_loop;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

/* ---- Batched Multi-Token Speculative Decode GQA FlashDecoding (D=128, M=1..8) ----
 * S1: Grid = (split_k, Hq, 1), Block = 256 threads (8 warps).
 * Loads K/V from memory ONCE per KV token and updates online softmax state for
 * ALL M query tokens (M <= 8) in registers! Bulk KV positions (pos <= S - M) run
 * completely unmasked and 2x unrolled; only the final <= 7 positions apply causal mask.
 * S2: Grid = (Hq, M, 1), Block = 32 threads (1 warp), single-pass warp-parallel plse. */
static void emit_batch_gqa_step(struct ops_sb *s, int mk, int k_off, int v_off) {
    for (int m = 0; m < mk; ++m) {
        ops_sb_add(s,
            "    mul.f32 %%sc%d, %%q%d, %%k%d; fma.rn.f32 %%sc%d, %%q%d, %%k%d, %%sc%d;\n"
            "    fma.rn.f32 %%sc%d, %%q%d, %%k%d, %%sc%d; fma.rn.f32 %%sc%d, %%q%d, %%k%d, %%sc%d;\n",
            m, m * 4, k_off, m, m * 4 + 1, k_off + 1, m,
            m, m * 4 + 2, k_off + 2, m, m, m * 4 + 3, k_off + 3, m);
    }
    for (int sh = 16; sh >= 1; sh >>= 1) {
        for (int m = 0; m < mk; ++m) {
            ops_sb_add(s,
                "    mov.b32 %%r22, %%sc%d; shfl.sync.bfly.b32 %%r23, %%r22, %d, 0x1f, 0xffffffff; mov.b32 %%f6, %%r23; add.f32 %%sc%d, %%sc%d, %%f6;\n",
                m, sh, m, m);
        }
    }
    for (int m = 0; m < mk; ++m) {
        int o0 = m * 4;
        ops_sb_add(s,
            "    max.f32 %%f7, %%m%d, %%sc%d; sub.f32 %%f8, %%m%d, %%f7; ex2.approx.ftz.f32 %%f8, %%f8;\n"
            "    sub.f32 %%f9, %%sc%d, %%f7; ex2.approx.ftz.f32 %%f9, %%f9;\n"
            "    fma.rn.f32 %%l%d, %%l%d, %%f8, %%f9; mov.f32 %%m%d, %%f7;\n"
            "    mul.f32 %%o%d, %%o%d, %%f8; fma.rn.f32 %%o%d, %%f9, %%v%d, %%o%d;\n"
            "    mul.f32 %%o%d, %%o%d, %%f8; fma.rn.f32 %%o%d, %%f9, %%v%d, %%o%d;\n"
            "    mul.f32 %%o%d, %%o%d, %%f8; fma.rn.f32 %%o%d, %%f9, %%v%d, %%o%d;\n"
            "    mul.f32 %%o%d, %%o%d, %%f8; fma.rn.f32 %%o%d, %%f9, %%v%d, %%o%d;\n",
            m, m, m, m, m, m, m,
            o0, o0, o0, v_off, o0, o0 + 1, o0 + 1, o0 + 1, v_off + 1, o0 + 1,
            o0 + 2, o0 + 2, o0 + 2, v_off + 2, o0 + 2, o0 + 3, o0 + 3, o0 + 3, v_off + 3, o0 + 3);
    }
}

static char *gen_nv_fast_decode_gqa_batch(int is_s2) {
    struct ops_sb s = {0};
    if (!is_s2) {
        ops_nv_ptx_header(&s, "ops_nv_dec_gqa_batch_s1", 80u, 256u);
        ops_sb_puts(&s,
            "    .shared .align 16 .b8 sh_o[32768];\n"
            "    .shared .align 16 .b8 sh_m[256];\n"
            "    .shared .align 16 .b8 sh_l[256];\n"
            "    .reg .pred %p<8>;\n"
            "    .reg .u32  %r<32>;\n"
            "    .reg .u64  %rd<16>;\n"
            "    .reg .f32  %q<32>, %o<32>, %m<8>, %l<8>, %k<8>, %v<8>, %sc<8>, %f<12>;\n"
            "    ld.param.u64 %rd0, [ka+0];\n"   /* q_va */
            "    ld.param.u64 %rd1, [ka+8];\n"   /* k_va */
            "    ld.param.u64 %rd2, [ka+16];\n"  /* v_va */
            "    ld.param.u64 %rd3, [ka+24];\n"  /* po_va */
            "    ld.param.u64 %rd4, [ka+32];\n"  /* plse_va */
            "    ld.param.u32 %r0,  [ka+48];\n"  /* num_q (M: 1..8) */
            "    ld.param.u32 %r1,  [ka+52];\n"  /* heads_q */
            "    ld.param.u32 %r2,  [ka+56];\n"  /* heads_kv */
            "    ld.param.u32 %r3,  [ka+60];\n"  /* seq_len */
            "    ld.param.u32 %r4,  [ka+68];\n"  /* split_k */
            "    ld.param.u32 %r5,  [ka+72];\n"  /* causal */
            "    ld.param.f32 %f0,  [ka+76];\n"  /* sm_scale */
            "    mul.f32 %f1, %f0, 0F3fb8aa3b;\n"
            "    mov.u32 %r6, %ctaid.x;\n"       /* sk */
            "    mov.u32 %r7, %ctaid.y;\n"       /* hq */
            "    mov.u32 %r8, %tid.x; shr.u32 %r9, %r8, 5; and.b32 %r10, %r8, 31;\n"
            "    div.u32 %r11, %r1, %r2; div.u32 %r11, %r7, %r11;\n" /* hkv */
            "    add.u32 %r12, %r3, %r4; sub.u32 %r12, %r12, 1; div.u32 %r12, %r12, %r4;\n" /* chunk */
            "    mul.lo.u32 %r13, %r6, %r12; add.u32 %r14, %r13, %r12; min.u32 %r14, %r14, %r3;\n" /* k0, k1 */
            "    sub.u32 %r15, %r3, %r0;\n"      /* causal_base = S - M */
            "    setp.ne.u32 %p1, %r5, 0;\n"     /* is_causal */
            "    mov.u32 %r16, %r14;\n"          /* safe_end */
            "    @%p1 add.u32 %r17, %r15, 1; @%p1 min.u32 %r16, %r14, %r17;\n"
            "    shl.b32 %r18, %r10, 4; cvt.u64.u32 %rd5, %r18;\n" /* lane * 16 */
            "    cvt.u64.u32 %rd6, %r1; shl.b64 %rd6, %rd6, 9;\n"  /* Hq * 512 */
            "    cvt.u64.u32 %rd7, %r7; shl.b64 %rd7, %rd7, 9; add.u64 %rd7, %rd7, %rd5; add.u64 %rd7, %rd0, %rd7;\n");
        for (int m = 0; m < 8; ++m) {
            ops_sb_add(&s,
                "    mov.f32 %%q%d, 0F00000000; mov.f32 %%q%d, 0F00000000; mov.f32 %%q%d, 0F00000000; mov.f32 %%q%d, 0F00000000;\n"
                "    mov.f32 %%o%d, 0F00000000; mov.f32 %%o%d, 0F00000000; mov.f32 %%o%d, 0F00000000; mov.f32 %%o%d, 0F00000000;\n"
                "    mov.f32 %%m%d, 0Ff149f2ca; mov.f32 %%l%d, 0F00000000;\n"
                "    setp.gt.u32 %%p2, %%r0, %d; @!%%p2 bra.uni $Lsq_%d;\n"
                "    ld.global.nc.v4.f32 {%%q%d,%%q%d,%%q%d,%%q%d}, [%%rd7];\n"
                "    mul.f32 %%q%d, %%q%d, %%f1; mul.f32 %%q%d, %%q%d, %%f1;\n"
                "    mul.f32 %%q%d, %%q%d, %%f1; mul.f32 %%q%d, %%q%d, %%f1;\n"
                "    add.u64 %%rd7, %%rd7, %%rd6;\n"
                "$Lsq_%d:\n",
                m * 4, m * 4 + 1, m * 4 + 2, m * 4 + 3,
                m * 4, m * 4 + 1, m * 4 + 2, m * 4 + 3,
                m, m, m, m,
                m * 4, m * 4 + 1, m * 4 + 2, m * 4 + 3,
                m * 4, m * 4, m * 4 + 1, m * 4 + 1, m * 4 + 2, m * 4 + 2, m * 4 + 3, m * 4 + 3,
                m);
        }
        ops_sb_puts(&s,
            "    add.u32 %r19, %r13, %r9;\n" /* pos = k0 + warp */
            "    mad.lo.u32 %r20, %r11, %r3, %r19;\n"
            "    cvt.u64.u32 %rd8, %r20; shl.b64 %rd8, %rd8, 9; add.u64 %rd8, %rd8, %rd5;\n"
            "    add.u64 %rd9,  %rd1, %rd8;\n" /* k_ptr */
            "    add.u64 %rd10, %rd2, %rd8;\n" /* v_ptr */
            "    add.u32 %r21, %r19, 8;\n"
            "    setp.eq.u32 %p2, %r0, 8; @%p2 bra.uni $Lbulk_8;\n"
            "    setp.eq.u32 %p2, %r0, 4; @%p2 bra.uni $Lbulk_4;\n"
            "    setp.eq.u32 %p2, %r0, 5; @%p2 bra.uni $Lbulk_5;\n"
            "    bra.uni $Lkv_tail;\n");
        static const int gqa_spec_m[3] = { 8, 4, 5 };
        for (int si = 0; si < 3; ++si) {
            int mk = gqa_spec_m[si];
            ops_sb_add(&s,
                "$Lbulk_%d:\n"
                "    setp.ge.u32 %%p0, %%r21, %%r16; @%%p0 bra $Lkv_tail;\n"
                "    ld.global.nc.v4.f32 {%%k0,%%k1,%%k2,%%k3}, [%%rd9+0];\n"
                "    ld.global.nc.v4.f32 {%%k4,%%k5,%%k6,%%k7}, [%%rd9+4096];\n"
                "    ld.global.nc.v4.f32 {%%v0,%%v1,%%v2,%%v3}, [%%rd10+0];\n"
                "    ld.global.nc.v4.f32 {%%v4,%%v5,%%v6,%%v7}, [%%rd10+4096];\n", mk);
            emit_batch_gqa_step(&s, mk, 0, 0);
            emit_batch_gqa_step(&s, mk, 4, 4);
            ops_sb_add(&s,
                "    add.u64 %%rd9, %%rd9, 8192; add.u64 %%rd10, %%rd10, 8192;\n"
                "    add.u32 %%r19, %%r19, 16; add.u32 %%r21, %%r21, 16; bra $Lbulk_%d;\n", mk);
        }
        ops_sb_puts(&s,
            "$Lkv_tail:\n"
            "    setp.ge.u32 %p0, %r19, %r14; @%p0 bra $Lkv_done;\n"
            "    ld.global.nc.v4.f32 {%k0,%k1,%k2,%k3}, [%rd9];\n"
            "    ld.global.nc.v4.f32 {%v0,%v1,%v2,%v3}, [%rd10];\n");
        for (int m = 0; m < 8; ++m) {
            int o0 = m * 4;
            ops_sb_add(&s,
                "    setp.le.u32 %%p3, %%r0, %d; @%%p3 bra $Lt_next;\n"
                "    add.u32 %%r22, %%r15, %d; setp.gt.u32 %%p4, %%r19, %%r22; and.pred %%p4, %%p4, %%p1;\n"
                "    @%%p4 bra $Lt_m_%d;\n"
                "    mul.f32 %%sc0, %%q%d, %%k0; fma.rn.f32 %%sc0, %%q%d, %%k1, %%sc0;\n"
                "    fma.rn.f32 %%sc0, %%q%d, %%k2, %%sc0; fma.rn.f32 %%sc0, %%q%d, %%k3, %%sc0;\n"
                "    mov.b32 %%r22, %%sc0; shfl.sync.bfly.b32 %%r23, %%r22, 16, 0x1f, 0xffffffff; mov.b32 %%f6, %%r23; add.f32 %%sc0, %%sc0, %%f6;\n"
                "    mov.b32 %%r22, %%sc0; shfl.sync.bfly.b32 %%r23, %%r22, 8,  0x1f, 0xffffffff; mov.b32 %%f6, %%r23; add.f32 %%sc0, %%sc0, %%f6;\n"
                "    mov.b32 %%r22, %%sc0; shfl.sync.bfly.b32 %%r23, %%r22, 4,  0x1f, 0xffffffff; mov.b32 %%f6, %%r23; add.f32 %%sc0, %%sc0, %%f6;\n"
                "    mov.b32 %%r22, %%sc0; shfl.sync.bfly.b32 %%r23, %%r22, 2,  0x1f, 0xffffffff; mov.b32 %%f6, %%r23; add.f32 %%sc0, %%sc0, %%f6;\n"
                "    mov.b32 %%r22, %%sc0; shfl.sync.bfly.b32 %%r23, %%r22, 1,  0x1f, 0xffffffff; mov.b32 %%f6, %%r23; add.f32 %%sc0, %%sc0, %%f6;\n"
                "    max.f32 %%f7, %%m%d, %%sc0; sub.f32 %%f8, %%m%d, %%f7; ex2.approx.ftz.f32 %%f8, %%f8;\n"
                "    sub.f32 %%f9, %%sc0, %%f7; ex2.approx.ftz.f32 %%f9, %%f9;\n"
                "    fma.rn.f32 %%l%d, %%l%d, %%f8, %%f9; mov.f32 %%m%d, %%f7;\n"
                "    mul.f32 %%o%d, %%o%d, %%f8; fma.rn.f32 %%o%d, %%f9, %%v0, %%o%d;\n"
                "    mul.f32 %%o%d, %%o%d, %%f8; fma.rn.f32 %%o%d, %%f9, %%v1, %%o%d;\n"
                "    mul.f32 %%o%d, %%o%d, %%f8; fma.rn.f32 %%o%d, %%f9, %%v2, %%o%d;\n"
                "    mul.f32 %%o%d, %%o%d, %%f8; fma.rn.f32 %%o%d, %%f9, %%v3, %%o%d;\n"
                "$Lt_m_%d:\n",
                m, m, m, o0, o0 + 1, o0 + 2, o0 + 3,
                m, m, m, m, m,
                o0, o0, o0, o0, o0 + 1, o0 + 1, o0 + 1, o0 + 1,
                o0 + 2, o0 + 2, o0 + 2, o0 + 2, o0 + 3, o0 + 3, o0 + 3, o0 + 3,
                m);
        }
        ops_sb_puts(&s,
            "$Lt_next:\n"
            "    add.u64 %rd9, %rd9, 4096; add.u64 %rd10, %rd10, 4096; add.u32 %r19, %r19, 8; bra $Lkv_tail;\n"
            "$Lkv_done:\n"
            "    shl.b32 %r22, %r9, 9; add.u32 %r22, %r22, %r18;\n"
            "    mov.u32 %r23, sh_o; add.u32 %r23, %r23, %r22;\n");
        for (int m = 0; m < 8; ++m) {
            ops_sb_add(&s,
                "    st.shared.v4.f32 [%%r23+%u], {%%o%d,%%o%d,%%o%d,%%o%d};\n",
                (unsigned)(m * 4096), m * 4, m * 4 + 1, m * 4 + 2, m * 4 + 3);
        }
        ops_sb_puts(&s,
            "    setp.eq.u32 %p2, %r10, 0; @!%p2 bra $Lskip_ml;\n"
            "    shl.b32 %r24, %r9, 2;\n"
            "    mov.u32 %r25, sh_m; add.u32 %r25, %r25, %r24;\n"
            "    mov.u32 %r26, sh_l; add.u32 %r26, %r26, %r24;\n");
        for (int m = 0; m < 8; ++m) {
            ops_sb_add(&s,
                "    st.shared.f32 [%%r25+%u], %%m%d; st.shared.f32 [%%r26+%u], %%l%d;\n",
                (unsigned)(m * 32), m, (unsigned)(m * 32), m);
        }
        ops_sb_puts(&s,
            "$Lskip_ml:\n"
            "    bar.sync 0;\n"
            "    /* Warp m = %r9 reduces query token m in parallel! */\n"
            "    setp.ge.u32 %p2, %r9, %r0; @%p2 bra $Ldone;\n"
            "    shl.b32 %r24, %r9, 5;\n"
            "    mov.u32 %r25, sh_m; add.u32 %r25, %r25, %r24;\n"
            "    mov.u32 %r26, sh_l; add.u32 %r26, %r26, %r24;\n"
            "    shl.b32 %r27, %r9, 12; add.u32 %r27, %r27, %r18; mov.u32 %r23, sh_o; add.u32 %r23, %r23, %r27;\n"
            "    mov.f32 %f6, 0Ff149f2ca;\n");
        for (int w = 0; w < 8; ++w) {
            ops_sb_add(&s, "    ld.shared.f32 %%f7, [%%r25+%u]; max.f32 %%f6, %%f6, %%f7;\n", (unsigned)(w * 4));
        }
        ops_sb_puts(&s,
            "    mov.f32 %o0, 0F00000000; mov.f32 %o1, 0F00000000; mov.f32 %o2, 0F00000000; mov.f32 %o3, 0F00000000;\n"
            "    mov.f32 %l0, 0F00000000;\n");
        for (int w = 0; w < 8; ++w) {
            ops_sb_add(&s,
                "    ld.shared.f32 %%f7, [%%r25+%u]; ld.shared.f32 %%f8, [%%r26+%u];\n"
                "    sub.f32 %%f7, %%f7, %%f6; ex2.approx.ftz.f32 %%f7, %%f7;\n"
                "    fma.rn.f32 %%l0, %%f8, %%f7, %%l0;\n"
                "    ld.shared.v4.f32 {%%v0,%%v1,%%v2,%%v3}, [%%r23+%u];\n"
                "    fma.rn.f32 %%o0, %%f7, %%v0, %%o0; fma.rn.f32 %%o1, %%f7, %%v1, %%o1;\n"
                "    fma.rn.f32 %%o2, %%f7, %%v2, %%o2; fma.rn.f32 %%o3, %%f7, %%v3, %%o3;\n",
                (unsigned)(w * 4), (unsigned)(w * 4), (unsigned)(w * 512));
        }
        ops_sb_puts(&s,
            "    setp.gt.f32 %p3, %l0, 0F00000000;\n"
            "    rcp.approx.ftz.f32 %f7, %l0; selp.f32 %f7, %f7, 0F00000000, %p3;\n"
            "    mul.f32 %o0, %o0, %f7; mul.f32 %o1, %o1, %f7; mul.f32 %o2, %o2, %f7; mul.f32 %o3, %o3, %f7;\n"
            "    mad.lo.u32 %r28, %r9, %r1, %r7; mad.lo.u32 %r28, %r28, %r4, %r6;\n"
            "    cvt.u64.u32 %rd11, %r28; shl.b64 %rd11, %rd11, 9; add.u64 %rd11, %rd11, %rd5; add.u64 %rd11, %rd3, %rd11;\n"
            "    st.global.v4.f32 [%rd11], {%o0,%o1,%o2,%o3};\n"
            "    setp.ne.u32 %p2, %r10, 0; @%p2 bra $Ldone;\n"
            "    lg2.approx.ftz.f32 %f8, %l0; add.f32 %f8, %f8, %f6; mul.f32 %f8, %f8, 0F3f317218;\n"
            "    selp.f32 %f8, %f8, 0Ff149f2ca, %p3;\n"
            "    mad.wide.u32 %rd12, %r28, 4, %rd4; st.global.f32 [%rd12], %f8;\n"
            "$Ldone:\n    ret;\n}\n");
    } else {
        ops_nv_ptx_header(&s, "ops_nv_dec_gqa_batch_s2", 80u, 32u);
        ops_sb_puts(&s,
            "    .reg .pred %p<3>;\n"
            "    .reg .u32  %r<16>;\n"
            "    .reg .u64  %rd<8>;\n"
            "    .reg .f32  %o<4>, %v<16>, %w<4>, %f<10>;\n"
            "    ld.param.u64 %rd0, [ka+24];\n"  /* po */
            "    ld.param.u64 %rd1, [ka+32];\n"  /* plse */
            "    ld.param.u64 %rd2, [ka+40];\n"  /* out */
            "    ld.param.u32 %r13, [ka+52];\n"  /* heads_q */
            "    ld.param.u32 %r0,  [ka+68];\n"  /* split_k */
            "    mov.u32 %r14, %ctaid.x; mov.u32 %r15, %ctaid.y;\n" /* hq, m */
            "    mad.lo.u32 %r1, %r15, %r13, %r14;\n"               /* mh = m * Hq + hq */
            "    mov.u32 %r2, %tid.x;\n"
            "    shl.b32 %r3, %r2, 4;\n"
            "    mul.lo.u32 %r4, %r1, %r0;\n"
            "    setp.gt.u32 %p0, %r0, 32; @%p0 bra $Ls2_gen;\n"
            "    mov.f32 %f0, 0Ff149f2ca;\n"
            "    setp.lt.u32 %p1, %r2, %r0;\n"
            "    @!%p1 bra $Ls2_sk0;\n"
            "    add.u32 %r6, %r4, %r2; mad.wide.u32 %rd3, %r6, 4, %rd1; ld.global.f32 %f0, [%rd3];\n"
            "$Ls2_sk0:\n"
            "    mov.f32 %f1, %f0;\n"
            "    mov.b32 %r7, %f1; shfl.sync.bfly.b32 %r8, %r7, 16, 0x1f, 0xffffffff; mov.b32 %f2, %r8; max.f32 %f1, %f1, %f2;\n"
            "    mov.b32 %r7, %f1; shfl.sync.bfly.b32 %r8, %r7, 8,  0x1f, 0xffffffff; mov.b32 %f2, %r8; max.f32 %f1, %f1, %f2;\n"
            "    mov.b32 %r7, %f1; shfl.sync.bfly.b32 %r8, %r7, 4,  0x1f, 0xffffffff; mov.b32 %f2, %r8; max.f32 %f1, %f1, %f2;\n"
            "    mov.b32 %r7, %f1; shfl.sync.bfly.b32 %r8, %r7, 2,  0x1f, 0xffffffff; mov.b32 %f2, %r8; max.f32 %f1, %f1, %f2;\n"
            "    mov.b32 %r7, %f1; shfl.sync.bfly.b32 %r8, %r7, 1,  0x1f, 0xffffffff; mov.b32 %f2, %r8; max.f32 %f1, %f1, %f2;\n"
            "    sub.f32 %f3, %f0, %f1; mul.f32 %f3, %f3, 0F3fb8aa3b; ex2.approx.ftz.f32 %f3, %f3;\n"
            "    @!%p1 mov.f32 %f3, 0F00000000;\n"
            "    mov.f32 %f4, %f3;\n"
            "    mov.b32 %r7, %f4; shfl.sync.bfly.b32 %r8, %r7, 16, 0x1f, 0xffffffff; mov.b32 %f2, %r8; add.f32 %f4, %f4, %f2;\n"
            "    mov.b32 %r7, %f4; shfl.sync.bfly.b32 %r8, %r7, 8,  0x1f, 0xffffffff; mov.b32 %f2, %r8; add.f32 %f4, %f4, %f2;\n"
            "    mov.b32 %r7, %f4; shfl.sync.bfly.b32 %r8, %r7, 4,  0x1f, 0xffffffff; mov.b32 %f2, %r8; add.f32 %f4, %f4, %f2;\n"
            "    mov.b32 %r7, %f4; shfl.sync.bfly.b32 %r8, %r7, 2,  0x1f, 0xffffffff; mov.b32 %f2, %r8; add.f32 %f4, %f4, %f2;\n"
            "    mov.b32 %r7, %f4; shfl.sync.bfly.b32 %r8, %r7, 1,  0x1f, 0xffffffff; mov.b32 %f2, %r8; add.f32 %f4, %f4, %f2;\n"
            "    rcp.approx.ftz.f32 %f4, %f4; mul.f32 %f3, %f3, %f4;\n"
            "    mov.b32 %r9, %f3;\n"
            "    mov.f32 %o0, 0F00000000; mov.f32 %o1, 0F00000000; mov.f32 %o2, 0F00000000; mov.f32 %o3, 0F00000000;\n"
            "    cvt.u64.u32 %rd4, %r4; shl.b64 %rd4, %rd4, 9; cvt.u64.u32 %rd5, %r3; add.u64 %rd4, %rd4, %rd5; add.u64 %rd4, %rd0, %rd4;\n"
            "    mov.u32 %r5, 0; add.u32 %r10, %r5, 3;\n"
            "$Ls2_u4:\n"
            "    setp.ge.u32 %p0, %r10, %r0; @%p0 bra $Ls2_t;\n"
            "    ld.global.nc.v4.f32 {%v0,%v1,%v2,%v3},     [%rd4+0];\n"
            "    ld.global.nc.v4.f32 {%v4,%v5,%v6,%v7},     [%rd4+512];\n"
            "    ld.global.nc.v4.f32 {%v8,%v9,%v10,%v11},   [%rd4+1024];\n"
            "    ld.global.nc.v4.f32 {%v12,%v13,%v14,%v15}, [%rd4+1536];\n"
            "    shfl.sync.idx.b32 %r11, %r9, %r5, 0x1f, 0xffffffff; mov.b32 %w0, %r11;\n"
            "    add.u32 %r12, %r5, 1; shfl.sync.idx.b32 %r11, %r9, %r12, 0x1f, 0xffffffff; mov.b32 %w1, %r11;\n"
            "    add.u32 %r12, %r5, 2; shfl.sync.idx.b32 %r11, %r9, %r12, 0x1f, 0xffffffff; mov.b32 %w2, %r11;\n"
            "    add.u32 %r12, %r5, 3; shfl.sync.idx.b32 %r11, %r9, %r12, 0x1f, 0xffffffff; mov.b32 %w3, %r11;\n"
            "    fma.rn.f32 %o0, %w0, %v0,  %o0; fma.rn.f32 %o1, %w0, %v1,  %o1; fma.rn.f32 %o2, %w0, %v2,  %o2; fma.rn.f32 %o3, %w0, %v3,  %o3;\n"
            "    fma.rn.f32 %o0, %w1, %v4,  %o0; fma.rn.f32 %o1, %w1, %v5,  %o1; fma.rn.f32 %o2, %w1, %v6,  %o2; fma.rn.f32 %o3, %w1, %v7,  %o3;\n"
            "    fma.rn.f32 %o0, %w2, %v8,  %o0; fma.rn.f32 %o1, %w2, %v9,  %o1; fma.rn.f32 %o2, %w2, %v10, %o2; fma.rn.f32 %o3, %w2, %v11, %o3;\n"
            "    fma.rn.f32 %o0, %w3, %v12, %o0; fma.rn.f32 %o1, %w3, %v13, %o1; fma.rn.f32 %o2, %w3, %v14, %o2; fma.rn.f32 %o3, %w3, %v15, %o3;\n"
            "    add.u64 %rd4, %rd4, 2048; add.u32 %r5, %r5, 4; add.u32 %r10, %r10, 4; bra $Ls2_u4;\n");
        ops_sb_puts(&s,
            "$Ls2_t:\n"
            "    setp.ge.u32 %p0, %r5, %r0; @%p0 bra $Ls2_st;\n"
            "    ld.global.nc.v4.f32 {%v0,%v1,%v2,%v3}, [%rd4];\n"
            "    shfl.sync.idx.b32 %r11, %r9, %r5, 0x1f, 0xffffffff; mov.b32 %w0, %r11;\n"
            "    fma.rn.f32 %o0, %w0, %v0, %o0; fma.rn.f32 %o1, %w0, %v1, %o1;\n"
            "    fma.rn.f32 %o2, %w0, %v2, %o2; fma.rn.f32 %o3, %w0, %v3, %o3;\n"
            "    add.u64 %rd4, %rd4, 512; add.u32 %r5, %r5, 1; bra $Ls2_t;\n"
            "$Ls2_st:\n"
            "    cvt.u64.u32 %rd6, %r1; shl.b64 %rd6, %rd6, 9; add.u64 %rd6, %rd6, %rd5; add.u64 %rd6, %rd2, %rd6;\n"
            "    st.global.v4.f32 [%rd6], {%o0,%o1,%o2,%o3}; ret;\n"
            "$Ls2_gen:\n"
            "    mov.f32 %f0, 0Fff7fffff; mov.u32 %r5, 0;\n"
            "$Lm:\n"
            "    setp.ge.u32 %p0, %r5, %r0; @%p0 bra $Lmd;\n"
            "    add.u32 %r6, %r4, %r5; mad.wide.u32 %rd3, %r6, 4, %rd1; ld.global.f32 %f1, [%rd3];\n"
            "    max.f32 %f0, %f0, %f1; add.u32 %r5, %r5, 1; bra $Lm;\n"
            "$Lmd:\n"
            "    mov.f32 %o0, 0F00000000; mov.f32 %o1, 0F00000000; mov.f32 %o2, 0F00000000; mov.f32 %o3, 0F00000000;\n"
            "    mov.f32 %f2, 0F00000000; mov.u32 %r5, 0;\n"
            "$Ls:\n"
            "    setp.ge.u32 %p0, %r5, %r0; @%p0 bra $Lsd;\n"
            "    add.u32 %r6, %r4, %r5; mad.wide.u32 %rd3, %r6, 4, %rd1; ld.global.f32 %f1, [%rd3];\n"
            "    sub.f32 %f3, %f1, %f0; mul.f32 %f3, %f3, 0F3fb8aa3b; ex2.approx.ftz.f32 %f3, %f3;\n"
            "    cvt.u64.u32 %rd4, %r6; shl.b64 %rd4, %rd4, 9; cvt.u64.u32 %rd5, %r3; add.u64 %rd4, %rd4, %rd5; add.u64 %rd4, %rd0, %rd4;\n"
            "    ld.global.v4.f32 {%v0,%v1,%v2,%v3}, [%rd4];\n"
            "    fma.rn.f32 %o0, %f3, %v0, %o0; fma.rn.f32 %o1, %f3, %v1, %o1;\n"
            "    fma.rn.f32 %o2, %f3, %v2, %o2; fma.rn.f32 %o3, %f3, %v3, %o3;\n"
            "    add.f32 %f2, %f2, %f3; add.u32 %r5, %r5, 1; bra $Ls;\n"
            "$Lsd:\n"
            "    rcp.approx.ftz.f32 %f4, %f2;\n"
            "    mul.f32 %o0, %o0, %f4; mul.f32 %o1, %o1, %f4; mul.f32 %o2, %o2, %f4; mul.f32 %o3, %o3, %f4;\n"
            "    cvt.u64.u32 %rd6, %r1; shl.b64 %rd6, %rd6, 9; cvt.u64.u32 %rd5, %r3; add.u64 %rd6, %rd6, %rd5; add.u64 %rd6, %rd2, %rd6;\n"
            "    st.global.v4.f32 [%rd6], {%o0,%o1,%o2,%o3};\n"
            "    ret;\n}\n");
    }
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

/* ---- Fused BF16 Gate+Up+SwiGLU FFN Small-M (M <= 16 or general K%8==0) ----
 * Block: 128 threads (4 warps), Grid: (ceil(N_inter/4), 1, 1).
 * Reads X[0..M-1] ONCE while streaming W_gate[n] and W_up[n] via 128-bit v4.b32,
 * accumulates gate & up in registers, computes SiLU(g)*u, and writes BF16 Y[m, n]
 * with ZERO intermediate [M, N_inter] global HBM traffic! */
static char *gen_nv_fast_fused_ffn_bf16_sm(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_nv_fast_fused_ffn_bf16_sm", 48u, 128u);
    ops_sb_puts(&s,
        "    .reg .pred %p<8>;\n"
        "    .reg .b16  %h<4>;\n"
        "    .reg .b32  %wg<4>, %wu<4>, %wa<4>;\n"
        "    .reg .u32  %r<26>;\n"
        "    .reg .u64  %rd<22>;\n"
        "    .reg .f32  %ag<8>, %au<8>, %fg<8>, %fu<8>, %f<8>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* x_va */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* wg_va */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* wu_va */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* y_va */
        "    ld.param.u32 %r0,  [ka+32];\n"  /* M */
        "    ld.param.u32 %r1,  [ka+36];\n"  /* N_inter */
        "    ld.param.u32 %r2,  [ka+40];\n"  /* K_in (multiple of 8) */
        "    mov.u32 %r4, %tid.x; shr.u32 %r5, %r4, 5; and.b32 %r6, %r4, 31;\n"
        "    mov.u32 %r7, %ctaid.x; shl.b32 %r7, %r7, 2; add.u32 %r7, %r7, %r5;\n"
        "    setp.ge.u32 %p0, %r7, %r1; @%p0 bra $Ldone;\n"
        "    shl.b32 %r9, %r2, 1; cvt.u64.u32 %rd4, %r9;\n" /* row_bytes = K * 2 */
        "    mad.wide.u32 %rd5,  %r7, %r9, %rd1;\n"         /* wg_row */
        "    mad.wide.u32 %rd18, %r7, %r9, %rd2;\n"         /* wu_row */
        "    setp.eq.u32 %p1, %r0, 1; @!%p1 bra $Lmulti_m;\n"
        "    /* ---- Ultra-fast M=1 Fused Gate+Up+SwiGLU (2x K-unrolled) ---- */\n"
        "    mov.f32 %ag0, 0F00000000; mov.f32 %ag1, 0F00000000;\n"
        "    mov.f32 %au0, 0F00000000; mov.f32 %au1, 0F00000000;\n"
        "    shl.b32 %r10, %r6, 3; cvt.u64.u32 %rd6, %r10; shl.b64 %rd6, %rd6, 1;\n"
        "    add.u64 %rd7,  %rd0,  %rd6;\n" /* x_ptr */
        "    add.u64 %rd8,  %rd5,  %rd6;\n" /* wg_ptr */
        "    add.u64 %rd19, %rd18, %rd6;\n" /* wu_ptr */
        "    add.u32 %r11, %r10, 256;\n"
        "$Lm1_u2:\n"
        "    setp.ge.u32 %p0, %r11, %r2; @%p0 bra $Lm1_tail;\n"
        "    ld.global.nc.v4.b32 {%wa0,%wa1,%wa2,%wa3}, [%rd7];\n"
        "    ld.global.cs.v4.b32 {%wg0,%wg1,%wg2,%wg3}, [%rd8];\n"
        "    ld.global.cs.v4.b32 {%wu0,%wu1,%wu2,%wu3}, [%rd19];\n");
    for (int i = 0; i < 4; ++i) {
        ops_sb_add(&s,
            "    shl.b32 %%r12, %%wa%d, 16; mov.b32 %%f0, %%r12; and.b32 %%r13, %%wa%d, 0xffff0000; mov.b32 %%f1, %%r13;\n"
            "    shl.b32 %%r12, %%wg%d, 16; mov.b32 %%f2, %%r12; fma.rn.f32 %%ag0, %%f0, %%f2, %%ag0;\n"
            "    and.b32 %%r13, %%wg%d, 0xffff0000; mov.b32 %%f3, %%r13; fma.rn.f32 %%ag1, %%f1, %%f3, %%ag1;\n"
            "    shl.b32 %%r12, %%wu%d, 16; mov.b32 %%f4, %%r12; fma.rn.f32 %%au0, %%f0, %%f4, %%au0;\n"
            "    and.b32 %%r13, %%wu%d, 0xffff0000; mov.b32 %%f5, %%r13; fma.rn.f32 %%au1, %%f1, %%f5, %%au1;\n",
            i, i, i, i, i, i);
    }
    ops_sb_puts(&s,
        "    ld.global.nc.v4.b32 {%wa0,%wa1,%wa2,%wa3}, [%rd7+512];\n"
        "    ld.global.cs.v4.b32 {%wg0,%wg1,%wg2,%wg3}, [%rd8+512];\n"
        "    ld.global.cs.v4.b32 {%wu0,%wu1,%wu2,%wu3}, [%rd19+512];\n");
    for (int i = 0; i < 4; ++i) {
        ops_sb_add(&s,
            "    shl.b32 %%r12, %%wa%d, 16; mov.b32 %%f0, %%r12; and.b32 %%r13, %%wa%d, 0xffff0000; mov.b32 %%f1, %%r13;\n"
            "    shl.b32 %%r12, %%wg%d, 16; mov.b32 %%f2, %%r12; fma.rn.f32 %%ag0, %%f0, %%f2, %%ag0;\n"
            "    and.b32 %%r13, %%wg%d, 0xffff0000; mov.b32 %%f3, %%r13; fma.rn.f32 %%ag1, %%f1, %%f3, %%ag1;\n"
            "    shl.b32 %%r12, %%wu%d, 16; mov.b32 %%f4, %%r12; fma.rn.f32 %%au0, %%f0, %%f4, %%au0;\n"
            "    and.b32 %%r13, %%wu%d, 0xffff0000; mov.b32 %%f5, %%r13; fma.rn.f32 %%au1, %%f1, %%f5, %%au1;\n",
            i, i, i, i, i, i);
    }
    ops_sb_puts(&s,
        "    add.u64 %rd7, %rd7, 1024; add.u64 %rd8, %rd8, 1024; add.u64 %rd19, %rd19, 1024;\n"
        "    add.u32 %r10, %r10, 512;  add.u32 %r11, %r11, 512; bra $Lm1_u2;\n"
        "$Lm1_tail:\n"
        "    setp.ge.u32 %p0, %r10, %r2; @%p0 bra $Lm1_red;\n"
        "    ld.global.nc.v4.b32 {%wa0,%wa1,%wa2,%wa3}, [%rd7];\n"
        "    ld.global.cs.v4.b32 {%wg0,%wg1,%wg2,%wg3}, [%rd8];\n"
        "    ld.global.cs.v4.b32 {%wu0,%wu1,%wu2,%wu3}, [%rd19];\n");
    for (int i = 0; i < 4; ++i) {
        ops_sb_add(&s,
            "    shl.b32 %%r12, %%wa%d, 16; mov.b32 %%f0, %%r12; and.b32 %%r13, %%wa%d, 0xffff0000; mov.b32 %%f1, %%r13;\n"
            "    shl.b32 %%r12, %%wg%d, 16; mov.b32 %%f2, %%r12; fma.rn.f32 %%ag0, %%f0, %%f2, %%ag0;\n"
            "    and.b32 %%r13, %%wg%d, 0xffff0000; mov.b32 %%f3, %%r13; fma.rn.f32 %%ag1, %%f1, %%f3, %%ag1;\n"
            "    shl.b32 %%r12, %%wu%d, 16; mov.b32 %%f4, %%r12; fma.rn.f32 %%au0, %%f0, %%f4, %%au0;\n"
            "    and.b32 %%r13, %%wu%d, 0xffff0000; mov.b32 %%f5, %%r13; fma.rn.f32 %%au1, %%f1, %%f5, %%au1;\n",
            i, i, i, i, i, i);
    }
    ops_sb_puts(&s,
        "    add.u64 %rd7, %rd7, 512; add.u64 %rd8, %rd8, 512; add.u64 %rd19, %rd19, 512;\n"
        "    add.u32 %r10, %r10, 256; bra $Lm1_tail;\n"
        "$Lm1_red:\n"
        "    add.f32 %ag0, %ag0, %ag1; add.f32 %au0, %au0, %au1;\n"
        "    mov.b32 %r12, %ag0; shfl.sync.bfly.b32 %r13, %r12, 16, 0x1f, 0xffffffff; mov.b32 %f2, %r13; add.f32 %ag0, %ag0, %f2;\n"
        "    mov.b32 %r12, %ag0; shfl.sync.bfly.b32 %r13, %r12, 8,  0x1f, 0xffffffff; mov.b32 %f2, %r13; add.f32 %ag0, %ag0, %f2;\n"
        "    mov.b32 %r12, %ag0; shfl.sync.bfly.b32 %r13, %r12, 4,  0x1f, 0xffffffff; mov.b32 %f2, %r13; add.f32 %ag0, %ag0, %f2;\n"
        "    mov.b32 %r12, %ag0; shfl.sync.bfly.b32 %r13, %r12, 2,  0x1f, 0xffffffff; mov.b32 %f2, %r13; add.f32 %ag0, %ag0, %f2;\n"
        "    mov.b32 %r12, %ag0; shfl.sync.bfly.b32 %r13, %r12, 1,  0x1f, 0xffffffff; mov.b32 %f2, %r13; add.f32 %ag0, %ag0, %f2;\n"
        "    mov.b32 %r12, %au0; shfl.sync.bfly.b32 %r13, %r12, 16, 0x1f, 0xffffffff; mov.b32 %f2, %r13; add.f32 %au0, %au0, %f2;\n"
        "    mov.b32 %r12, %au0; shfl.sync.bfly.b32 %r13, %r12, 8,  0x1f, 0xffffffff; mov.b32 %f2, %r13; add.f32 %au0, %au0, %f2;\n"
        "    mov.b32 %r12, %au0; shfl.sync.bfly.b32 %r13, %r12, 4,  0x1f, 0xffffffff; mov.b32 %f2, %r13; add.f32 %au0, %au0, %f2;\n"
        "    mov.b32 %r12, %au0; shfl.sync.bfly.b32 %r13, %r12, 2,  0x1f, 0xffffffff; mov.b32 %f2, %r13; add.f32 %au0, %au0, %f2;\n"
        "    mov.b32 %r12, %au0; shfl.sync.bfly.b32 %r13, %r12, 1,  0x1f, 0xffffffff; mov.b32 %f2, %r13; add.f32 %au0, %au0, %f2;\n"
        "    setp.ne.u32 %p0, %r6, 0; @%p0 bra $Ldone;\n"
        "    mul.f32 %f2, %ag0, 0Fbfb8aa3b; ex2.approx.ftz.f32 %f2, %f2; add.f32 %f2, %f2, 0F3f800000; rcp.approx.ftz.f32 %f2, %f2;\n"
        "    mul.f32 %f2, %ag0, %f2; mul.f32 %f2, %f2, %au0;\n"
        "    cvt.rn.bf16.f32 %h0, %f2; mad.wide.u32 %rd9, %r7, 2, %rd3; st.global.u16 [%rd9], %h0; ret;\n"
        "    /* ---- Multi-M Fused Gate+Up+SwiGLU: X read ONCE, W_gate & W_up streamed ONCE! ---- */\n"
        "$Lmulti_m:\n"
        "    mov.u32 %r20, 0;\n"
        "$Lm0_loop:\n"
        "    setp.ge.u32 %p0, %r20, %r0; @%p0 bra $Ldone;\n"
        "    sub.u32 %r21, %r0, %r20; min.u32 %r21, %r21, 8;\n"
        "    mov.f32 %ag0, 0F00000000; mov.f32 %ag1, 0F00000000; mov.f32 %ag2, 0F00000000; mov.f32 %ag3, 0F00000000;\n"
        "    mov.f32 %ag4, 0F00000000; mov.f32 %ag5, 0F00000000; mov.f32 %ag6, 0F00000000; mov.f32 %ag7, 0F00000000;\n"
        "    mov.f32 %au0, 0F00000000; mov.f32 %au1, 0F00000000; mov.f32 %au2, 0F00000000; mov.f32 %au3, 0F00000000;\n"
        "    mov.f32 %au4, 0F00000000; mov.f32 %au5, 0F00000000; mov.f32 %au6, 0F00000000; mov.f32 %au7, 0F00000000;\n"
        "    shl.b32 %r10, %r6, 3; cvt.u64.u32 %rd6, %r10; shl.b64 %rd6, %rd6, 1;\n"
        "    add.u64 %rd8,  %rd5,  %rd6;\n" /* wg_ptr */
        "    add.u64 %rd19, %rd18, %rd6;\n" /* wu_ptr */
        "    mad.wide.u32 %rd7, %r20, %r9, %rd0; add.u64 %rd7, %rd7, %rd6;\n"
        "    add.u64 %rd11, %rd7,  %rd4; add.u64 %rd12, %rd11, %rd4;\n"
        "    add.u64 %rd13, %rd12, %rd4; add.u64 %rd14, %rd13, %rd4;\n"
        "    add.u64 %rd15, %rd14, %rd4; add.u64 %rd16, %rd15, %rd4;\n"
        "    add.u64 %rd17, %rd16, %rd4;\n"
        "    setp.eq.u32 %p6, %r21, 8; @%p6 bra $Lmm8_k;\n"
        "    setp.eq.u32 %p6, %r21, 4; @%p6 bra $Lmm4_k;\n"
        "    setp.eq.u32 %p6, %r21, 5; @%p6 bra $Lmm5_k;\n"
        "    bra $Lmm_k;\n");
    static const int ffn_x_rd[8] = { 7, 11, 12, 13, 14, 15, 16, 17 };
    static const int ffn_spec_m[3] = { 8, 4, 5 };
    for (int si = 0; si < 3; ++si) {
        int mk = ffn_spec_m[si];
        ops_sb_add(&s,
            "$Lmm%d_k:\n"
            "    setp.ge.u32 %%p0, %%r10, %%r2; @%%p0 bra $Lmm_red;\n"
            "    ld.global.cs.v4.b32 {%%wg0,%%wg1,%%wg2,%%wg3}, [%%rd8];\n"
            "    ld.global.cs.v4.b32 {%%wu0,%%wu1,%%wu2,%%wu3}, [%%rd19];\n", mk);
        for (int i = 0; i < 4; ++i) {
            ops_sb_add(&s,
                "    shl.b32 %%r12, %%wg%d, 16; mov.b32 %%fg%d, %%r12; and.b32 %%r13, %%wg%d, 0xffff0000; mov.b32 %%fg%d, %%r13;\n"
                "    shl.b32 %%r12, %%wu%d, 16; mov.b32 %%fu%d, %%r12; and.b32 %%r13, %%wu%d, 0xffff0000; mov.b32 %%fu%d, %%r13;\n",
                i, i * 2, i, i * 2 + 1, i, i * 2, i, i * 2 + 1);
        }
        for (int m = 0; m < mk; ++m) {
            ops_sb_add(&s, "    ld.global.nc.v4.b32 {%%wa0,%%wa1,%%wa2,%%wa3}, [%%rd%d];\n", ffn_x_rd[m]);
            for (int i = 0; i < 4; ++i) {
                ops_sb_add(&s,
                    "    shl.b32 %%r12, %%wa%d, 16; mov.b32 %%f0, %%r12; and.b32 %%r13, %%wa%d, 0xffff0000; mov.b32 %%f1, %%r13;\n"
                    "    fma.rn.f32 %%ag%d, %%f0, %%fg%d, %%ag%d; fma.rn.f32 %%ag%d, %%f1, %%fg%d, %%ag%d;\n"
                    "    fma.rn.f32 %%au%d, %%f0, %%fu%d, %%au%d; fma.rn.f32 %%au%d, %%f1, %%fu%d, %%au%d;\n",
                    i, i, m, i * 2, m, m, i * 2 + 1, m, m, i * 2, m, m, i * 2 + 1, m);
            }
            ops_sb_add(&s, "    add.u64 %%rd%d, %%rd%d, 512;\n", ffn_x_rd[m], ffn_x_rd[m]);
        }
        ops_sb_add(&s,
            "    add.u64 %%rd8, %%rd8, 512; add.u64 %%rd19, %%rd19, 512; add.u32 %%r10, %%r10, 256; bra $Lmm%d_k;\n", mk);
    }
    ops_sb_puts(&s,
        "$Lmm_k:\n"
        "    setp.ge.u32 %p0, %r10, %r2; @%p0 bra $Lmm_red;\n"
        "    ld.global.cs.v4.b32 {%wg0,%wg1,%wg2,%wg3}, [%rd8];\n"
        "    ld.global.cs.v4.b32 {%wu0,%wu1,%wu2,%wu3}, [%rd19];\n");
    for (int i = 0; i < 4; ++i) {
        ops_sb_add(&s,
            "    shl.b32 %%r12, %%wg%d, 16; mov.b32 %%fg%d, %%r12; and.b32 %%r13, %%wg%d, 0xffff0000; mov.b32 %%fg%d, %%r13;\n"
            "    shl.b32 %%r12, %%wu%d, 16; mov.b32 %%fu%d, %%r12; and.b32 %%r13, %%wu%d, 0xffff0000; mov.b32 %%fu%d, %%r13;\n",
            i, i * 2, i, i * 2 + 1, i, i * 2, i, i * 2 + 1);
    }
    ops_sb_puts(&s, "    mov.u64 %rd10, %rd7;\n");
    for (int m = 0; m < 8; ++m) {
        ops_sb_add(&s,
            "    setp.le.u32 %%p5, %%r21, %d; @%%p5 bra $Lmm_kd;\n"
            "    ld.global.nc.v4.b32 {%%wa0,%%wa1,%%wa2,%%wa3}, [%%rd10];\n", m);
        for (int i = 0; i < 4; ++i) {
            ops_sb_add(&s,
                "    shl.b32 %%r12, %%wa%d, 16; mov.b32 %%f0, %%r12; and.b32 %%r13, %%wa%d, 0xffff0000; mov.b32 %%f1, %%r13;\n"
                "    fma.rn.f32 %%ag%d, %%f0, %%fg%d, %%ag%d; fma.rn.f32 %%ag%d, %%f1, %%fg%d, %%ag%d;\n"
                "    fma.rn.f32 %%au%d, %%f0, %%fu%d, %%au%d; fma.rn.f32 %%au%d, %%f1, %%fu%d, %%au%d;\n",
                i, i, m, i * 2, m, m, i * 2 + 1, m, m, i * 2, m, m, i * 2 + 1, m);
        }
        ops_sb_puts(&s, "    add.u64 %rd10, %rd10, %rd4;\n");
    }
    ops_sb_puts(&s,
        "$Lmm_kd:\n"
        "    add.u64 %rd7, %rd7, 512; add.u64 %rd8, %rd8, 512; add.u64 %rd19, %rd19, 512;\n"
        "    add.u32 %r10, %r10, 256; bra $Lmm_k;\n"
        "$Lmm_red:\n");
    for (int m = 0; m < 8; ++m) {
        ops_sb_add(&s,
            "    setp.le.u32 %%p5, %%r21, %d; @%%p5 bra $Lmm_next;\n"
            "    mov.b32 %%r12, %%ag%d; shfl.sync.bfly.b32 %%r13, %%r12, 16, 0x1f, 0xffffffff; mov.b32 %%f2, %%r13; add.f32 %%ag%d, %%ag%d, %%f2;\n"
            "    mov.b32 %%r12, %%ag%d; shfl.sync.bfly.b32 %%r13, %%r12, 8,  0x1f, 0xffffffff; mov.b32 %%f2, %%r13; add.f32 %%ag%d, %%ag%d, %%f2;\n"
            "    mov.b32 %%r12, %%ag%d; shfl.sync.bfly.b32 %%r13, %%r12, 4,  0x1f, 0xffffffff; mov.b32 %%f2, %%r13; add.f32 %%ag%d, %%ag%d, %%f2;\n"
            "    mov.b32 %%r12, %%ag%d; shfl.sync.bfly.b32 %%r13, %%r12, 2,  0x1f, 0xffffffff; mov.b32 %%f2, %%r13; add.f32 %%ag%d, %%ag%d, %%f2;\n"
            "    mov.b32 %%r12, %%ag%d; shfl.sync.bfly.b32 %%r13, %%r12, 1,  0x1f, 0xffffffff; mov.b32 %%f2, %%r13; add.f32 %%ag%d, %%ag%d, %%f2;\n"
            "    mov.b32 %%r12, %%au%d; shfl.sync.bfly.b32 %%r13, %%r12, 16, 0x1f, 0xffffffff; mov.b32 %%f2, %%r13; add.f32 %%au%d, %%au%d, %%f2;\n"
            "    mov.b32 %%r12, %%au%d; shfl.sync.bfly.b32 %%r13, %%r12, 8,  0x1f, 0xffffffff; mov.b32 %%f2, %%r13; add.f32 %%au%d, %%au%d, %%f2;\n"
            "    mov.b32 %%r12, %%au%d; shfl.sync.bfly.b32 %%r13, %%r12, 4,  0x1f, 0xffffffff; mov.b32 %%f2, %%r13; add.f32 %%au%d, %%au%d, %%f2;\n"
            "    mov.b32 %%r12, %%au%d; shfl.sync.bfly.b32 %%r13, %%r12, 2,  0x1f, 0xffffffff; mov.b32 %%f2, %%r13; add.f32 %%au%d, %%au%d, %%f2;\n"
            "    mov.b32 %%r12, %%au%d; shfl.sync.bfly.b32 %%r13, %%r12, 1,  0x1f, 0xffffffff; mov.b32 %%f2, %%r13; add.f32 %%au%d, %%au%d, %%f2;\n"
            "    setp.ne.u32 %%p6, %%r6, 0; @%%p6 bra $Lmm_st_%d;\n"
            "    mul.f32 %%f2, %%ag%d, 0Fbfb8aa3b; ex2.approx.ftz.f32 %%f2, %%f2; add.f32 %%f2, %%f2, 0F3f800000; rcp.approx.ftz.f32 %%f2, %%f2;\n"
            "    mul.f32 %%f2, %%ag%d, %%f2; mul.f32 %%f2, %%f2, %%au%d;\n"
            "    add.u32 %%r22, %%r20, %d; mad.lo.u32 %%r23, %%r22, %%r1, %%r7;\n"
            "    cvt.rn.bf16.f32 %%h0, %%f2; mad.wide.u32 %%rd9, %%r23, 2, %%rd3; st.global.u16 [%%rd9], %%h0;\n"
            "$Lmm_st_%d:\n",
            m,
            m, m, m, m, m, m, m, m, m, m, m, m, m, m, m,
            m, m, m, m, m, m, m, m, m, m, m, m, m, m, m,
            m, m, m, m, m, m);
    }
    ops_sb_puts(&s,
        "$Lmm_next:\n"
        "    add.u32 %r20, %r20, 8; bra $Lm0_loop;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

/* ---- Blackwell 2-Stage 64x64x32 Tensor Core Fused Gate+Up+SwiGLU FFN ----
 * Grid: (N_inter/64, M/64, 1) with L2 GROUP_M=8 swizzle; Block: 256 threads (4M x 2N warps).
 * SMEM: sh_a[8 KiB] + sh_g[8 KiB] + sh_u[8 KiB] = 24 KiB -> 4 CTAs/SM!
 * Reads X ONCE into SMEM, computes both Gate & Up into 16+16 FP32 regs/thread,
 * applies SiLU(g)*u in epilogue, and stores BF16 Y with ZERO intermediate HBM! */
static char *gen_nv_fast_fused_ffn_bf16_mma(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_nv_fast_fused_ffn_bf16_mma", 48u, 256u);
    ops_sb_puts(&s,
        "    .shared .align 128 .b8 sh_a[8192];\n"
        "    .shared .align 128 .b8 sh_g[8192];\n"
        "    .shared .align 128 .b8 sh_u[8192];\n"
        "    .reg .pred %p<4>;\n"
        "    .reg .b32  %a<4>, %b<8>, %pk<4>;\n"
        "    .reg .u32  %r<50>;\n"
        "    .reg .u64  %rd<14>;\n"
        "    .reg .f32  %fg<16>, %fu<16>, %ft<4>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* x_va */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* wg_va */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* wu_va */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* y_va */
        "    ld.param.u32 %r0,  [ka+32];\n"  /* M (multiple of 64) */
        "    ld.param.u32 %r1,  [ka+36];\n"  /* N (multiple of 64) */
        "    ld.param.u32 %r2,  [ka+40];\n"  /* K (multiple of 32) */
        "    mov.u32 %r4, %tid.x;\n"
        "    mov.u32 %r5, %ctaid.x; mov.u32 %r6, %ctaid.y;\n"
        "    shr.u32 %r7, %r1, 6; shr.u32 %r8, %r0, 6;\n"
        "    mad.lo.u32 %r9, %r6, %r7, %r5;\n"
        "    shl.b32 %r10, %r7, 3;\n"
        "    div.u32 %r11, %r9, %r10; rem.u32 %r12, %r9, %r10;\n"
        "    shl.b32 %r13, %r11, 3; sub.u32 %r14, %r8, %r13; min.u32 %r14, %r14, 8;\n"
        "    rem.u32 %r15, %r12, %r14; add.u32 %r15, %r13, %r15;\n"
        "    div.u32 %r16, %r12, %r14;\n"
        "    shl.b32 %r9,  %r15, 6;\n"       /* tile_m */
        "    shl.b32 %r10, %r16, 6;\n");     /* tile_n */
    for (int i = 0; i < 16; i += 4) {
        ops_sb_add(&s,
            "    mov.f32 %%fg%d, 0F00000000; mov.f32 %%fg%d, 0F00000000; mov.f32 %%fg%d, 0F00000000; mov.f32 %%fg%d, 0F00000000;\n"
            "    mov.f32 %%fu%d, 0F00000000; mov.f32 %%fu%d, 0F00000000; mov.f32 %%fu%d, 0F00000000; mov.f32 %%fu%d, 0F00000000;\n",
            i, i + 1, i + 2, i + 3, i, i + 1, i + 2, i + 3);
    }
    ops_sb_puts(&s,
        "    /* 256 threads = 64 rows x 4 chunks of 16B (1 chunk/thread!) */\n"
        "    shr.u32 %r17, %r4, 2; and.b32 %r18, %r4, 3;\n"
        "    shr.u32 %r19, %r17, 1; and.b32 %r19, %r19, 3; xor.b32 %r19, %r18, %r19;\n"
        "    shl.b32 %r20, %r17, 6; shl.b32 %r21, %r19, 4; add.u32 %r20, %r20, %r21;\n"
        "    mov.u32 %r22, sh_a; add.u32 %r22, %r22, %r20;\n"
        "    mov.u32 %r23, sh_g; add.u32 %r23, %r23, %r20;\n"
        "    mov.u32 %r24, sh_u; add.u32 %r24, %r24, %r20;\n"
        "    shl.b32 %r25, %r2, 1;\n"                         /* k_bytes = K * 2 */
        "    shl.b32 %r26, %r18, 4; cvt.u64.u32 %rd7, %r26;\n"
        "    add.u32 %r26, %r9, %r17; mad.wide.u32 %rd4, %r26, %r25, %rd0; add.u64 %rd4, %rd4, %rd7;\n"  /* g_a */
        "    add.u32 %r26, %r10, %r17; mad.wide.u32 %rd5, %r26, %r25, %rd1; add.u64 %rd5, %rd5, %rd7;\n" /* g_g */
        "    mad.wide.u32 %rd6, %r26, %r25, %rd2; add.u64 %rd6, %rd6, %rd7;\n"                           /* g_u */
        "    /* Warp grid 4M x 2N -> 16M x 32N/warp */\n"
        "    shr.u32 %r27, %r4, 5; and.b32 %r28, %r4, 31;\n"
        "    shr.u32 %r29, %r27, 1; shl.b32 %r29, %r29, 4;\n" /* wm * 16 */
        "    and.b32 %r30, %r27, 1; shl.b32 %r30, %r30, 5;\n" /* wn * 32 */
        "    and.b32 %r31, %r28, 15; add.u32 %r31, %r29, %r31;\n"
        "    shr.u32 %r32, %r28, 4; shr.u32 %r33, %r31, 1; and.b32 %r33, %r33, 3; xor.b32 %r32, %r32, %r33;\n"
        "    shl.b32 %r31, %r31, 6; shl.b32 %r32, %r32, 4; add.u32 %r31, %r31, %r32;\n"
        "    mov.u32 %r34, sh_a; add.u32 %r34, %r34, %r31;\n" /* rd_a0 */
        "    and.b32 %r31, %r28, 7; shr.u32 %r32, %r28, 4; shl.b32 %r32, %r32, 3;\n"
        "    add.u32 %r31, %r31, %r32; add.u32 %r31, %r30, %r31;\n"
        "    shr.u32 %r32, %r28, 3; and.b32 %r32, %r32, 1;\n"
        "    shr.u32 %r33, %r31, 1; and.b32 %r33, %r33, 3; xor.b32 %r32, %r32, %r33;\n"
        "    shl.b32 %r31, %r31, 6; shl.b32 %r32, %r32, 4; add.u32 %r31, %r31, %r32;\n"
        "    mov.u32 %r35, sh_g; add.u32 %r35, %r35, %r31;\n" /* rd_g0 */
        "    mov.u32 %r36, sh_u; add.u32 %r36, %r36, %r31;\n" /* rd_u0 */
        "    shr.u32 %r33, %r2, 5; sub.u32 %r31, %r33, 1;\n"  /* num_stages, limit = num_stages - 1 */
        "    /* Prologue: issue stage 0 into slot 0 */\n"
        "    cp.async.cg.shared.global [%r22], [%rd4], 16;\n"
        "    cp.async.cg.shared.global [%r23], [%rd5], 16;\n"
        "    cp.async.cg.shared.global [%r24], [%rd6], 16;\n"
        "    cp.async.commit_group;\n"
        "    add.u64 %rd4, %rd4, 64; add.u64 %rd5, %rd5, 64; add.u64 %rd6, %rd6, 64;\n"
        "    mov.u32 %r37, 0; mov.u32 %r38, 1; mov.u32 %r39, 0;\n"
        "    add.u32 %r40, %r22, 4096; add.u32 %r41, %r23, 4096; add.u32 %r42, %r24, 4096;\n"
        "    mov.u32 %r43, %r34; mov.u32 %r44, %r35; mov.u32 %r45, %r36;\n");
    #define EMIT_FFN_MMA_STAGE() do { \
        for (int ks = 0; ks < 2; ++ks) { \
            if (ks == 0) { \
                ops_sb_puts(&s, \
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%a0,%a1,%a2,%a3}, [%r43];\n" \
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%b0,%b1,%b2,%b3}, [%r44];\n" \
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%b4,%b5,%b6,%b7}, [%r44+1024];\n"); \
            } else { \
                ops_sb_puts(&s, \
                    "    xor.b32 %r46, %r43, 32; xor.b32 %r47, %r44, 32; xor.b32 %r48, %r45, 32;\n" \
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%a0,%a1,%a2,%a3}, [%r46];\n" \
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%b0,%b1,%b2,%b3}, [%r47];\n" \
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%b4,%b5,%b6,%b7}, [%r47+1024];\n"); \
            } \
            ops_sb_puts(&s, \
                "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%fg0,%fg1,%fg2,%fg3},     {%a0,%a1,%a2,%a3}, {%b0,%b1}, {%fg0,%fg1,%fg2,%fg3};\n" \
                "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%fg4,%fg5,%fg6,%fg7},     {%a0,%a1,%a2,%a3}, {%b2,%b3}, {%fg4,%fg5,%fg6,%fg7};\n" \
                "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%fg8,%fg9,%fg10,%fg11},   {%a0,%a1,%a2,%a3}, {%b4,%b5}, {%fg8,%fg9,%fg10,%fg11};\n" \
                "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%fg12,%fg13,%fg14,%fg15}, {%a0,%a1,%a2,%a3}, {%b6,%b7}, {%fg12,%fg13,%fg14,%fg15};\n"); \
            if (ks == 0) { \
                ops_sb_puts(&s, \
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%b0,%b1,%b2,%b3}, [%r45];\n" \
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%b4,%b5,%b6,%b7}, [%r45+1024];\n"); \
            } else { \
                ops_sb_puts(&s, \
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%b0,%b1,%b2,%b3}, [%r48];\n" \
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%b4,%b5,%b6,%b7}, [%r48+1024];\n"); \
            } \
            ops_sb_puts(&s, \
                "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%fu0,%fu1,%fu2,%fu3},     {%a0,%a1,%a2,%a3}, {%b0,%b1}, {%fu0,%fu1,%fu2,%fu3};\n" \
                "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%fu4,%fu5,%fu6,%fu7},     {%a0,%a1,%a2,%a3}, {%b2,%b3}, {%fu4,%fu5,%fu6,%fu7};\n" \
                "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%fu8,%fu9,%fu10,%fu11},   {%a0,%a1,%a2,%a3}, {%b4,%b5}, {%fu8,%fu9,%fu10,%fu11};\n" \
                "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%fu12,%fu13,%fu14,%fu15}, {%a0,%a1,%a2,%a3}, {%b6,%b7}, {%fu12,%fu13,%fu14,%fu15};\n"); \
        } \
    } while (0)
    ops_sb_puts(&s,
        "$Lk_loop:\n"
        "    setp.ge.u32 %p0, %r39, %r31; @%p0 bra.uni $Lk_last;\n"
        "    cp.async.wait_group 0; bar.sync 0;\n"
        "    cp.async.cg.shared.global [%r40], [%rd4], 16;\n"
        "    cp.async.cg.shared.global [%r41], [%rd5], 16;\n"
        "    cp.async.cg.shared.global [%r42], [%rd6], 16;\n"
        "    cp.async.commit_group;\n"
        "    add.u64 %rd4, %rd4, 64; add.u64 %rd5, %rd5, 64; add.u64 %rd6, %rd6, 64;\n");
    EMIT_FFN_MMA_STAGE();
    ops_sb_puts(&s,
        "    xor.b32 %r37, %r37, 1; xor.b32 %r38, %r38, 1;\n"
        "    shl.b32 %r46, %r37, 12; shl.b32 %r47, %r38, 12;\n"
        "    add.u32 %r43, %r34, %r46; add.u32 %r44, %r35, %r46; add.u32 %r45, %r36, %r46;\n"
        "    add.u32 %r40, %r22, %r47; add.u32 %r41, %r23, %r47; add.u32 %r42, %r24, %r47;\n"
        "    add.u32 %r39, %r39, 1; bra.uni $Lk_loop;\n"
        "$Lk_last:\n"
        "    cp.async.wait_group 0; bar.sync 0;\n");
    EMIT_FFN_MMA_STAGE();
    #undef EMIT_FFN_MMA_STAGE
    for (int i = 0; i < 16; ++i) {
        ops_sb_add(&s,
            "    mul.f32 %%ft0, %%fg%d, 0Fbfb8aa3b; ex2.approx.ftz.f32 %%ft0, %%ft0;\n"
            "    add.f32 %%ft0, %%ft0, 0F3f800000; rcp.approx.ftz.f32 %%ft0, %%ft0;\n"
            "    mul.f32 %%fg%d, %%fg%d, %%ft0; mul.f32 %%fg%d, %%fg%d, %%fu%d;\n",
            i, i, i, i, i, i);
    }
    ops_sb_puts(&s,
        "    shr.u32 %r17, %r28, 2; add.u32 %r19, %r9, %r29; add.u32 %r19, %r19, %r17;\n"
        "    add.u32 %r20, %r19, 8;\n"
        "    and.b32 %r18, %r28, 3; shl.b32 %r18, %r18, 1; add.u32 %r21, %r10, %r30; add.u32 %r21, %r21, %r18;\n"
        "    mad.lo.u32 %r24, %r19, %r1, %r21; mad.wide.u32 %rd8, %r24, 2, %rd3;\n"
        "    mad.lo.u32 %r25, %r20, %r1, %r21; mad.wide.u32 %rd9, %r25, 2, %rd3;\n"
        "    cvt.rn.bf16x2.f32 %pk0, %fg1,  %fg0;  st.global.b32 [%rd8],    %pk0;\n"
        "    cvt.rn.bf16x2.f32 %pk1, %fg5,  %fg4;  st.global.b32 [%rd8+16], %pk1;\n"
        "    cvt.rn.bf16x2.f32 %pk2, %fg9,  %fg8;  st.global.b32 [%rd8+32], %pk2;\n"
        "    cvt.rn.bf16x2.f32 %pk3, %fg13, %fg12; st.global.b32 [%rd8+48], %pk3;\n"
        "    cvt.rn.bf16x2.f32 %pk0, %fg3,  %fg2;  st.global.b32 [%rd9],    %pk0;\n"
        "    cvt.rn.bf16x2.f32 %pk1, %fg7,  %fg6;  st.global.b32 [%rd9+16], %pk1;\n"
        "    cvt.rn.bf16x2.f32 %pk2, %fg11, %fg10; st.global.b32 [%rd9+32], %pk2;\n"
        "    cvt.rn.bf16x2.f32 %pk3, %fg15, %fg14; st.global.b32 [%rd9+48], %pk3;\n"
        "    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

/* ---- Native Blackwell 2-Stage Double-Buffered BF16-I/O MXFP4 MoE (64x64x64) ----
 * Block: 256 threads (8 warps arranged 4M x 2N -> 16M x 32N/warp).
 * SMEM: sh_a[16 KiB] + sh_b[16 KiB] + sh_s[1 KiB] = 33 KiB -> 3 CTAs/SM!
 * Uses hardware cp.async.cg for BF16 activations (zero activation quantization loss,
 * 2x less activation & output bandwidth vs F32!) + native Blackwell cvt.rn.f16x2.e2m1x2
 * -> BF16x2 exact weight decode (all 16 E2M1 levels are bit-exact in BF16!) + BF16 MMA
 * with 2-stage SMEM double-buffering (only ONE bar.sync per K-stage!). */
static void emit_e2m1_w4_to_bf16_sh(struct ops_sb *s, const char *wreg, const char *dst_reg) {
    ops_sb_add(s,
        "    mov.b32 {%%q0,%%q1,%%q2,%%q3}, %s;\n"
        "    cvt.rn.f16x2.e2m1x2 %%d0, %%q0; mov.b32 {%%h0,%%h1}, %%d0; cvt.f32.f16 %%x0, %%h0; cvt.f32.f16 %%x1, %%h1; cvt.rn.bf16x2.f32 %%d0, %%x1, %%x0;\n"
        "    cvt.rn.f16x2.e2m1x2 %%d1, %%q1; mov.b32 {%%h0,%%h1}, %%d1; cvt.f32.f16 %%x0, %%h0; cvt.f32.f16 %%x1, %%h1; cvt.rn.bf16x2.f32 %%d1, %%x1, %%x0;\n"
        "    cvt.rn.f16x2.e2m1x2 %%d2, %%q2; mov.b32 {%%h0,%%h1}, %%d2; cvt.f32.f16 %%x0, %%h0; cvt.f32.f16 %%x1, %%h1; cvt.rn.bf16x2.f32 %%d2, %%x1, %%x0;\n"
        "    cvt.rn.f16x2.e2m1x2 %%d3, %%q3; mov.b32 {%%h0,%%h1}, %%d3; cvt.f32.f16 %%x0, %%h0; cvt.f32.f16 %%x1, %%h1; cvt.rn.bf16x2.f32 %%d3, %%x1, %%x0;\n"
        "    st.shared.v4.b32 [%s], {%%d0,%%d1,%%d2,%%d3};\n",
        wreg, dst_reg);
}

static char *gen_nv_fast_moe_mxfp4_bf16_mma(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_nv_fast_moe_mxfp4_bf16_mma", 56u, 256u);
    ops_sb_puts(&s,
        "    .shared .align 128 .b8 sh_a[16384];\n"
        "    .shared .align 128 .b8 sh_b[16384];\n"
        "    .shared .align 16  .b8 sh_s[1024];\n"
        "    .reg .pred %p<8>;\n"
        "    .reg .b8   %q<4>;\n"
        "    .reg .b16  %h<2>;\n"
        "    .reg .b32  %a<4>, %b<8>, %w<2>, %pw<2>, %d<4>, %pk<4>;\n"
        "    .reg .u32  %r<58>;\n"
        "    .reg .u64  %rd<16>;\n"
        "    .reg .f32  %f<16>, %t<16>, %x<2>, %sc<8>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* x (bf16) */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* wq (u8) */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* ws (u8) */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* off */
        "    ld.param.u64 %rd4, [ka+32];\n"  /* y (bf16) */
        "    ld.param.u32 %r0,  [ka+44];\n"  /* N (multiple of 64) */
        "    ld.param.u32 %r1,  [ka+48];\n"  /* K (multiple of 64) */
        "    mov.u32 %r2, %ctaid.y;\n"
        "    mad.wide.u32 %rd5, %r2, 4, %rd3;\n"
        "    ld.global.u32 %r3, [%rd5]; ld.global.u32 %r4, [%rd5+4];\n"
        "    setp.ge.u32 %p0, %r3, %r4; @%p0 bra.uni $Ldone;\n"
        "    mov.u32 %r5, %tid.x; shr.u32 %r6, %r5, 5; and.b32 %r7, %r5, 31;\n"
        "    shr.u32 %r44, %r6, 1; and.b32 %r45, %r6, 1;\n"
        "    shl.b32 %r46, %r44, 4; shl.b32 %r32, %r45, 5;\n"
        "    mov.u32 %r8, %ctaid.x; shl.b32 %r8, %r8, 6;\n"
        "    shr.u32 %r9, %r1, 5; shr.u32 %r40, %r1, 6;\n"
        "    mul.wide.u32 %rd6, %r2, %r0; cvt.u64.u32 %rd7, %r8; add.u64 %rd6, %rd6, %rd7;\n"
        "    cvt.u64.u32 %rd8, %r9; mul.lo.u64 %rd6, %rd6, %rd8;\n"
        "    add.u64 %rd9, %rd2, %rd6;\n"
        "    shl.b64 %rd10, %rd6, 4; add.u64 %rd10, %rd1, %rd10;\n"
        "    shr.u32 %r10, %r5, 2; and.b32 %r11, %r5, 3;\n"
        "    shr.u32 %r18, %r11, 1; and.b32 %r19, %r11, 1;\n"
        "    setp.eq.u32 %p6, %r19, 0;\n"
        "    shl.b32 %r12, %r11, 1; and.b32 %r13, %r10, 7; xor.b32 %r14, %r12, %r13;\n"
        "    shl.b32 %r15, %r10, 7; shl.b32 %r20, %r14, 4; add.u32 %r21, %r15, %r20;\n"
        "    xor.b32 %r22, %r14, 1; shl.b32 %r22, %r22, 4; add.u32 %r23, %r15, %r22;\n"
        "    mov.u32 %r16, sh_a; add.u32 %r16, %r16, %r21;\n" /* wr_a0 base */
        "    mov.u32 %r17, sh_a; add.u32 %r17, %r17, %r23;\n" /* wr_a1 base */
        "    mov.u32 %r25, sh_b; add.u32 %r25, %r25, %r21;\n" /* wr_b0 base */
        "    mov.u32 %r26, sh_b; add.u32 %r26, %r26, %r23;\n" /* wr_b1 base */
        "    shl.b32 %r22, %r18, 8; shl.b32 %r23, %r10, 2; add.u32 %r22, %r22, %r23;\n"
        "    mov.u32 %r43, sh_s; add.u32 %r43, %r43, %r22;\n" /* wr_s base */
        "    mul.wide.u32 %rd11, %r10, %r9; cvt.u64.u32 %rd7, %r18; add.u64 %rd11, %rd11, %rd7;\n"
        "    add.u64 %rd12, %rd9, %rd11;\n"
        "    shl.b64 %rd11, %rd11, 4; shl.b32 %r22, %r19, 3; cvt.u64.u32 %rd7, %r22;\n"
        "    add.u64 %rd11, %rd11, %rd7; add.u64 %rd11, %rd10, %rd11;\n"
        "    and.b32 %r28, %r7, 15; add.u32 %r28, %r46, %r28;\n"
        "    shr.u32 %r29, %r7, 4; and.b32 %r30, %r28, 7; xor.b32 %r29, %r29, %r30;\n"
        "    shl.b32 %r28, %r28, 7; shl.b32 %r29, %r29, 4; add.u32 %r28, %r28, %r29;\n"
        "    mov.u32 %r31, sh_a; add.u32 %r31, %r31, %r28;\n" /* rd_a base */
        "    and.b32 %r28, %r7, 7; shr.u32 %r29, %r7, 4; shl.b32 %r29, %r29, 3;\n"
        "    add.u32 %r28, %r28, %r29; add.u32 %r28, %r32, %r28;\n"
        "    shr.u32 %r29, %r7, 3; and.b32 %r29, %r29, 1;\n"
        "    and.b32 %r30, %r28, 7; xor.b32 %r29, %r29, %r30;\n"
        "    shl.b32 %r28, %r28, 7; shl.b32 %r29, %r29, 4; add.u32 %r28, %r28, %r29;\n"
        "    mov.u32 %r33, sh_b; add.u32 %r33, %r33, %r28;\n" /* rd_b base */
        "    and.b32 %r34, %r7, 3; shl.b32 %r34, %r34, 1; add.u32 %r34, %r32, %r34;\n"
        "    shl.b32 %r35, %r34, 2; mov.u32 %r36, sh_s; add.u32 %r36, %r36, %r35;\n" /* rd_s base */
        "    mov.u32 %r37, %r3;\n");
    ops_sb_puts(&s,
        "$Lm_loop:\n"
        "    setp.ge.u32 %p0, %r37, %r4; @%p0 bra.uni $Ldone;\n"
        "    add.u32 %r28, %r37, %r46; setp.lt.u32 %p5, %r28, %r4;\n"
        "    add.u32 %r28, %r37, %r10; setp.lt.u32 %p1, %r28, %r4;\n"
        "    mul.wide.u32 %rd13, %r28, %r1; shl.b32 %r29, %r11, 4; cvt.u64.u32 %rd7, %r29;\n"
        "    add.u64 %rd13, %rd13, %rd7; shl.b64 %rd13, %rd13, 1; add.u64 %rd13, %rd0, %rd13;\n"
        "    mov.u64 %rd14, %rd11; mov.u64 %rd15, %rd12;\n"
        "    mov.f32 %f0,  0F00000000; mov.f32 %f1,  0F00000000; mov.f32 %f2,  0F00000000; mov.f32 %f3,  0F00000000;\n"
        "    mov.f32 %f4,  0F00000000; mov.f32 %f5,  0F00000000; mov.f32 %f6,  0F00000000; mov.f32 %f7,  0F00000000;\n"
        "    mov.f32 %f8,  0F00000000; mov.f32 %f9,  0F00000000; mov.f32 %f10, 0F00000000; mov.f32 %f11, 0F00000000;\n"
        "    mov.f32 %f12, 0F00000000; mov.f32 %f13, 0F00000000; mov.f32 %f14, 0F00000000; mov.f32 %f15, 0F00000000;\n"
        "    /* Prologue: stage 0 -> slot 0 */\n"
        "    @%p1 cp.async.cg.shared.global [%r16], [%rd13],    16;\n"
        "    @%p1 cp.async.cg.shared.global [%r17], [%rd13+16], 16;\n"
        "    cp.async.commit_group;\n"
        "    add.u64 %rd13, %rd13, 128;\n"
        "    ld.global.cs.v2.b32 {%w0,%w1}, [%rd14];\n"
        "    @%p6 ld.global.cs.u8 %r39, [%rd15];\n"
        "    add.u64 %rd14, %rd14, 32; add.u64 %rd15, %rd15, 2;\n"
        "    @!%p6 bra $Lp_nows;\n"
        "    shl.b32 %r29, %r39, 23; st.shared.u32 [%r43], %r29;\n"
        "$Lp_nows:\n");
    emit_e2m1_w4_to_bf16_sh(&s, "%w0", "%r25");
    emit_e2m1_w4_to_bf16_sh(&s, "%w1", "%r26");
    ops_sb_puts(&s,
        "    cp.async.wait_group 0; bar.sync 0;\n"
        "    mov.u32 %r41, 0; mov.u32 %r42, 1; mov.u32 %r38, 0;\n"
        "    add.u32 %r50, %r16, 8192; add.u32 %r51, %r17, 8192;\n"
        "    add.u32 %r52, %r25, 8192; add.u32 %r53, %r26, 8192; add.u32 %r54, %r43, 512;\n"
        "    mov.u32 %r55, %r31; mov.u32 %r56, %r33; mov.u32 %r57, %r36;\n"
        "$Lk_loop:\n"
        "    add.u32 %r30, %r38, 1; setp.lt.u32 %p2, %r30, %r40;\n"
        "    @!%p2 bra.uni $Lno_pf;\n"
        "    @%p1 cp.async.cg.shared.global [%r50], [%rd13],    16;\n"
        "    @%p1 cp.async.cg.shared.global [%r51], [%rd13+16], 16;\n"
        "    cp.async.commit_group;\n"
        "    add.u64 %rd13, %rd13, 128;\n"
        "    ld.global.cs.v2.b32 {%pw0,%pw1}, [%rd14];\n"
        "    @%p6 ld.global.cs.u8 %r39, [%rd15];\n"
        "    add.u64 %rd14, %rd14, 32; add.u64 %rd15, %rd15, 2;\n"
        "$Lno_pf:\n"
        "    @!%p5 bra.uni $Lskip_mma;\n");
    for (int blk = 0; blk < 2; ++blk) {
        unsigned x0 = (unsigned)(blk * 64), x1 = x0 + 32u, sb = (unsigned)(blk * 256);
        ops_sb_puts(&s,
            "    mov.f32 %t0,  0F00000000; mov.f32 %t1,  0F00000000; mov.f32 %t2,  0F00000000; mov.f32 %t3,  0F00000000;\n"
            "    mov.f32 %t4,  0F00000000; mov.f32 %t5,  0F00000000; mov.f32 %t6,  0F00000000; mov.f32 %t7,  0F00000000;\n"
            "    mov.f32 %t8,  0F00000000; mov.f32 %t9,  0F00000000; mov.f32 %t10, 0F00000000; mov.f32 %t11, 0F00000000;\n"
            "    mov.f32 %t12, 0F00000000; mov.f32 %t13, 0F00000000; mov.f32 %t14, 0F00000000; mov.f32 %t15, 0F00000000;\n");
        for (int ks = 0; ks < 2; ++ks) {
            unsigned xo = ks == 0 ? x0 : x1;
            if (xo == 0u) {
                ops_sb_puts(&s,
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%a0,%a1,%a2,%a3}, [%r55];\n"
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%b0,%b1,%b2,%b3}, [%r56];\n"
                    "    add.u32 %r47, %r56, 2048;\n"
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%b4,%b5,%b6,%b7}, [%r47];\n");
            } else {
                ops_sb_add(&s,
                    "    xor.b32 %%r29, %%r55, %u; xor.b32 %%r30, %%r56, %u; add.u32 %%r47, %%r30, 2048;\n"
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%%a0,%%a1,%%a2,%%a3}, [%%r29];\n"
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%%b0,%%b1,%%b2,%%b3}, [%%r30];\n"
                    "    ldmatrix.sync.aligned.m8n8.x4.shared.b16 {%%b4,%%b5,%%b6,%%b7}, [%%r47];\n", xo, xo);
            }
            ops_sb_puts(&s,
                "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%t0,%t1,%t2,%t3},     {%a0,%a1,%a2,%a3}, {%b0,%b1}, {%t0,%t1,%t2,%t3};\n"
                "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%t4,%t5,%t6,%t7},     {%a0,%a1,%a2,%a3}, {%b2,%b3}, {%t4,%t5,%t6,%t7};\n"
                "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%t8,%t9,%t10,%t11},   {%a0,%a1,%a2,%a3}, {%b4,%b5}, {%t8,%t9,%t10,%t11};\n"
                "    mma.sync.aligned.m16n8k16.row.col.f32.bf16.bf16.f32 {%t12,%t13,%t14,%t15}, {%a0,%a1,%a2,%a3}, {%b6,%b7}, {%t12,%t13,%t14,%t15};\n");
        }
        ops_sb_add(&s,
            "    ld.shared.f32 %%sc0, [%%r57+%u]; ld.shared.f32 %%sc1, [%%r57+%u];\n"
            "    ld.shared.f32 %%sc2, [%%r57+%u]; ld.shared.f32 %%sc3, [%%r57+%u];\n"
            "    ld.shared.f32 %%sc4, [%%r57+%u]; ld.shared.f32 %%sc5, [%%r57+%u];\n"
            "    ld.shared.f32 %%sc6, [%%r57+%u]; ld.shared.f32 %%sc7, [%%r57+%u];\n",
            sb, sb + 4u, sb + 32u, sb + 36u, sb + 64u, sb + 68u, sb + 96u, sb + 100u);
        ops_sb_puts(&s,
            "    fma.rn.f32 %f0,  %t0,  %sc0, %f0;  fma.rn.f32 %f1,  %t1,  %sc1, %f1;\n"
            "    fma.rn.f32 %f2,  %t2,  %sc0, %f2;  fma.rn.f32 %f3,  %t3,  %sc1, %f3;\n"
            "    fma.rn.f32 %f4,  %t4,  %sc2, %f4;  fma.rn.f32 %f5,  %t5,  %sc3, %f5;\n"
            "    fma.rn.f32 %f6,  %t6,  %sc2, %f6;  fma.rn.f32 %f7,  %t7,  %sc3, %f7;\n"
            "    fma.rn.f32 %f8,  %t8,  %sc4, %f8;  fma.rn.f32 %f9,  %t9,  %sc5, %f9;\n"
            "    fma.rn.f32 %f10, %t10, %sc4, %f10; fma.rn.f32 %f11, %t11, %sc5, %f11;\n"
            "    fma.rn.f32 %f12, %t12, %sc6, %f12; fma.rn.f32 %f13, %t13, %sc7, %f13;\n"
            "    fma.rn.f32 %f14, %t14, %sc6, %f14; fma.rn.f32 %f15, %t15, %sc7, %f15;\n");
    }
    ops_sb_puts(&s,
        "$Lskip_mma:\n"
        "    @!%p2 bra.uni $Lk_done;\n"
        "    @!%p6 bra $Lno_ws;\n"
        "    shl.b32 %r29, %r39, 23; st.shared.u32 [%r54], %r29;\n"
        "$Lno_ws:\n");
    emit_e2m1_w4_to_bf16_sh(&s, "%pw0", "%r52");
    emit_e2m1_w4_to_bf16_sh(&s, "%pw1", "%r53");
    ops_sb_puts(&s,
        "    cp.async.wait_group 0; bar.sync 0;\n"
        "    xor.b32 %r41, %r41, 1; xor.b32 %r42, %r42, 1;\n"
        "    shl.b32 %r48, %r41, 13; shl.b32 %r49, %r41, 9;\n"
        "    add.u32 %r55, %r31, %r48; add.u32 %r56, %r33, %r48; add.u32 %r57, %r36, %r49;\n"
        "    shl.b32 %r48, %r42, 13; shl.b32 %r49, %r42, 9;\n"
        "    add.u32 %r50, %r16, %r48; add.u32 %r51, %r17, %r48;\n"
        "    add.u32 %r52, %r25, %r48; add.u32 %r53, %r26, %r48; add.u32 %r54, %r43, %r49;\n"
        "    add.u32 %r38, %r38, 1; bra.uni $Lk_loop;\n"
        "$Lk_done:\n"
        "    @!%p5 bra.uni $Lskip_ep;\n"
        "    shr.u32 %r28, %r7, 2; add.u32 %r28, %r28, %r46; add.u32 %r28, %r37, %r28;\n"
        "    add.u32 %r29, %r28, 8;\n"
        "    add.u32 %r30, %r8, %r34;\n"
        "    setp.lt.u32 %p3, %r28, %r4; @!%p3 bra $Lsr0;\n"
        "    mul.wide.u32 %rd7, %r28, %r0; cvt.u64.u32 %rd8, %r30; add.u64 %rd7, %rd7, %rd8;\n"
        "    shl.b64 %rd7, %rd7, 1; add.u64 %rd7, %rd4, %rd7;\n"
        "    cvt.rn.bf16x2.f32 %pk0, %f1,  %f0;  st.global.b32 [%rd7],    %pk0;\n"
        "    cvt.rn.bf16x2.f32 %pk1, %f5,  %f4;  st.global.b32 [%rd7+16], %pk1;\n"
        "    cvt.rn.bf16x2.f32 %pk2, %f9,  %f8;  st.global.b32 [%rd7+32], %pk2;\n"
        "    cvt.rn.bf16x2.f32 %pk3, %f13, %f12; st.global.b32 [%rd7+48], %pk3;\n"
        "$Lsr0:\n"
        "    setp.lt.u32 %p4, %r29, %r4; @!%p4 bra $Lskip_ep;\n"
        "    mul.wide.u32 %rd7, %r29, %r0; cvt.u64.u32 %rd8, %r30; add.u64 %rd7, %rd7, %rd8;\n"
        "    shl.b64 %rd7, %rd7, 1; add.u64 %rd7, %rd4, %rd7;\n"
        "    cvt.rn.bf16x2.f32 %pk0, %f3,  %f2;  st.global.b32 [%rd7],    %pk0;\n"
        "    cvt.rn.bf16x2.f32 %pk1, %f7,  %f6;  st.global.b32 [%rd7+16], %pk1;\n"
        "    cvt.rn.bf16x2.f32 %pk2, %f11, %f10; st.global.b32 [%rd7+32], %pk2;\n"
        "    cvt.rn.bf16x2.f32 %pk3, %f15, %f14; st.global.b32 [%rd7+48], %pk3;\n"
        "$Lskip_ep:\n"
        "    bar.sync 0; add.u32 %r37, %r37, 64; bra.uni $Lm_loop;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

const char *ops_nv_fast_kernel_src(enum kiln_nv_fast_kid fkid, char **owned_out) {
    *owned_out = NULL;
    char *s = NULL;
    switch (fkid) {
    case NV_FAST_BF16_128x128:         s = gen_nv_fast_mma_gemm("ops_nv_bf16_128x128",    128, 0, 0); break;
    case NV_FAST_BF16_64x128:          s = gen_nv_fast_mma_gemm("ops_nv_bf16_64x128",      64, 0, 0); break;
    case NV_FAST_BF16_128x128_SK:      s = gen_nv_fast_mma_gemm("ops_nv_bf16_128x128_sk", 128, 0, 1); break;
    case NV_FAST_BF16_SMALL_M:         s = gen_nv_fast_bf16_small_m(); break;
    case NV_FAST_FP8_128x128:          s = gen_nv_fast_mma_gemm("ops_nv_fp8_128x128",     128, 1, 0); break;
    case NV_FAST_FP8_64x128:           s = gen_nv_fast_mma_gemm("ops_nv_fp8_64x128",       64, 1, 0); break;
    case NV_FAST_FP8_128x128_SK:       s = gen_nv_fast_mma_gemm("ops_nv_fp8_128x128_sk",  128, 1, 1); break;
    case NV_FAST_FP8_SMALL_M:          s = gen_nv_fast_fp8_small_m(); break;
    case NV_FAST_SPLITK_REDUCE:        s = gen_nv_fast_splitk_reduce(); break;
    case NV_FAST_FA_FWD_MMA_D128:      s = gen_nv_fast_fa_fwd_mma_d128(); break;
    case NV_FAST_DECODE_GQA_GRP_S1:    s = gen_nv_fast_decode_gqa_grp(0); break;
    case NV_FAST_DECODE_GQA_GRP_S2:    s = gen_nv_fast_decode_gqa_grp(1); break;
    case NV_FAST_DECODE_GQA_BATCH_S1:  s = gen_nv_fast_decode_gqa_batch(0); break;
    case NV_FAST_DECODE_GQA_BATCH_S2:  s = gen_nv_fast_decode_gqa_batch(1); break;
    case NV_FAST_RMSNORM_BF16:         s = gen_nv_fast_rmsnorm_bf16(); break;
    case NV_FAST_SWIGLU_BF16:          s = gen_nv_fast_swiglu_bf16(); break;
    case NV_FAST_FUSED_FFN_BF16_SMALL_M: s = gen_nv_fast_fused_ffn_bf16_sm(); break;
    case NV_FAST_FUSED_FFN_BF16_MMA:   s = gen_nv_fast_fused_ffn_bf16_mma(); break;
    case NV_FAST_MOE_BF16_MMA:         s = gen_nv_fast_moe_bf16_mma(); break;
    case NV_FAST_MOE_BF16_MMA_M64:     s = gen_nv_fast_moe_bf16_mma_m64(); break;
    case NV_FAST_MOE_MXFP4_MMA:        s = gen_nv_fast_moe_mxfp4_mma(); break;
    case NV_FAST_MOE_MXFP4_BF16_MMA:   s = gen_nv_fast_moe_mxfp4_bf16_mma(); break;
    default: return NULL;
    }
    *owned_out = s;
    return s;
}
