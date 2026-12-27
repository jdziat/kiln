/* SPDX-License-Identifier: MIT */
/* Shared PTX 8.8 (sm_121a) codegen helpers for NVIDIA Blackwell libkiln_ops.
 * Pure ISO C11, zero external tools. */
#ifndef KILN_OPS_NV_COMMON_H
#define KILN_OPS_NV_COMMON_H

#include "ops_internal.h"

/* Emit standard PTX 8.8 header targeting DGX Spark Blackwell sm_121a. */
static inline void ops_nv_ptx_header(struct ops_sb *s, const char *name,
                                     unsigned ka_bytes, unsigned max_threads) {
    ops_sb_add(s,
        "// kiln Blackwell sm_121a PTX kernel\n"
        ".version 8.8\n"
        ".target sm_121a\n"
        ".address_size 64\n\n"
        ".visible .entry %s(.param .align 8 .b8 ka[%u])\n"
        ".maxntid %u, 1, 1\n"
        "{\n",
        name, ka_bytes, max_threads);
}

/* Emit a 64-thread (2-warp) workgroup sum reduction on f32 register `freg`.
 * Requires `.shared .align 4 .b8 _red[8];` declared in kernel and scratch
 * regs `%r_rt0, %r_rt1, %r_rt2, %f_rt0, %p_rt0`. Result is broadcast to all 64 lanes. */
static inline void ops_nv_emit_wg64_sum_f32(struct ops_sb *s, const char *freg,
                                            const char *lbl) {
    ops_sb_add(s,
        "    mov.b32 %%r_rt0, %s;\n"
        "    shfl.sync.bfly.b32 %%r_rt1, %%r_rt0, 16, 0x1f, 0xffffffff;\n"
        "    mov.b32 %%f_rt0, %%r_rt1; add.f32 %s, %s, %%f_rt0;\n"
        "    mov.b32 %%r_rt0, %s;\n"
        "    shfl.sync.bfly.b32 %%r_rt1, %%r_rt0, 8, 0x1f, 0xffffffff;\n"
        "    mov.b32 %%f_rt0, %%r_rt1; add.f32 %s, %s, %%f_rt0;\n"
        "    mov.b32 %%r_rt0, %s;\n"
        "    shfl.sync.bfly.b32 %%r_rt1, %%r_rt0, 4, 0x1f, 0xffffffff;\n"
        "    mov.b32 %%f_rt0, %%r_rt1; add.f32 %s, %s, %%f_rt0;\n"
        "    mov.b32 %%r_rt0, %s;\n"
        "    shfl.sync.bfly.b32 %%r_rt1, %%r_rt0, 2, 0x1f, 0xffffffff;\n"
        "    mov.b32 %%f_rt0, %%r_rt1; add.f32 %s, %s, %%f_rt0;\n"
        "    mov.b32 %%r_rt0, %s;\n"
        "    shfl.sync.bfly.b32 %%r_rt1, %%r_rt0, 1, 0x1f, 0xffffffff;\n"
        "    mov.b32 %%f_rt0, %%r_rt1; add.f32 %s, %s, %%f_rt0;\n"
        "    mov.u32 %%r_rt0, %%tid.x;\n"
        "    setp.eq.u32 %%p_rt0, %%r_rt0, 0;\n"
        "    @%%p_rt0 st.shared.f32 [_red+0], %s;\n"
        "    setp.eq.u32 %%p_rt0, %%r_rt0, 32;\n"
        "    @%%p_rt0 st.shared.f32 [_red+4], %s;\n"
        "    bar.sync 0;\n"
        "    ld.shared.f32 %s, [_red+0];\n"
        "    ld.shared.f32 %%f_rt0, [_red+4];\n"
        "    add.f32 %s, %s, %%f_rt0;\n"
        "    bar.sync 0;\n",
        freg, freg, freg, freg, freg, freg, freg, freg, freg,
        freg, freg, freg, freg, freg, freg,
        freg, freg, freg, freg, freg);
    (void)lbl;
}

/* Emit a 64-thread (2-warp) workgroup max reduction on f32 register `freg`. */
static inline void ops_nv_emit_wg64_max_f32(struct ops_sb *s, const char *freg,
                                            const char *lbl) {
    ops_sb_add(s,
        "    mov.b32 %%r_rt0, %s;\n"
        "    shfl.sync.bfly.b32 %%r_rt1, %%r_rt0, 16, 0x1f, 0xffffffff;\n"
        "    mov.b32 %%f_rt0, %%r_rt1; max.f32 %s, %s, %%f_rt0;\n"
        "    mov.b32 %%r_rt0, %s;\n"
        "    shfl.sync.bfly.b32 %%r_rt1, %%r_rt0, 8, 0x1f, 0xffffffff;\n"
        "    mov.b32 %%f_rt0, %%r_rt1; max.f32 %s, %s, %%f_rt0;\n"
        "    mov.b32 %%r_rt0, %s;\n"
        "    shfl.sync.bfly.b32 %%r_rt1, %%r_rt0, 4, 0x1f, 0xffffffff;\n"
        "    mov.b32 %%f_rt0, %%r_rt1; max.f32 %s, %s, %%f_rt0;\n"
        "    mov.b32 %%r_rt0, %s;\n"
        "    shfl.sync.bfly.b32 %%r_rt1, %%r_rt0, 2, 0x1f, 0xffffffff;\n"
        "    mov.b32 %%f_rt0, %%r_rt1; max.f32 %s, %s, %%f_rt0;\n"
        "    mov.b32 %%r_rt0, %s;\n"
        "    shfl.sync.bfly.b32 %%r_rt1, %%r_rt0, 1, 0x1f, 0xffffffff;\n"
        "    mov.b32 %%f_rt0, %%r_rt1; max.f32 %s, %s, %%f_rt0;\n"
        "    mov.u32 %%r_rt0, %%tid.x;\n"
        "    setp.eq.u32 %%p_rt0, %%r_rt0, 0;\n"
        "    @%%p_rt0 st.shared.f32 [_red+0], %s;\n"
        "    setp.eq.u32 %%p_rt0, %%r_rt0, 32;\n"
        "    @%%p_rt0 st.shared.f32 [_red+4], %s;\n"
        "    bar.sync 0;\n"
        "    ld.shared.f32 %s, [_red+0];\n"
        "    ld.shared.f32 %%f_rt0, [_red+4];\n"
        "    max.f32 %s, %s, %%f_rt0;\n"
        "    bar.sync 0;\n",
        freg, freg, freg, freg, freg, freg, freg, freg, freg,
        freg, freg, freg, freg, freg, freg,
        freg, freg, freg, freg, freg);
    (void)lbl;
}

/* Exact 64-bit SplitMix64 counter RNG matching kiln_opt_sr_rand() bit-for-bit!
 * Inputs: key64 (u64), idx64 (u64). Output: out32 (u32). Scratch: %rd_rt0, %rd_rt1. */
static inline void ops_nv_emit_splitmix64_u32(struct ops_sb *s,
                                              const char *key64,
                                              const char *idx64,
                                              const char *out32) {
    ops_sb_add(s,
        "    mul.lo.u64 %%rd_rt0, %s, 0x9E3779B97F4A7C15U;\n"
        "    add.u64 %%rd_rt0, %%rd_rt0, %s;\n"
        "    shr.u64 %%rd_rt1, %%rd_rt0, 30;\n"
        "    xor.b64 %%rd_rt0, %%rd_rt0, %%rd_rt1;\n"
        "    mul.lo.u64 %%rd_rt0, %%rd_rt0, 0xBF58476D1CE4E5B9U;\n"
        "    shr.u64 %%rd_rt1, %%rd_rt0, 27;\n"
        "    xor.b64 %%rd_rt0, %%rd_rt0, %%rd_rt1;\n"
        "    mul.lo.u64 %%rd_rt0, %%rd_rt0, 0x94D049BB133111EBU;\n"
        "    shr.u64 %%rd_rt1, %%rd_rt0, 31;\n"
        "    xor.b64 %%rd_rt0, %%rd_rt0, %%rd_rt1;\n"
        "    shr.u64 %%rd_rt0, %%rd_rt0, 32;\n"
        "    cvt.u32.u64 %s, %%rd_rt0;\n",
        idx64, key64, out32);
}

/* Decode FP8 E4M3FNUZ byte in u32 `in_u32` -> f32 `out_f32`.
 * Scratch: %r_rt0, %r_rt1, %r_rt2, %f_rt0, %p_rt0. */
static inline void ops_nv_emit_decode_fp8_e4m3fnuz(struct ops_sb *s,
                                                   const char *in_u32,
                                                   const char *out_f32) {
    ops_sb_add(s,
        "    and.b32 %%r_rt0, %s, 0x7f;\n"
        "    shr.u32 %%r_rt1, %%r_rt0, 3;\n"          /* exp */
        "    and.b32 %%r_rt2, %%r_rt0, 7;\n"          /* man */
        "    add.u32 %%r_rt0, %%r_rt1, 119;\n"
        "    shl.b32 %%r_rt0, %%r_rt0, 23;\n"
        "    shl.b32 %%r_rt2, %%r_rt2, 20;\n"
        "    or.b32 %%r_rt0, %%r_rt0, %%r_rt2;\n"     /* normal bits */
        "    and.b32 %%r_rt2, %s, 7;\n"
        "    cvt.rn.f32.u32 %%f_rt0, %%r_rt2;\n"
        "    mul.f32 %%f_rt0, %%f_rt0, 0F3a800000;\n" /* man * 2^-10 */
        "    mov.b32 %%r_rt2, %%f_rt0;\n"
        "    setp.eq.u32 %%p_rt0, %%r_rt1, 0;\n"
        "    selp.b32 %%r_rt0, %%r_rt2, %%r_rt0, %%p_rt0;\n"
        "    and.b32 %%r_rt1, %s, 0x80;\n"
        "    shl.b32 %%r_rt1, %%r_rt1, 24;\n"
        "    or.b32 %%r_rt0, %%r_rt0, %%r_rt1;\n"
        "    and.b32 %%r_rt1, %s, 0x7f;\n"
        "    setp.eq.u32 %%p_rt0, %%r_rt1, 0;\n"
        "    selp.b32 %%r_rt0, 0, %%r_rt0, %%p_rt0;\n"
        "    mov.b32 %s, %%r_rt0;\n",
        in_u32, in_u32, in_u32, in_u32, out_f32);
}

/* Emit SiLU (epi==2) or ReLU^2 (epi==3) epilogue on f32 `fval` using u32 `epi`. */
static inline void ops_nv_emit_epilogue(struct ops_sb *s, const char *fval,
                                        const char *epi_u32, const char *lbl) {
    ops_sb_add(s,
        "    setp.eq.u32 %%p_rt0, %s, 2;\n"
        "    @!%%p_rt0 bra $L%s_r2;\n"
        "    mul.f32 %%f_rt0, %s, 0Fbfb8aa3b;\n"
        "    ex2.approx.f32 %%f_rt0, %%f_rt0;\n"
        "    add.f32 %%f_rt0, %%f_rt0, 0F3f800000;\n"
        "    rcp.approx.f32 %%f_rt0, %%f_rt0;\n"
        "    mul.f32 %s, %s, %%f_rt0;\n"
        "    bra $L%s_ed;\n"
        "$L%s_r2:\n"
        "    setp.eq.u32 %%p_rt0, %s, 3;\n"
        "    @!%%p_rt0 bra $L%s_ed;\n"
        "    max.f32 %s, %s, 0F00000000;\n"
        "    mul.f32 %s, %s, %s;\n"
        "$L%s_ed:\n",
        epi_u32, lbl, fval, fval, fval, lbl,
        lbl, epi_u32, lbl, fval, fval, fval, fval, fval, lbl);
}

/* Per-module NVIDIA Blackwell PTX 8.8 kernel generators */
const char *ops_nv_gemm_kernel_src(enum kiln_ops_kid kid, char **owned_out);
const char *ops_nv_loss_kernel_src(enum kiln_ops_kid kid, char **owned_out);
const char *ops_nv_attn_norm_kernel_src(enum kiln_ops_kid kid, char **owned_out);
const char *ops_nv_opt_kernel_src(enum kiln_ops_kid kid, char **owned_out);
const char *ops_nv_qat_rlvr_kernel_src(enum kiln_ops_kid kid, char **owned_out);
const char *ops_nv_v3_advanced_kernel_src(enum kiln_ops_kid kid, char **owned_out);
const char *ops_nv_kv_compress_kernel_src(enum kiln_ops_kid kid, char **owned_out);
const char *ops_nv_fast_kernel_src(enum kiln_nv_fast_kid fkid, char **owned_out);

#endif /* KILN_OPS_NV_COMMON_H */
