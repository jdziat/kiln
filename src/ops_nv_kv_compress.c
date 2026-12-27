/* SPDX-License-Identifier: MIT */
/* libkiln_ops NVIDIA Blackwell (sm_121a) PTX 8.8 Module 7:
 * Extreme Compressed KV-Cache Kernels:
 *   - ops_kv_tq_qjl_pack   / ops_kv_tq_qjl_decode  (TurboQuant/PolarQuant + 1-bit QJL)
 *   - ops_kv_oscar_pack    / ops_kv_oscar_decode   (OSCAR ICLR 2026 INT2 + exact sink/recent)
 *   - ops_kv_2kb_encode    / ops_kv_2kb_decode     (2KB Token / KVBits cyclic INT4 code-space) */
#include "ops_nv_common.h"

#include <stdlib.h>

/* Emit in-place shared-memory FWHT over `d` floats at `sh_name` using 64 threads. */
static void emit_nv_fwht64(struct ops_sb *s, const char *sh_name, const char *r_d,
                           const char *pfx) {
    ops_sb_add(s,
        "    mov.u32 %%r_fw0, 1;\n"
        "    shr.u32 %%r_fw1, %s, 1;\n"
        "$L%s_len:\n"
        "    setp.ge.u32 %%p_fw0, %%r_fw0, %s;\n"
        "    @%%p_fw0 bra.uni $L%s_dn;\n"
        "    sub.u32 %%r_fw2, %%r_fw0, 1;\n"
        "    mov.u32 %%r_fw3, %%tid.x;\n"
        "$L%s_p:\n"
        "    setp.ge.u32 %%p_fw0, %%r_fw3, %%r_fw1;\n"
        "    @%%p_fw0 bra $L%s_pdn;\n"
        "    and.b32 %%r_fw4, %%r_fw3, %%r_fw2;\n"
        "    sub.u32 %%r_fw5, %%r_fw3, %%r_fw4;\n"
        "    shl.b32 %%r_fw5, %%r_fw5, 1;\n"
        "    add.u32 %%r_fw4, %%r_fw5, %%r_fw4;\n"
        "    add.u32 %%r_fw5, %%r_fw4, %%r_fw0;\n"
        "    shl.b32 %%r_fw4, %%r_fw4, 2;\n"
        "    shl.b32 %%r_fw5, %%r_fw5, 2;\n"
        "    mov.u64 %%rd_fw0, %s;\n"
        "    cvt.u64.u32 %%rd_fw1, %%r_fw4; add.u64 %%rd_fw1, %%rd_fw0, %%rd_fw1;\n"
        "    cvt.u64.u32 %%rd_fw2, %%r_fw5; add.u64 %%rd_fw2, %%rd_fw0, %%rd_fw2;\n"
        "    ld.shared.f32 %%f_fw0, [%%rd_fw1];\n"
        "    ld.shared.f32 %%f_fw1, [%%rd_fw2];\n"
        "    add.f32 %%f_fw2, %%f_fw0, %%f_fw1;\n"
        "    sub.f32 %%f_fw1, %%f_fw0, %%f_fw1;\n"
        "    st.shared.f32 [%%rd_fw1], %%f_fw2;\n"
        "    st.shared.f32 [%%rd_fw2], %%f_fw1;\n"
        "    add.u32 %%r_fw3, %%r_fw3, 64;\n"
        "    bra $L%s_p;\n"
        "$L%s_pdn:\n"
        "    bar.sync 0;\n"
        "    shl.b32 %%r_fw0, %%r_fw0, 1;\n"
        "    bra.uni $L%s_len;\n"
        "$L%s_dn:\n",
        r_d, pfx, r_d, pfx, pfx, pfx, sh_name, pfx, pfx, pfx, pfx);
}

static char *gen_nv_kv_tq_qjl_pack(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_kv_tq_qjl_pack", 112u, 64u);
    ops_sb_puts(&s,
        "    .shared .align 4 .b8 _red[8];\n"
        "    .shared .align 4 .b8 _u[1024];\n"
        "    .shared .align 4 .b8 _q[1024];\n"
        "    .shared .align 4 .b8 _rot[32];\n"
        "    .shared .align 4 .b8 _jl[32];\n"
        "    .shared .align 4 .b8 _c[48];\n"
        "    .reg .pred %p<6>, %p_rt0, %p_fw0;\n"
        "    .reg .b16 %h<4>;\n"
        "    .reg .u32 %r<24>, %r_rt<3>, %r_fw<6>;\n"
        "    .reg .u64 %rd<12>, %rd_fw<3>;\n"
        "    .reg .f32 %f<16>, %f_rt0, %f_fw<3>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* src_va */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* dst_va */
        "    ld.param.u32 %r0,  [ka+16];\n"  /* n_tokens */
        "    ld.param.u32 %r1,  [ka+20];\n"  /* n_head_kv */
        "    ld.param.u32 %r2,  [ka+24];\n"  /* d */
        "    ld.param.u32 %r3,  [ka+28];\n"  /* bits */
        "    ld.param.u32 %r4,  [ka+32];\n"  /* with_qjl */
        "    ld.param.u32 %r5,  [ka+36];\n"  /* vec_bytes */
        "    ld.param.f32 %f0,  [ka+40];\n"  /* sqrt_d */
        "    ld.param.f32 %f1,  [ka+44];\n"  /* inv_sqrt_d */
        "    mov.u32 %r6, %ctaid.x; mov.u32 %r7, %ctaid.y; mov.u32 %r8, %tid.x;\n"
        "    setp.eq.u32 %p0, %r8, 0;\n"
        "    @!%p0 bra.uni $Linit_dn;\n");
    /* Load rot_m[0..7], jl_m[0..7], and Lloyd-Max centroids in lane 0 */
    for (unsigned k = 0; k < 8u; ++k) {
        ops_sb_add(&s,
            "    ld.param.u32 %%r9, [ka+%u]; st.shared.u32 [_rot+%u], %%r9;\n"
            "    ld.param.u32 %%r9, [ka+%u]; st.shared.u32 [_jl+%u], %%r9;\n",
            48u + k * 4u, k * 4u, 80u + k * 4u, k * 4u);
    }
    ops_sb_puts(&s,
        "    st.shared.u32 [_c+0],  0xbfc1555a; st.shared.u32 [_c+4],  0xbee7d25f;\n"
        "    st.shared.u32 [_c+8],  0x3ee7d25f; st.shared.u32 [_c+12], 0x3fc1555a;\n"
        "    st.shared.u32 [_c+16], 0xc009b988; st.shared.u32 [_c+20], 0xbfac050e;\n"
        "    st.shared.u32 [_c+24], 0xbf418987; st.shared.u32 [_c+28], 0xbe7af937;\n"
        "    st.shared.u32 [_c+32], 0x3e7af937; st.shared.u32 [_c+36], 0x3f418987;\n"
        "    st.shared.u32 [_c+40], 0x3fac050e; st.shared.u32 [_c+44], 0x4009b988;\n"
        "$Linit_dn:\n"
        "    bar.sync 0;\n"
        "    mul.lo.u32 %r9, %r6, %r1; add.u32 %r9, %r9, %r7; mul.lo.u32 %r9, %r9, %r2;\n"
        "    mad.wide.u32 %rd0, %r9, 4, %rd0;\n"
        "    mul.lo.u32 %r9, %r7, %r0; add.u32 %r9, %r9, %r6;\n"
        "    mad.wide.u32 %rd1, %r9, %r5, %rd1;\n"
        "    mov.f32 %f2, 0F00000000; mov.u32 %r10, %r8;\n"
        "$Lld:\n"
        "    setp.ge.u32 %p0, %r10, %r2; @%p0 bra $Lld_dn;\n"
        "    mad.wide.u32 %rd2, %r10, 4, %rd0; ld.global.f32 %f3, [%rd2];\n"
        "    fma.rn.f32 %f2, %f3, %f3, %f2;\n"
        "    shr.u32 %r11, %r10, 5; shl.b32 %r11, %r11, 2;\n"
        "    mov.u64 %rd3, _rot; cvt.u64.u32 %rd4, %r11; add.u64 %rd3, %rd3, %rd4;\n"
        "    ld.shared.u32 %r12, [%rd3]; and.b32 %r13, %r10, 31; shr.u32 %r12, %r12, %r13;\n"
        "    and.b32 %r12, %r12, 1; setp.ne.u32 %p1, %r12, 0;\n"
        "    neg.f32 %f4, %f3; selp.f32 %f3, %f3, %f4, %p1;\n"
        "    mov.u64 %rd3, _u; shl.b32 %r11, %r10, 2; cvt.u64.u32 %rd4, %r11; add.u64 %rd3, %rd3, %rd4;\n"
        "    st.shared.f32 [%rd3], %f3; add.u32 %r10, %r10, 64; bra $Lld;\n"
        "$Lld_dn:\n");
    ops_nv_emit_wg64_sum_f32(&s, "%f2", "tq_nx");
    ops_sb_puts(&s,
        "    sqrt.approx.f32 %f2, %f2;\n"
        "    setp.le.f32 %p0, %f2, 0F00000000;\n"
        "    @!%p0 bra.uni $Lnz;\n"
        "    mov.u32 %r10, %r8;\n"
        "$Lz:\n"
        "    setp.ge.u32 %p1, %r10, %r5; @%p1 bra $Ldone;\n"
        "    cvt.u64.u32 %rd2, %r10; add.u64 %rd2, %rd1, %rd2;\n"
        "    st.global.u8 [%rd2], 0; add.u32 %r10, %r10, 64; bra $Lz;\n"
        "$Lnz:\n"
        "    setp.eq.u32 %p0, %r8, 0;\n"
        "    @!%p0 bra.uni $Lnxh;\n"
        "    min.f32 %f3, %f2, 0F477fe000; cvt.rn.f16.f32 %h0, %f3;\n"
        "    st.global.b16 [%rd1+0], %h0;\n"
        "$Lnxh:\n"
        "    bar.sync 0;\n");
    emit_nv_fwht64(&s, "_u", "%r2", "tqp1");
    ops_sb_puts(&s,
        "    rcp.rn.f32 %f5, %f2;\n"
        "    mov.f32 %f6, 0F00000000; mov.u32 %r10, %r8;\n"
        "    setp.eq.u32 %p2, %r3, 2;\n"
        "$Lq:\n"
        "    setp.ge.u32 %p0, %r10, %r2; @%p0 bra $Lq_dn;\n"
        "    mov.u64 %rd3, _u; shl.b32 %r11, %r10, 2; cvt.u64.u32 %rd4, %r11; add.u64 %rd3, %rd3, %rd4;\n"
        "    ld.shared.f32 %f3, [%rd3]; mul.f32 %f3, %f3, %f5;\n"
        "    mov.u32 %r12, 0;\n"
        "    @!%p2 bra.uni $Lq3;\n"
        "    setp.ge.f32 %p1, %f3, 0Fbf7b4a43; selp.u32 %r13, 1, 0, %p1; add.u32 %r12, %r12, %r13;\n"
        "    setp.ge.f32 %p1, %f3, 0F00000000; selp.u32 %r13, 1, 0, %p1; add.u32 %r12, %r12, %r13;\n"
        "    setp.ge.f32 %p1, %f3, 0F3f7b4a43; selp.u32 %r13, 1, 0, %p1; add.u32 %r12, %r12, %r13;\n"
        "    mov.u32 %r14, 0; bra.uni $Lq_st;\n"
        "$Lq3:\n"
        "    setp.ge.f32 %p1, %f3, 0Fbfdfbc39; selp.u32 %r13, 1, 0, %p1; add.u32 %r12, %r12, %r13;\n"
        "    setp.ge.f32 %p1, %f3, 0Fbf8664dc; selp.u32 %r13, 1, 0, %p1; add.u32 %r12, %r12, %r13;\n"
        "    setp.ge.f32 %p1, %f3, 0Fbf00240b; selp.u32 %r13, 1, 0, %p1; add.u32 %r12, %r12, %r13;\n"
        "    setp.ge.f32 %p1, %f3, 0F00000000; selp.u32 %r13, 1, 0, %p1; add.u32 %r12, %r12, %r13;\n"
        "    setp.ge.f32 %p1, %f3, 0F3f00240b; selp.u32 %r13, 1, 0, %p1; add.u32 %r12, %r12, %r13;\n"
        "    setp.ge.f32 %p1, %f3, 0F3f8664dc; selp.u32 %r13, 1, 0, %p1; add.u32 %r12, %r12, %r13;\n"
        "    setp.ge.f32 %p1, %f3, 0F3fdfbc39; selp.u32 %r13, 1, 0, %p1; add.u32 %r12, %r12, %r13;\n"
        "    mov.u32 %r14, 16;\n"
        "$Lq_st:\n"
        "    mov.u64 %rd5, _q; add.u64 %rd5, %rd5, %rd4; st.shared.u32 [%rd5], %r12;\n"
        "    shl.b32 %r15, %r12, 2; add.u32 %r15, %r15, %r14;\n"
        "    mov.u64 %rd5, _c; cvt.u64.u32 %rd6, %r15; add.u64 %rd5, %rd5, %rd6;\n"
        "    ld.shared.f32 %f7, [%rd5]; sub.f32 %f3, %f3, %f7;\n"
        "    fma.rn.f32 %f6, %f3, %f3, %f6; st.shared.f32 [%rd3], %f3;\n"
        "    add.u32 %r10, %r10, 64; bra $Lq;\n"
        "$Lq_dn:\n"
        "    bar.sync 0;\n"
        "    shl.b32 %r16, %r4, 1; add.u32 %r16, %r16, 2;\n"
        "    @!%p2 bra.uni $Lpk3;\n"
        "    shr.u32 %r17, %r2, 2; setp.ge.u32 %p0, %r8, %r17; @%p0 bra $Lqjl_chk;\n"
        "    shl.b32 %r11, %r8, 4; mov.u64 %rd3, _q; cvt.u64.u32 %rd4, %r11; add.u64 %rd3, %rd3, %rd4;\n"
        "    ld.shared.u32 %r12, [%rd3+0]; ld.shared.u32 %r13, [%rd3+4];\n"
        "    ld.shared.u32 %r14, [%rd3+8]; ld.shared.u32 %r15, [%rd3+12];\n"
        "    shl.b32 %r13, %r13, 2; shl.b32 %r14, %r14, 4; shl.b32 %r15, %r15, 6;\n"
        "    or.b32 %r12, %r12, %r13; or.b32 %r14, %r14, %r15; or.b32 %r12, %r12, %r14;\n"
        "    add.u32 %r11, %r16, %r8; cvt.u64.u32 %rd2, %r11; add.u64 %rd2, %rd1, %rd2;\n"
        "    st.global.u8 [%rd2], %r12; bra.uni $Lqjl_chk;\n"
        "$Lpk3:\n"
        "    shr.u32 %r17, %r2, 3; setp.ge.u32 %p0, %r8, %r17; @%p0 bra $Lqjl_chk;\n"
        "    shl.b32 %r11, %r8, 5; mov.u64 %rd3, _q; cvt.u64.u32 %rd4, %r11; add.u64 %rd3, %rd3, %rd4;\n"
        "    ld.shared.u32 %r12, [%rd3+0];  ld.shared.u32 %r13, [%rd3+4];  shl.b32 %r13, %r13, 3;  or.b32 %r12, %r12, %r13;\n"
        "    ld.shared.u32 %r13, [%rd3+8];  shl.b32 %r13, %r13, 6;  or.b32 %r12, %r12, %r13;\n"
        "    ld.shared.u32 %r13, [%rd3+12]; shl.b32 %r13, %r13, 9;  or.b32 %r12, %r12, %r13;\n"
        "    ld.shared.u32 %r13, [%rd3+16]; shl.b32 %r13, %r13, 12; or.b32 %r12, %r12, %r13;\n"
        "    ld.shared.u32 %r13, [%rd3+20]; shl.b32 %r13, %r13, 15; or.b32 %r12, %r12, %r13;\n"
        "    ld.shared.u32 %r13, [%rd3+24]; shl.b32 %r13, %r13, 18; or.b32 %r12, %r12, %r13;\n"
        "    ld.shared.u32 %r13, [%rd3+28]; shl.b32 %r13, %r13, 21; or.b32 %r12, %r12, %r13;\n"
        "    mul.lo.u32 %r11, %r8, 3; add.u32 %r11, %r11, %r16;\n"
        "    cvt.u64.u32 %rd2, %r11; add.u64 %rd2, %rd1, %rd2;\n"
        "    st.global.u8 [%rd2+0], %r12;\n"
        "    shr.u32 %r13, %r12, 8;  st.global.u8 [%rd2+1], %r13;\n"
        "    shr.u32 %r13, %r12, 16; st.global.u8 [%rd2+2], %r13;\n"
        "$Lqjl_chk:\n"
        "    setp.eq.u32 %p0, %r4, 0; @%p0 bra.uni $Ldone;\n");
    ops_nv_emit_wg64_sum_f32(&s, "%f6", "tq_nr");
    ops_sb_puts(&s,
        "    mul.f32 %f6, %f6, %f1; mul.f32 %f6, %f6, %f1; sqrt.approx.f32 %f6, %f6;\n"
        "    setp.eq.u32 %p0, %r8, 0;\n"
        "    @!%p0 bra.uni $Lnrh;\n"
        "    min.f32 %f7, %f6, 0F477fe000; cvt.rn.f16.f32 %h0, %f7; st.global.b16 [%rd1+2], %h0;\n"
        "$Lnrh:\n"
        "    mov.u32 %r10, %r8;\n"
        "$Ljls:\n"
        "    setp.ge.u32 %p0, %r10, %r2; @%p0 bra $Ljls_dn;\n"
        "    mov.u64 %rd3, _u; shl.b32 %r11, %r10, 2; cvt.u64.u32 %rd4, %r11; add.u64 %rd3, %rd3, %rd4;\n"
        "    ld.shared.f32 %f3, [%rd3];\n"
        "    shr.u32 %r11, %r10, 5; shl.b32 %r11, %r11, 2;\n"
        "    mov.u64 %rd5, _jl; cvt.u64.u32 %rd6, %r11; add.u64 %rd5, %rd5, %rd6;\n"
        "    ld.shared.u32 %r12, [%rd5]; and.b32 %r13, %r10, 31; shr.u32 %r12, %r12, %r13;\n"
        "    and.b32 %r12, %r12, 1; setp.ne.u32 %p1, %r12, 0;\n"
        "    neg.f32 %f4, %f3; selp.f32 %f3, %f3, %f4, %p1;\n"
        "    st.shared.f32 [%rd3], %f3; add.u32 %r10, %r10, 64; bra $Ljls;\n"
        "$Ljls_dn:\n"
        "    bar.sync 0;\n");
    emit_nv_fwht64(&s, "_u", "%r2", "tqp2");
    ops_sb_puts(&s,
        "    shr.u32 %r17, %r2, 3;\n"
        "    shr.u32 %r18, %r2, 2; mul.lo.u32 %r19, %r17, 3; selp.u32 %r18, %r18, %r19, %p2;\n"
        "    add.u32 %r18, %r18, 4;\n"
        "    setp.ge.u32 %p0, %r8, %r17; @%p0 bra $Ldone;\n"
        "    shl.b32 %r11, %r8, 5; mov.u64 %rd3, _u; cvt.u64.u32 %rd4, %r11; add.u64 %rd3, %rd3, %rd4;\n"
        "    mov.u32 %r12, 0; mov.u32 %r13, 0;\n"
        "$Ljb:\n"
        "    setp.ge.u32 %p1, %r13, 8; @%p1 bra $Ljb_dn;\n"
        "    ld.shared.f32 %f3, [%rd3]; setp.ge.f32 %p3, %f3, 0F00000000;\n"
        "    shl.b32 %r14, 1, %r13; selp.u32 %r14, %r14, 0, %p3; or.b32 %r12, %r12, %r14;\n"
        "    add.u64 %rd3, %rd3, 4; add.u32 %r13, %r13, 1; bra $Ljb;\n"
        "$Ljb_dn:\n"
        "    add.u32 %r11, %r18, %r8; cvt.u64.u32 %rd2, %r11; add.u64 %rd2, %rd1, %rd2;\n"
        "    st.global.u8 [%rd2], %r12;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_kv_tq_qjl_decode(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_kv_tq_qjl_decode", 152u, 64u);
    ops_sb_puts(&s,
        "    .shared .align 4 .b8 _red[8];\n"
        "    .shared .align 4 .b8 _qr[1024];\n"
        "    .shared .align 4 .b8 _qj[1024];\n"
        "    .shared .align 4 .b8 _am[1024];\n"
        "    .shared .align 4 .b8 _aq[1024];\n"
        "    .shared .align 4 .b8 _rot[32];\n"
        "    .shared .align 4 .b8 _jl[32];\n"
        "    .shared .align 4 .b8 _c[48];\n"
        "    .reg .pred %p<10>, %p_rt0, %p_fw0;\n"
        "    .reg .b16 %h<4>;\n"
        "    .reg .u32 %r<28>, %r_rt<3>, %r_fw<6>;\n"
        "    .reg .u64 %rd<14>, %rd_fw<3>;\n"
        "    .reg .f32 %f<20>, %f_rt0, %f_fw<3>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* q_va */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* k_va */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* v_va */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* duo_va */
        "    ld.param.u64 %rd4, [ka+32];\n"  /* out_va */
        "    ld.param.u32 %r0,  [ka+40];\n"  /* gqa_ratio */
        "    ld.param.u32 %r1,  [ka+44];\n"  /* n_kv */
        "    ld.param.u32 %r2,  [ka+48];\n"  /* d */
        "    ld.param.u32 %r3,  [ka+52];\n"  /* flags */
        "    ld.param.u32 %r4,  [ka+56];\n"  /* k_stride */
        "    ld.param.u32 %r5,  [ka+60];\n"  /* v_stride */
        "    ld.param.f32 %f0,  [ka+64];\n"  /* scale */
        "    ld.param.f32 %f1,  [ka+68];\n"  /* inv_sqrt_d */
        "    ld.param.f32 %f2,  [ka+72];\n"  /* qjl_k_coeff */
        "    ld.param.f32 %f3,  [ka+76];\n"  /* qjl_v_coeff */
        "    ld.param.u32 %r6,  [ka+80];\n"  /* duo_sink */
        "    ld.param.u32 %r7,  [ka+84];\n"  /* duo_win */
        "    mov.u32 %r8, %ctaid.x; mov.u32 %r9, %tid.x;\n"
        "    div.u32 %r10, %r8, %r0;\n"      /* hkv */
        "    setp.eq.u32 %p0, %r9, 0; @!%p0 bra.uni $Lid;\n");
    for (unsigned k = 0; k < 8u; ++k) {
        ops_sb_add(&s,
            "    ld.param.u32 %%r11, [ka+%u]; st.shared.u32 [_rot+%u], %%r11;\n"
            "    ld.param.u32 %%r11, [ka+%u]; st.shared.u32 [_jl+%u], %%r11;\n",
            88u + k * 4u, k * 4u, 120u + k * 4u, k * 4u);
    }
    ops_sb_puts(&s,
        "    st.shared.u32 [_c+0],  0xbfc1555a; st.shared.u32 [_c+4],  0xbee7d25f;\n"
        "    st.shared.u32 [_c+8],  0x3ee7d25f; st.shared.u32 [_c+12], 0x3fc1555a;\n"
        "    st.shared.u32 [_c+16], 0xc009b988; st.shared.u32 [_c+20], 0xbfac050e;\n"
        "    st.shared.u32 [_c+24], 0xbf418987; st.shared.u32 [_c+28], 0xbe7af937;\n"
        "    st.shared.u32 [_c+32], 0x3e7af937; st.shared.u32 [_c+36], 0x3f418987;\n"
        "    st.shared.u32 [_c+40], 0x3fac050e; st.shared.u32 [_c+44], 0x4009b988;\n"
        "$Lid:\n"
        "    bar.sync 0;\n"
        "    mul.lo.u32 %r11, %r8, %r2; mad.wide.u32 %rd0, %r11, 4, %rd0; mad.wide.u32 %rd4, %r11, 4, %rd4;\n"
        "    mul.lo.u32 %r11, %r10, %r1; mad.wide.u32 %rd1, %r11, %r4, %rd1; mad.wide.u32 %rd2, %r11, %r5, %rd2;\n"
        "    and.b32 %r12, %r3, 1;  setp.ne.u32 %p1, %r12, 0;\n"  /* k3b */
        "    and.b32 %r12, %r3, 2;  setp.ne.u32 %p2, %r12, 0;\n"  /* v3b */
        "    and.b32 %r12, %r3, 4;  setp.ne.u32 %p3, %r12, 0;\n"  /* k_qjl */
        "    and.b32 %r12, %r3, 8;  setp.ne.u32 %p4, %r12, 0;\n"  /* v_qjl */
        "    and.b32 %r12, %r3, 16; setp.ne.u32 %p5, %r12, 0;\n"  /* v_fp16 */
        "    mov.u32 %r13, %r9;\n"
        "$Lql:\n"
        "    setp.ge.u32 %p0, %r13, %r2; @%p0 bra $Lql_dn;\n"
        "    mad.wide.u32 %rd5, %r13, 4, %rd0; ld.global.f32 %f4, [%rd5];\n"
        "    shr.u32 %r14, %r13, 5; shl.b32 %r14, %r14, 2;\n"
        "    mov.u64 %rd6, _rot; cvt.u64.u32 %rd7, %r14; add.u64 %rd6, %rd6, %rd7;\n"
        "    ld.shared.u32 %r15, [%rd6]; and.b32 %r16, %r13, 31; shr.u32 %r15, %r15, %r16;\n"
        "    and.b32 %r15, %r15, 1; setp.ne.u32 %p6, %r15, 0;\n"
        "    neg.f32 %f5, %f4; selp.f32 %f4, %f4, %f5, %p6;\n"
        "    shl.b32 %r14, %r13, 2; cvt.u64.u32 %rd7, %r14;\n"
        "    mov.u64 %rd6, _qr; add.u64 %rd6, %rd6, %rd7; st.shared.f32 [%rd6], %f4;\n"
        "    mov.u64 %rd6, _am; add.u64 %rd6, %rd6, %rd7; st.shared.f32 [%rd6], 0F00000000;\n"
        "    mov.u64 %rd6, _aq; add.u64 %rd6, %rd6, %rd7; st.shared.f32 [%rd6], 0F00000000;\n"
        "    add.u32 %r13, %r13, 64; bra $Lql;\n"
        "$Lql_dn:\n"
        "    bar.sync 0;\n");
    emit_nv_fwht64(&s, "_qr", "%r2", "tqd1");
    ops_sb_puts(&s,
        "    mov.u32 %r13, %r9;\n"
        "$Lqs:\n"
        "    setp.ge.u32 %p0, %r13, %r2; @%p0 bra $Lqs_dn;\n"
        "    shl.b32 %r14, %r13, 2; cvt.u64.u32 %rd7, %r14;\n"
        "    mov.u64 %rd6, _qr; add.u64 %rd6, %rd6, %rd7; ld.shared.f32 %f4, [%rd6];\n"
        "    mul.f32 %f4, %f4, %f1; st.shared.f32 [%rd6], %f4;\n"
        "    @!%p3 bra $Lqs_nx;\n"
        "    shr.u32 %r15, %r13, 5; shl.b32 %r15, %r15, 2;\n"
        "    mov.u64 %rd8, _jl; cvt.u64.u32 %rd9, %r15; add.u64 %rd8, %rd8, %rd9;\n"
        "    ld.shared.u32 %r16, [%rd8]; and.b32 %r17, %r13, 31; shr.u32 %r16, %r16, %r17;\n"
        "    and.b32 %r16, %r16, 1; setp.ne.u32 %p6, %r16, 0;\n"
        "    neg.f32 %f5, %f4; selp.f32 %f4, %f4, %f5, %p6;\n"
        "    mov.u64 %rd6, _qj; add.u64 %rd6, %rd6, %rd7; st.shared.f32 [%rd6], %f4;\n"
        "$Lqs_nx:\n"
        "    add.u32 %r13, %r13, 64; bra $Lqs;\n"
        "$Lqs_dn:\n"
        "    bar.sync 0;\n"
        "    @!%p3 bra.uni $Lno_qjl;\n");
    emit_nv_fwht64(&s, "_qj", "%r2", "tqd2");
    ops_sb_puts(&s,
        "$Lno_qjl:\n"
        "    mov.u32 %r18, %r1; mov.u32 %r19, %r1;\n" /* duo skip [r18, r19) */
        "    setp.eq.u64 %p0, %rd3, 0; @%p0 bra.uni $Lduo_dn;\n"
        "    cvt.u64.u32 %rd5, %r10; add.u64 %rd5, %rd3, %rd5; ld.global.u8 %r14, [%rd5];\n"
        "    setp.eq.u32 %p0, %r14, 0; @%p0 bra.uni $Lduo_dn;\n"
        "    add.u32 %r15, %r6, %r7; setp.ge.u32 %p0, %r15, %r1; @%p0 bra.uni $Lduo_dn;\n"
        "    mov.u32 %r18, %r6; sub.u32 %r19, %r1, %r7;\n"
        "$Lduo_dn:\n"
        "    mov.f32 %f10, 0Ff1a10000; mov.f32 %f11, 0F00000000;\n" /* m, l */
        "    selp.u32 %r20, 4, 2, %p3;\n" /* k_idx_off */
        "    shr.u32 %r21, %r2, 2; shr.u32 %r22, %r2, 3; mul.lo.u32 %r22, %r22, 3;\n"
        "    selp.u32 %r21, %r22, %r21, %p1; add.u32 %r21, %r21, 4;\n" /* k_qjl_off */
        "    selp.u32 %r23, 4, 2, %p4;\n" /* v_idx_off */
        "    shr.u32 %r24, %r2, 2; shr.u32 %r25, %r2, 3; mul.lo.u32 %r25, %r25, 3;\n"
        "    selp.u32 %r24, %r25, %r24, %p2; add.u32 %r24, %r24, 4;\n" /* v_qjl_off */
        "    mov.u32 %r26, 0;\n"
        "$Lt:\n"
        "    setp.ge.u32 %p0, %r26, %r1; @%p0 bra.uni $Lt_dn;\n"
        "    setp.ge.u32 %p6, %r26, %r18; setp.lt.u32 %p7, %r26, %r19; and.pred %p6, %p6, %p7;\n"
        "    @%p6 bra.uni $Lt_nx;\n"
        "    mad.wide.u32 %rd5, %r26, %r4, %rd1;\n"
        "    ld.global.b16 %h0, [%rd5+0]; cvt.f32.f16 %f4, %h0;\n"
        "    mov.f32 %f6, 0F00000000; mov.f32 %f7, 0F00000000;\n"
        "    setp.eq.f32 %p0, %f4, 0F00000000; @%p0 bra.uni $Lks_dn;\n"
        "    mov.u32 %r13, %r9;\n"
        "$Lk:\n"
        "    setp.ge.u32 %p0, %r13, %r2; @%p0 bra $Lk_red;\n"
        "    shl.b32 %r14, %r13, 2; cvt.u64.u32 %rd7, %r14;\n"
        "    mov.u64 %rd6, _qr; add.u64 %rd6, %rd6, %rd7; ld.shared.f32 %f5, [%rd6];\n"
        "    @%p1 bra $Lk3;\n"
        "    shr.u32 %r15, %r13, 2; add.u32 %r15, %r15, %r20;\n"
        "    cvt.u64.u32 %rd8, %r15; add.u64 %rd8, %rd5, %rd8; ld.global.u8 %r16, [%rd8];\n"
        "    and.b32 %r17, %r13, 3; shl.b32 %r17, %r17, 1; shr.u32 %r16, %r16, %r17; and.b32 %r16, %r16, 3;\n"
        "    shl.b32 %r16, %r16, 2; mov.u64 %rd8, _c; cvt.u64.u32 %rd9, %r16; add.u64 %rd8, %rd8, %rd9;\n"
        "    ld.shared.f32 %f8, [%rd8]; fma.rn.f32 %f6, %f5, %f8, %f6; bra $Lkq;\n"
        "$Lk3:\n"
        "    shr.u32 %r15, %r13, 3; mul.lo.u32 %r15, %r15, 3; add.u32 %r15, %r15, %r20;\n"
        "    cvt.u64.u32 %rd8, %r15; add.u64 %rd8, %rd5, %rd8;\n"
        "    ld.global.u8 %r16, [%rd8+0]; ld.global.u8 %r17, [%rd8+1]; ld.global.u8 %r27, [%rd8+2];\n"
        "    shl.b32 %r17, %r17, 8; shl.b32 %r27, %r27, 16; or.b32 %r16, %r16, %r17; or.b32 %r16, %r16, %r27;\n"
        "    and.b32 %r17, %r13, 7; mul.lo.u32 %r17, %r17, 3; shr.u32 %r16, %r16, %r17; and.b32 %r16, %r16, 7;\n"
        "    shl.b32 %r16, %r16, 2; add.u32 %r16, %r16, 16;\n"
        "    mov.u64 %rd8, _c; cvt.u64.u32 %rd9, %r16; add.u64 %rd8, %rd8, %rd9;\n"
        "    ld.shared.f32 %f8, [%rd8]; fma.rn.f32 %f6, %f5, %f8, %f6;\n"
        "$Lkq:\n"
        "    @!%p3 bra $Lk_nx;\n"
        "    mov.u64 %rd6, _qj; add.u64 %rd6, %rd6, %rd7; ld.shared.f32 %f5, [%rd6];\n"
        "    shr.u32 %r15, %r13, 3; add.u32 %r15, %r15, %r21;\n"
        "    cvt.u64.u32 %rd8, %r15; add.u64 %rd8, %rd5, %rd8; ld.global.u8 %r16, [%rd8];\n"
        "    and.b32 %r17, %r13, 7; shr.u32 %r16, %r16, %r17; and.b32 %r16, %r16, 1;\n"
        "    setp.ne.u32 %p6, %r16, 0; neg.f32 %f8, %f5; selp.f32 %f5, %f5, %f8, %p6;\n"
        "    add.f32 %f7, %f7, %f5;\n"
        "$Lk_nx:\n"
        "    add.u32 %r13, %r13, 64; bra $Lk;\n"
        "$Lk_red:\n");
    ops_nv_emit_wg64_sum_f32(&s, "%f6", "tqd_km");
    ops_nv_emit_wg64_sum_f32(&s, "%f7", "tqd_kq");
    ops_sb_puts(&s,
        "    mul.f32 %f6, %f6, %f1; mul.f32 %f6, %f6, %f4;\n"
        "    @!%p3 bra.uni $Lks_dn;\n"
        "    ld.global.b16 %h1, [%rd5+2]; cvt.f32.f16 %f8, %h1;\n"
        "    mul.f32 %f8, %f8, %f4; mul.f32 %f8, %f8, %f2; fma.rn.f32 %f6, %f8, %f7, %f6;\n"
        "$Lks_dn:\n"
        "    mul.f32 %f6, %f6, %f0;\n"
        "    max.f32 %f12, %f10, %f6;\n"
        "    sub.f32 %f13, %f10, %f12; mul.f32 %f13, %f13, 0F3fb8aa3b; ex2.approx.f32 %f13, %f13;\n"
        "    setp.eq.f32 %p0, %f11, 0F00000000; selp.f32 %f13, 0F00000000, %f13, %p0;\n"
        "    sub.f32 %f14, %f6, %f12; mul.f32 %f14, %f14, 0F3fb8aa3b; ex2.approx.f32 %f14, %f14;\n"
        "    fma.rn.f32 %f11, %f11, %f13, %f14; mov.f32 %f10, %f12;\n"
        "    mad.wide.u32 %rd5, %r26, %r5, %rd2;\n"
        "    mov.f32 %f15, 0F00000000; mov.f32 %f16, 0F00000000;\n"
        "    @%p5 bra.uni $Lv_lp;\n"
        "    ld.global.b16 %h0, [%rd5+0]; cvt.f32.f16 %f4, %h0;\n"
        "    mul.f32 %f15, %f14, %f4; mul.f32 %f15, %f15, %f1;\n"
        "    @!%p4 bra.uni $Lv_lp;\n"
        "    ld.global.b16 %h1, [%rd5+2]; cvt.f32.f16 %f8, %h1;\n"
        "    mul.f32 %f16, %f14, %f4; mul.f32 %f16, %f16, %f8; mul.f32 %f16, %f16, %f3;\n"
        "$Lv_lp:\n"
        "    mov.u32 %r13, %r9;\n"
        "$Lv:\n"
        "    setp.ge.u32 %p0, %r13, %r2; @%p0 bra $Lv_dn;\n"
        "    shl.b32 %r14, %r13, 2; cvt.u64.u32 %rd7, %r14;\n"
        "    mov.u64 %rd6, _am; add.u64 %rd6, %rd6, %rd7; ld.shared.f32 %f5, [%rd6]; mul.f32 %f5, %f5, %f13;\n"
        "    @!%p5 bra $Lvp;\n"
        "    mad.wide.u32 %rd8, %r13, 2, %rd5; ld.global.b16 %h2, [%rd8]; cvt.f32.f16 %f8, %h2;\n"
        "    fma.rn.f32 %f5, %f14, %f8, %f5; st.shared.f32 [%rd6], %f5; bra $Lv_nx;\n"
        "$Lvp:\n"
        "    @%p2 bra $Lv3;\n"
        "    shr.u32 %r15, %r13, 2; add.u32 %r15, %r15, %r23;\n"
        "    cvt.u64.u32 %rd8, %r15; add.u64 %rd8, %rd5, %rd8; ld.global.u8 %r16, [%rd8];\n"
        "    and.b32 %r17, %r13, 3; shl.b32 %r17, %r17, 1; shr.u32 %r16, %r16, %r17; and.b32 %r16, %r16, 3;\n"
        "    shl.b32 %r16, %r16, 2; mov.u64 %rd8, _c; cvt.u64.u32 %rd9, %r16; add.u64 %rd8, %rd8, %rd9;\n"
        "    ld.shared.f32 %f8, [%rd8]; fma.rn.f32 %f5, %f15, %f8, %f5; st.shared.f32 [%rd6], %f5; bra $Lvq;\n"
        "$Lv3:\n"
        "    shr.u32 %r15, %r13, 3; mul.lo.u32 %r15, %r15, 3; add.u32 %r15, %r15, %r23;\n"
        "    cvt.u64.u32 %rd8, %r15; add.u64 %rd8, %rd5, %rd8;\n"
        "    ld.global.u8 %r16, [%rd8+0]; ld.global.u8 %r17, [%rd8+1]; ld.global.u8 %r27, [%rd8+2];\n"
        "    shl.b32 %r17, %r17, 8; shl.b32 %r27, %r27, 16; or.b32 %r16, %r16, %r17; or.b32 %r16, %r16, %r27;\n"
        "    and.b32 %r17, %r13, 7; mul.lo.u32 %r17, %r17, 3; shr.u32 %r16, %r16, %r17; and.b32 %r16, %r16, 7;\n"
        "    shl.b32 %r16, %r16, 2; add.u32 %r16, %r16, 16;\n"
        "    mov.u64 %rd8, _c; cvt.u64.u32 %rd9, %r16; add.u64 %rd8, %rd8, %rd9;\n"
        "    ld.shared.f32 %f8, [%rd8]; fma.rn.f32 %f5, %f15, %f8, %f5; st.shared.f32 [%rd6], %f5;\n"
        "$Lvq:\n"
        "    @!%p4 bra $Lv_nx;\n"
        "    mov.u64 %rd6, _aq; add.u64 %rd6, %rd6, %rd7; ld.shared.f32 %f5, [%rd6]; mul.f32 %f5, %f5, %f13;\n"
        "    shr.u32 %r15, %r13, 3; add.u32 %r15, %r15, %r24;\n"
        "    cvt.u64.u32 %rd8, %r15; add.u64 %rd8, %rd5, %rd8; ld.global.u8 %r16, [%rd8];\n"
        "    and.b32 %r17, %r13, 7; shr.u32 %r16, %r16, %r17; and.b32 %r16, %r16, 1;\n"
        "    setp.ne.u32 %p6, %r16, 0; neg.f32 %f8, %f16; selp.f32 %f8, %f16, %f8, %p6;\n"
        "    add.f32 %f5, %f5, %f8; st.shared.f32 [%rd6], %f5;\n"
        "$Lv_nx:\n"
        "    add.u32 %r13, %r13, 64; bra $Lv;\n"
        "$Lv_dn:\n"
        "$Lt_nx:\n"
        "    add.u32 %r26, %r26, 1; bra.uni $Lt;\n"
        "$Lt_dn:\n"
        "    bar.sync 0;\n"
        "    max.f32 %f11, %f11, 0F0d800000; rcp.rn.f32 %f17, %f11;\n"
        "    @!%p5 bra.uni $Lunrot;\n"
        "    mov.u32 %r13, %r9;\n"
        "$Lst16:\n"
        "    setp.ge.u32 %p0, %r13, %r2; @%p0 bra $Ldone;\n"
        "    shl.b32 %r14, %r13, 2; cvt.u64.u32 %rd7, %r14;\n"
        "    mov.u64 %rd6, _am; add.u64 %rd6, %rd6, %rd7; ld.shared.f32 %f4, [%rd6];\n"
        "    mul.f32 %f4, %f4, %f17; add.u64 %rd8, %rd4, %rd7; st.global.f32 [%rd8], %f4;\n"
        "    add.u32 %r13, %r13, 64; bra $Lst16;\n"
        "$Lunrot:\n"
        "    @!%p4 bra.uni $Lvf;\n");
    emit_nv_fwht64(&s, "_aq", "%r2", "tqd3");
    ops_sb_puts(&s,
        "    mov.u32 %r13, %r9;\n"
        "$Lja:\n"
        "    setp.ge.u32 %p0, %r13, %r2; @%p0 bra $Lja_dn;\n"
        "    shl.b32 %r14, %r13, 2; cvt.u64.u32 %rd7, %r14;\n"
        "    mov.u64 %rd6, _am; add.u64 %rd6, %rd6, %rd7; ld.shared.f32 %f4, [%rd6];\n"
        "    mov.u64 %rd8, _aq; add.u64 %rd8, %rd8, %rd7; ld.shared.f32 %f5, [%rd8];\n"
        "    shr.u32 %r15, %r13, 5; shl.b32 %r15, %r15, 2;\n"
        "    mov.u64 %rd9, _jl; cvt.u64.u32 %rd10, %r15; add.u64 %rd9, %rd9, %rd10;\n"
        "    ld.shared.u32 %r16, [%rd9]; and.b32 %r17, %r13, 31; shr.u32 %r16, %r16, %r17;\n"
        "    and.b32 %r16, %r16, 1; setp.ne.u32 %p6, %r16, 0;\n"
        "    neg.f32 %f8, %f5; selp.f32 %f5, %f5, %f8, %p6;\n"
        "    add.f32 %f4, %f4, %f5; st.shared.f32 [%rd6], %f4; add.u32 %r13, %r13, 64; bra $Lja;\n"
        "$Lja_dn:\n"
        "    bar.sync 0;\n"
        "$Lvf:\n");
    emit_nv_fwht64(&s, "_am", "%r2", "tqd4");
    ops_sb_puts(&s,
        "    mul.f32 %f17, %f17, %f1; mov.u32 %r13, %r9;\n"
        "$Lst:\n"
        "    setp.ge.u32 %p0, %r13, %r2; @%p0 bra $Ldone;\n"
        "    shl.b32 %r14, %r13, 2; cvt.u64.u32 %rd7, %r14;\n"
        "    mov.u64 %rd6, _am; add.u64 %rd6, %rd6, %rd7; ld.shared.f32 %f4, [%rd6];\n"
        "    mul.f32 %f4, %f4, %f17;\n"
        "    shr.u32 %r15, %r13, 5; shl.b32 %r15, %r15, 2;\n"
        "    mov.u64 %rd9, _rot; cvt.u64.u32 %rd10, %r15; add.u64 %rd9, %rd9, %rd10;\n"
        "    ld.shared.u32 %r16, [%rd9]; and.b32 %r17, %r13, 31; shr.u32 %r16, %r16, %r17;\n"
        "    and.b32 %r16, %r16, 1; setp.ne.u32 %p6, %r16, 0;\n"
        "    neg.f32 %f8, %f4; selp.f32 %f4, %f4, %f8, %p6;\n"
        "    add.u64 %rd8, %rd4, %rd7; st.global.f32 [%rd8], %f4;\n"
        "    add.u32 %r13, %r13, 64; bra $Lst;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_kv_oscar_pack(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_kv_oscar_pack", 56u, 64u);
    ops_sb_puts(&s,
        "    .shared .align 4 .b8 _red[8];\n"
        "    .shared .align 4 .b8 _x[1024];\n"
        "    .shared .align 4 .b8 _y[1024];\n"
        "    .shared .align 4 .b8 _q[1024];\n"
        "    .reg .pred %p<4>, %p_rt0;\n"
        "    .reg .b16 %h<2>;\n"
        "    .reg .u32 %r<16>, %r_rt<3>;\n"
        "    .reg .s32 %rs<2>;\n"
        "    .reg .u64 %rd<10>;\n"
        "    .reg .f32 %f<16>, %f_rt0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* src_va */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* rot_va */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* dst_va */
        "    ld.param.u32 %r0,  [ka+24];\n"  /* n_tokens */
        "    ld.param.u32 %r1,  [ka+28];\n"  /* n_head_kv */
        "    ld.param.u32 %r2,  [ka+32];\n"  /* d */
        "    ld.param.u32 %r3,  [ka+36];\n"  /* stride */
        "    ld.param.f32 %f0,  [ka+40];\n"  /* clip_sigma */
        "    ld.param.f32 %f1,  [ka+44];\n"  /* inv_d */
        "    ld.param.u32 %r4,  [ka+48];\n"  /* has_rot */
        "    mov.u32 %r5, %ctaid.x; mov.u32 %r6, %ctaid.y; mov.u32 %r7, %tid.x;\n"
        "    mul.lo.u32 %r8, %r5, %r1; add.u32 %r8, %r8, %r6; mul.lo.u32 %r8, %r8, %r2;\n"
        "    mad.wide.u32 %rd0, %r8, 4, %rd0;\n"
        "    mul.lo.u32 %r8, %r6, %r0; add.u32 %r8, %r8, %r5;\n"
        "    mad.wide.u32 %rd2, %r8, %r3, %rd2;\n"
        "    mov.u32 %r8, %r7;\n"
        "$Lld:\n"
        "    setp.ge.u32 %p0, %r8, %r2; @%p0 bra $Lld_dn;\n"
        "    mad.wide.u32 %rd3, %r8, 4, %rd0; ld.global.f32 %f2, [%rd3];\n"
        "    shl.b32 %r9, %r8, 2; cvt.u64.u32 %rd4, %r9;\n"
        "    mov.u64 %rd5, _x; add.u64 %rd5, %rd5, %rd4; st.shared.f32 [%rd5], %f2;\n"
        "    mov.u64 %rd5, _y; add.u64 %rd5, %rd5, %rd4; st.shared.f32 [%rd5], %f2;\n"
        "    add.u32 %r8, %r8, 64; bra $Lld;\n"
        "$Lld_dn:\n"
        "    bar.sync 0;\n"
        "    setp.eq.u32 %p0, %r4, 0; @%p0 bra.uni $Lstat;\n"
        "    mul.lo.u32 %r8, %r2, %r2; mul.lo.u32 %r8, %r8, %r6; mad.wide.u32 %rd1, %r8, 4, %rd1;\n"
        "    mov.u32 %r10, 0;\n"
        "$Lrr:\n"
        "    setp.ge.u32 %p0, %r10, %r2; @%p0 bra.uni $Lstat;\n"
        "    mov.f32 %f3, 0F00000000; mov.u32 %r8, %r7;\n"
        "    mul.lo.u32 %r9, %r10, %r2; mad.wide.u32 %rd3, %r9, 4, %rd1;\n"
        "$Lrc:\n"
        "    setp.ge.u32 %p1, %r8, %r2; @%p1 bra $Lrc_dn;\n"
        "    mad.wide.u32 %rd4, %r8, 4, %rd3; ld.global.f32 %f4, [%rd4];\n"
        "    shl.b32 %r9, %r8, 2; mov.u64 %rd5, _x; cvt.u64.u32 %rd6, %r9; add.u64 %rd5, %rd5, %rd6;\n"
        "    ld.shared.f32 %f5, [%rd5]; fma.rn.f32 %f3, %f4, %f5, %f3;\n"
        "    add.u32 %r8, %r8, 64; bra $Lrc;\n"
        "$Lrc_dn:\n");
    ops_nv_emit_wg64_sum_f32(&s, "%f3", "osp_r");
    ops_sb_puts(&s,
        "    setp.eq.u32 %p1, %r7, 0;\n"
        "    @!%p1 bra.uni $Lrr_n;\n"
        "    shl.b32 %r9, %r10, 2; mov.u64 %rd5, _y; cvt.u64.u32 %rd6, %r9; add.u64 %rd5, %rd5, %rd6;\n"
        "    st.shared.f32 [%rd5], %f3;\n"
        "$Lrr_n:\n"
        "    add.u32 %r10, %r10, 1; bra.uni $Lrr;\n"
        "$Lstat:\n"
        "    bar.sync 0;\n"
        "    mov.f32 %f4, 0F00000000; mov.f32 %f5, 0F00000000;\n"
        "    mov.f32 %f6, 0Fff7fffff; mov.f32 %f7, 0Fff7fffff;\n"
        "    mov.u32 %r8, %r7;\n"
        "$Lst:\n"
        "    setp.ge.u32 %p0, %r8, %r2; @%p0 bra $Lst_dn;\n"
        "    shl.b32 %r9, %r8, 2; mov.u64 %rd5, _y; cvt.u64.u32 %rd6, %r9; add.u64 %rd5, %rd5, %rd6;\n"
        "    ld.shared.f32 %f2, [%rd5];\n"
        "    add.f32 %f4, %f4, %f2; fma.rn.f32 %f5, %f2, %f2, %f5;\n"
        "    neg.f32 %f3, %f2; max.f32 %f6, %f6, %f3; max.f32 %f7, %f7, %f2;\n"
        "    add.u32 %r8, %r8, 64; bra $Lst;\n"
        "$Lst_dn:\n");
    ops_nv_emit_wg64_sum_f32(&s, "%f4", "osp_s1");
    ops_nv_emit_wg64_sum_f32(&s, "%f5", "osp_s2");
    ops_nv_emit_wg64_max_f32(&s, "%f6", "osp_mn");
    ops_nv_emit_wg64_max_f32(&s, "%f7", "osp_mx");
    ops_sb_puts(&s,
        "    neg.f32 %f6, %f6;\n" /* lo = min, f7 = hi = max */
        "    setp.le.f32 %p0, %f0, 0F00000000; @%p0 bra.uni $Lr_ok;\n"
        "    mul.f32 %f4, %f4, %f1; mul.f32 %f5, %f5, %f1;\n"
        "    mul.f32 %f8, %f4, %f4; sub.f32 %f5, %f5, %f8; max.f32 %f5, %f5, 0F00000000;\n"
        "    sqrt.approx.f32 %f5, %f5; mul.f32 %f5, %f5, %f0;\n"
        "    sub.f32 %f6, %f4, %f5; add.f32 %f7, %f4, %f5;\n"
        "$Lr_ok:\n"
        "    sub.f32 %f8, %f7, %f6; max.f32 %f8, %f8, 0F00000000; mul.f32 %f8, %f8, 0F3eaaaaab;\n"
        "    cvt.rn.f16.f32 %h0, %f8; cvt.rn.f16.f32 %h1, %f6;\n"
        "    setp.eq.u32 %p0, %r7, 0;\n"
        "    @!%p0 bra.uni $Lh_ok;\n"
        "    st.global.b16 [%rd2+0], %h0; st.global.b16 [%rd2+2], %h1;\n"
        "$Lh_ok:\n"
        "    cvt.f32.f16 %f8, %h0; cvt.f32.f16 %f6, %h1;\n"
        "    setp.gt.f32 %p0, %f8, 0F0d800000; rcp.rn.f32 %f9, %f8; selp.f32 %f9, %f9, 0F00000000, %p0;\n"
        "    mov.u32 %r8, %r7;\n"
        "$Lq:\n"
        "    setp.ge.u32 %p0, %r8, %r2; @%p0 bra $Lq_dn;\n"
        "    shl.b32 %r9, %r8, 2; cvt.u64.u32 %rd6, %r9;\n"
        "    mov.u64 %rd5, _y; add.u64 %rd5, %rd5, %rd6; ld.shared.f32 %f2, [%rd5];\n"
        "    sub.f32 %f2, %f2, %f6; mul.f32 %f2, %f2, %f9;\n"
        "    max.f32 %f2, %f2, 0F00000000; min.f32 %f2, %f2, 0F40400000;\n"
        "    cvt.rni.s32.f32 %rs0, %f2;\n"
        "    mov.u64 %rd5, _q; add.u64 %rd5, %rd5, %rd6; st.shared.u32 [%rd5], %rs0;\n"
        "    add.u32 %r8, %r8, 64; bra $Lq;\n"
        "$Lq_dn:\n"
        "    bar.sync 0;\n"
        "    shr.u32 %r10, %r2, 2; setp.ge.u32 %p0, %r7, %r10; @%p0 bra $Ldone;\n"
        "    shl.b32 %r9, %r7, 4; mov.u64 %rd5, _q; cvt.u64.u32 %rd6, %r9; add.u64 %rd5, %rd5, %rd6;\n"
        "    ld.shared.u32 %r11, [%rd5+0]; ld.shared.u32 %r12, [%rd5+4];\n"
        "    ld.shared.u32 %r13, [%rd5+8]; ld.shared.u32 %r14, [%rd5+12];\n"
        "    shl.b32 %r12, %r12, 2; shl.b32 %r13, %r13, 4; shl.b32 %r14, %r14, 6;\n"
        "    or.b32 %r11, %r11, %r12; or.b32 %r13, %r13, %r14; or.b32 %r11, %r11, %r13;\n"
        "    add.u32 %r9, %r7, 4; cvt.u64.u32 %rd4, %r9; add.u64 %rd4, %rd2, %rd4;\n"
        "    st.global.u8 [%rd4], %r11;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_kv_oscar_decode(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_kv_oscar_decode", 96u, 64u);
    ops_sb_puts(&s,
        "    .shared .align 4 .b8 _red[8];\n"
        "    .shared .align 4 .b8 _qo[1024];\n"
        "    .shared .align 4 .b8 _qr[1024];\n"
        "    .shared .align 4 .b8 _ar[1024];\n"
        "    .shared .align 4 .b8 _ae[1024];\n"
        "    .reg .pred %p<8>, %p_rt0;\n"
        "    .reg .b16 %h<2>;\n"
        "    .reg .u32 %r<20>, %r_rt<3>;\n"
        "    .reg .u64 %rd<16>;\n"
        "    .reg .f32 %f<18>, %f_rt0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* q_va */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* k_va */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* v_va */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* rot_k_va */
        "    ld.param.u64 %rd4, [ka+32];\n"  /* rot_v_va */
        "    ld.param.u64 %rd5, [ka+40];\n"  /* k_ex_va */
        "    ld.param.u64 %rd6, [ka+48];\n"  /* v_ex_va */
        "    ld.param.u64 %rd7, [ka+56];\n"  /* out_va */
        "    ld.param.u32 %r0,  [ka+64];\n"  /* gqa */
        "    ld.param.u32 %r1,  [ka+68];\n"  /* n_kv */
        "    ld.param.u32 %r2,  [ka+72];\n"  /* d */
        "    ld.param.u32 %r3,  [ka+76];\n"  /* stride */
        "    ld.param.f32 %f0,  [ka+80];\n"  /* scale */
        "    ld.param.u32 %r4,  [ka+84];\n"  /* n_sink */
        "    ld.param.u32 %r5,  [ka+88];\n"  /* n_recent */
        "    ld.param.u32 %r6,  [ka+92];\n"  /* flags */
        "    mov.u32 %r7, %ctaid.x; mov.u32 %r8, %tid.x; div.u32 %r9, %r7, %r0;\n"
        "    mul.lo.u32 %r10, %r7, %r2; mad.wide.u32 %rd0, %r10, 4, %rd0; mad.wide.u32 %rd7, %r10, 4, %rd7;\n"
        "    mul.lo.u32 %r10, %r9, %r1; mad.wide.u32 %rd1, %r10, %r3, %rd1; mad.wide.u32 %rd2, %r10, %r3, %rd2;\n"
        "    mul.lo.u32 %r11, %r10, %r2; mad.wide.u32 %rd5, %r11, 2, %rd5; mad.wide.u32 %rd6, %r11, 2, %rd6;\n"
        "    mul.lo.u32 %r11, %r2, %r2; mul.lo.u32 %r11, %r11, %r9;\n"
        "    mad.wide.u32 %rd3, %r11, 4, %rd3; mad.wide.u32 %rd4, %r11, 4, %rd4;\n"
        "    and.b32 %r12, %r6, 1; setp.ne.u32 %p1, %r12, 0;\n" /* has_rk */
        "    and.b32 %r12, %r6, 2; setp.ne.u32 %p2, %r12, 0;\n" /* has_rv */
        "    and.b32 %r12, %r6, 4; setp.ne.u32 %p3, %r12, 0;\n" /* has_ex */
        "    setp.lt.u32 %p4, %r5, %r1; sub.u32 %r13, %r1, %r5; selp.u32 %r13, %r13, 0, %p4;\n"
        "    setp.eq.u32 %p4, %r5, 0; selp.u32 %r13, %r1, %r13, %p4;\n" /* recent_start */
        "    mov.u32 %r14, %r8;\n"
        "$Lql:\n"
        "    setp.ge.u32 %p0, %r14, %r2; @%p0 bra $Lql_dn;\n"
        "    mad.wide.u32 %rd8, %r14, 4, %rd0; ld.global.f32 %f2, [%rd8];\n"
        "    shl.b32 %r15, %r14, 2; cvt.u64.u32 %rd9, %r15;\n"
        "    mov.u64 %rd10, _qo; add.u64 %rd10, %rd10, %rd9; st.shared.f32 [%rd10], %f2;\n"
        "    mov.u64 %rd10, _qr; add.u64 %rd10, %rd10, %rd9; st.shared.f32 [%rd10], %f2;\n"
        "    mov.u64 %rd10, _ar; add.u64 %rd10, %rd10, %rd9; st.shared.f32 [%rd10], 0F00000000;\n"
        "    mov.u64 %rd10, _ae; add.u64 %rd10, %rd10, %rd9; st.shared.f32 [%rd10], 0F00000000;\n"
        "    add.u32 %r14, %r14, 64; bra $Lql;\n"
        "$Lql_dn:\n"
        "    bar.sync 0;\n"
        "    @!%p1 bra.uni $Lt_go;\n"
        "    mov.u32 %r15, 0;\n"
        "$Lqr:\n"
        "    setp.ge.u32 %p0, %r15, %r2; @%p0 bra.uni $Lt_go;\n"
        "    mov.f32 %f3, 0F00000000; mov.u32 %r14, %r8;\n"
        "    mul.lo.u32 %r16, %r15, %r2; mad.wide.u32 %rd8, %r16, 4, %rd3;\n"
        "$Lqrc:\n"
        "    setp.ge.u32 %p4, %r14, %r2; @%p4 bra $Lqrc_dn;\n"
        "    mad.wide.u32 %rd9, %r14, 4, %rd8; ld.global.f32 %f4, [%rd9];\n"
        "    shl.b32 %r16, %r14, 2; mov.u64 %rd10, _qo; cvt.u64.u32 %rd11, %r16; add.u64 %rd10, %rd10, %rd11;\n"
        "    ld.shared.f32 %f5, [%rd10]; fma.rn.f32 %f3, %f4, %f5, %f3; add.u32 %r14, %r14, 64; bra $Lqrc;\n"
        "$Lqrc_dn:\n");
    ops_nv_emit_wg64_sum_f32(&s, "%f3", "osd_qr");
    ops_sb_puts(&s,
        "    setp.eq.u32 %p4, %r8, 0; @!%p4 bra.uni $Lqr_n;\n"
        "    shl.b32 %r16, %r15, 2; mov.u64 %rd10, _qr; cvt.u64.u32 %rd11, %r16; add.u64 %rd10, %rd10, %rd11;\n"
        "    st.shared.f32 [%rd10], %f3;\n"
        "$Lqr_n:\n"
        "    add.u32 %r15, %r15, 1; bra.uni $Lqr;\n"
        "$Lt_go:\n"
        "    bar.sync 0;\n"
        "    mov.f32 %f10, 0Ff1a10000; mov.f32 %f11, 0F00000000; mov.u32 %r15, 0;\n"
        "$Lt:\n"
        "    setp.ge.u32 %p0, %r15, %r1; @%p0 bra.uni $Lt_dn;\n"
        "    setp.lt.u32 %p4, %r15, %r4; setp.ge.u32 %p5, %r15, %r13; or.pred %p4, %p4, %p5; and.pred %p4, %p4, %p3;\n"
        "    mov.f32 %f6, 0F00000000;\n"
        "    @%p4 bra.uni $Lkex;\n"
        "    mad.wide.u32 %rd8, %r15, %r3, %rd1;\n"
        "    ld.global.b16 %h0, [%rd8+0]; cvt.f32.f16 %f4, %h0;\n"
        "    ld.global.b16 %h1, [%rd8+2]; cvt.f32.f16 %f5, %h1;\n"
        "    mov.u32 %r14, %r8;\n"
        "$Lki:\n"
        "    setp.ge.u32 %p0, %r14, %r2; @%p0 bra $Lk_red;\n"
        "    shl.b32 %r16, %r14, 2; mov.u64 %rd10, _qr; cvt.u64.u32 %rd11, %r16; add.u64 %rd10, %rd10, %rd11;\n"
        "    ld.shared.f32 %f7, [%rd10];\n"
        "    shr.u32 %r16, %r14, 2; add.u32 %r16, %r16, 4;\n"
        "    cvt.u64.u32 %rd9, %r16; add.u64 %rd9, %rd8, %rd9; ld.global.u8 %r17, [%rd9];\n"
        "    and.b32 %r18, %r14, 3; shl.b32 %r18, %r18, 1; shr.u32 %r17, %r17, %r18; and.b32 %r17, %r17, 3;\n"
        "    cvt.rn.f32.u32 %f8, %r17; fma.rn.f32 %f8, %f8, %f4, %f5; fma.rn.f32 %f6, %f7, %f8, %f6;\n"
        "    add.u32 %r14, %r14, 64; bra $Lki;\n"
        "$Lkex:\n"
        "    mul.lo.u32 %r16, %r15, %r2; mad.wide.u32 %rd8, %r16, 2, %rd5; mov.u32 %r14, %r8;\n"
        "$Lkel:\n"
        "    setp.ge.u32 %p0, %r14, %r2; @%p0 bra $Lk_red;\n"
        "    shl.b32 %r16, %r14, 2; mov.u64 %rd10, _qo; cvt.u64.u32 %rd11, %r16; add.u64 %rd10, %rd10, %rd11;\n"
        "    ld.shared.f32 %f7, [%rd10];\n"
        "    mad.wide.u32 %rd9, %r14, 2, %rd8; ld.global.b16 %h0, [%rd9]; cvt.f32.f16 %f8, %h0;\n"
        "    fma.rn.f32 %f6, %f7, %f8, %f6; add.u32 %r14, %r14, 64; bra $Lkel;\n"
        "$Lk_red:\n");
    ops_nv_emit_wg64_sum_f32(&s, "%f6", "osd_kd");
    ops_sb_puts(&s,
        "    mul.f32 %f6, %f6, %f0;\n"
        "    max.f32 %f12, %f10, %f6;\n"
        "    sub.f32 %f13, %f10, %f12; mul.f32 %f13, %f13, 0F3fb8aa3b; ex2.approx.f32 %f13, %f13;\n"
        "    setp.eq.f32 %p0, %f11, 0F00000000; selp.f32 %f13, 0F00000000, %f13, %p0;\n"
        "    sub.f32 %f14, %f6, %f12; mul.f32 %f14, %f14, 0F3fb8aa3b; ex2.approx.f32 %f14, %f14;\n"
        "    fma.rn.f32 %f11, %f11, %f13, %f14; mov.f32 %f10, %f12;\n"
        "    @%p4 bra.uni $Lvex;\n"
        "    mad.wide.u32 %rd8, %r15, %r3, %rd2;\n"
        "    ld.global.b16 %h0, [%rd8+0]; cvt.f32.f16 %f4, %h0; mul.f32 %f4, %f4, %f14;\n"
        "    ld.global.b16 %h1, [%rd8+2]; cvt.f32.f16 %f5, %h1; mul.f32 %f5, %f5, %f14;\n"
        "    mov.u32 %r14, %r8;\n"
        "$Lvi:\n"
        "    setp.ge.u32 %p0, %r14, %r2; @%p0 bra $Lt_nx;\n"
        "    shl.b32 %r16, %r14, 2; cvt.u64.u32 %rd11, %r16;\n"
        "    mov.u64 %rd10, _ar; add.u64 %rd10, %rd10, %rd11; ld.shared.f32 %f7, [%rd10]; mul.f32 %f7, %f7, %f13;\n"
        "    mov.u64 %rd12, _ae; add.u64 %rd12, %rd12, %rd11; ld.shared.f32 %f9, [%rd12]; mul.f32 %f9, %f9, %f13; st.shared.f32 [%rd12], %f9;\n"
        "    shr.u32 %r16, %r14, 2; add.u32 %r16, %r16, 4;\n"
        "    cvt.u64.u32 %rd9, %r16; add.u64 %rd9, %rd8, %rd9; ld.global.u8 %r17, [%rd9];\n"
        "    and.b32 %r18, %r14, 3; shl.b32 %r18, %r18, 1; shr.u32 %r17, %r17, %r18; and.b32 %r17, %r17, 3;\n"
        "    cvt.rn.f32.u32 %f8, %r17; add.f32 %f7, %f7, %f5; fma.rn.f32 %f7, %f8, %f4, %f7;\n"
        "    st.shared.f32 [%rd10], %f7; add.u32 %r14, %r14, 64; bra $Lvi;\n"
        "$Lvex:\n"
        "    mul.lo.u32 %r16, %r15, %r2; mad.wide.u32 %rd8, %r16, 2, %rd6; mov.u32 %r14, %r8;\n"
        "$Lvel:\n"
        "    setp.ge.u32 %p0, %r14, %r2; @%p0 bra $Lt_nx;\n"
        "    shl.b32 %r16, %r14, 2; cvt.u64.u32 %rd11, %r16;\n"
        "    mov.u64 %rd10, _ar; add.u64 %rd10, %rd10, %rd11; ld.shared.f32 %f7, [%rd10]; mul.f32 %f7, %f7, %f13; st.shared.f32 [%rd10], %f7;\n"
        "    mov.u64 %rd12, _ae; add.u64 %rd12, %rd12, %rd11; ld.shared.f32 %f9, [%rd12]; mul.f32 %f9, %f9, %f13;\n"
        "    mad.wide.u32 %rd9, %r14, 2, %rd8; ld.global.b16 %h0, [%rd9]; cvt.f32.f16 %f8, %h0;\n"
        "    fma.rn.f32 %f9, %f14, %f8, %f9; st.shared.f32 [%rd12], %f9; add.u32 %r14, %r14, 64; bra $Lvel;\n"
        "$Lt_nx:\n"
        "    add.u32 %r15, %r15, 1; bra.uni $Lt;\n"
        "$Lt_dn:\n"
        "    bar.sync 0;\n"
        "    max.f32 %f11, %f11, 0F0d800000; rcp.rn.f32 %f15, %f11;\n"
        "    mov.u32 %r14, %r8;\n"
        "$Lout:\n"
        "    setp.ge.u32 %p0, %r14, %r2; @%p0 bra $Ldone;\n"
        "    shl.b32 %r16, %r14, 2; cvt.u64.u32 %rd11, %r16;\n"
        "    mov.u64 %rd12, _ae; add.u64 %rd12, %rd12, %rd11; ld.shared.f32 %f9, [%rd12];\n"
        "    @%p2 bra $Lurv;\n"
        "    mov.u64 %rd10, _ar; add.u64 %rd10, %rd10, %rd11; ld.shared.f32 %f7, [%rd10];\n"
        "    add.f32 %f9, %f9, %f7; bra $Lost;\n"
        "$Lurv:\n"
        "    mov.u32 %r15, 0;\n"
        "$Luvr:\n"
        "    setp.ge.u32 %p5, %r15, %r2; @%p5 bra $Lost;\n"
        "    shl.b32 %r17, %r15, 2; mov.u64 %rd10, _ar; cvt.u64.u32 %rd13, %r17; add.u64 %rd10, %rd10, %rd13;\n"
        "    ld.shared.f32 %f7, [%rd10];\n"
        "    mul.lo.u32 %r18, %r15, %r2; add.u32 %r18, %r18, %r14; mad.wide.u32 %rd9, %r18, 4, %rd4;\n"
        "    ld.global.f32 %f8, [%rd9]; fma.rn.f32 %f9, %f7, %f8, %f9; add.u32 %r15, %r15, 1; bra $Luvr;\n"
        "$Lost:\n"
        "    mul.f32 %f9, %f9, %f15; mad.wide.u32 %rd9, %r14, 4, %rd7; st.global.f32 [%rd9], %f9;\n"
        "    add.u32 %r14, %r14, 64; bra $Lout;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_kv_2kb_encode(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_kv_2kb_encode", 32u, 64u);
    ops_sb_puts(&s,
        "    .shared .align 4 .b8 _q[128];\n"
        "    .reg .pred %p<3>;\n"
        "    .reg .b16 %h<2>;\n"
        "    .reg .u32 %r<12>;\n"
        "    .reg .s32 %rs<2>;\n"
        "    .reg .u64 %rd<6>;\n"
        "    .reg .f32 %f<8>;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* z_va */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* dst_va */
        "    ld.param.u32 %r0,  [ka+16];\n"  /* d_lat */
        "    ld.param.u32 %r1,  [ka+24];\n"  /* tok_stride */
        "    mov.u32 %r2, %ctaid.x; mov.u32 %r3, %ctaid.y; mov.u32 %r4, %tid.x;\n"
        "    setp.ge.u32 %p0, %r4, 32; @%p0 bra.uni $Ldone;\n"
        "    mul.lo.u32 %r5, %r3, %r0; shl.b32 %r6, %r2, 5; add.u32 %r5, %r5, %r6; add.u32 %r5, %r5, %r4;\n"
        "    mad.wide.u32 %rd2, %r5, 4, %rd0; ld.global.f32 %f0, [%rd2];\n"
        "    abs.f32 %f1, %f0;\n"
        "    mov.b32 %r7, %f1; shfl.sync.bfly.b32 %r8, %r7, 16, 0x1f, 0xffffffff; mov.b32 %f2, %r8; max.f32 %f1, %f1, %f2;\n"
        "    mov.b32 %r7, %f1; shfl.sync.bfly.b32 %r8, %r7, 8,  0x1f, 0xffffffff; mov.b32 %f2, %r8; max.f32 %f1, %f1, %f2;\n"
        "    mov.b32 %r7, %f1; shfl.sync.bfly.b32 %r8, %r7, 4,  0x1f, 0xffffffff; mov.b32 %f2, %r8; max.f32 %f1, %f1, %f2;\n"
        "    mov.b32 %r7, %f1; shfl.sync.bfly.b32 %r8, %r7, 2,  0x1f, 0xffffffff; mov.b32 %f2, %r8; max.f32 %f1, %f1, %f2;\n"
        "    mov.b32 %r7, %f1; shfl.sync.bfly.b32 %r8, %r7, 1,  0x1f, 0xffffffff; mov.b32 %f2, %r8; max.f32 %f1, %f1, %f2;\n"
        "    mul.f32 %f1, %f1, 0F3e124925; cvt.rn.f16.f32 %h0, %f1; cvt.f32.f16 %f2, %h0;\n"
        "    mul.lo.u32 %r5, %r3, %r1; mul.lo.u32 %r6, %r2, 18; add.u32 %r5, %r5, %r6;\n"
        "    cvt.u64.u32 %rd3, %r5; add.u64 %rd1, %rd1, %rd3;\n"
        "    setp.eq.u32 %p1, %r4, 0; @%p1 st.global.b16 [%rd1+0], %h0;\n"
        "    setp.gt.f32 %p1, %f2, 0F0d800000; rcp.rn.f32 %f3, %f2; selp.f32 %f3, %f3, 0F00000000, %p1;\n"
        "    mul.f32 %f0, %f0, %f3; add.f32 %f0, %f0, 0F41000000;\n"
        "    max.f32 %f0, %f0, 0F00000000; min.f32 %f0, %f0, 0F41700000;\n"
        "    cvt.rni.s32.f32 %rs0, %f0;\n"
        "    shl.b32 %r7, %r4, 2; mov.u64 %rd4, _q; cvt.u64.u32 %rd5, %r7; add.u64 %rd4, %rd4, %rd5;\n"
        "    st.shared.u32 [%rd4], %rs0; bar.sync 0;\n"
        "    setp.ge.u32 %p1, %r4, 16; @%p1 bra $Ldone;\n"
        "    ld.shared.u32 %r8, [%rd4+64]; shl.b32 %r8, %r8, 4; or.b32 %r9, %rs0, %r8;\n"
        "    add.u32 %r10, %r4, 2; cvt.u64.u32 %rd3, %r10; add.u64 %rd3, %rd1, %rd3;\n"
        "    st.global.u8 [%rd3], %r9;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

static char *gen_nv_kv_2kb_decode(void) {
    struct ops_sb s = {0};
    ops_nv_ptx_header(&s, "ops_kv_2kb_decode", 112u, 64u);
    ops_sb_puts(&s,
        "    .shared .align 4 .b8 _red[8];\n"
        "    .shared .align 4 .b8 _q[1024];\n"
        "    .shared .align 4 .b8 _ae[1024];\n"
        "    .reg .pred %p<6>, %p_rt0;\n"
        "    .reg .b16 %h<2>;\n"
        "    .reg .u32 %r<24>, %r_rt<3>;\n"
        "    .reg .s32 %rs<2>;\n"
        "    .reg .u64 %rd<16>;\n"
        "    .reg .f32 %f<16>, %f_rt0;\n"
        "    ld.param.u64 %rd0, [ka+0];\n"   /* q_va */
        "    ld.param.u64 %rd1, [ka+8];\n"   /* codes_va */
        "    ld.param.u64 %rd2, [ka+16];\n"  /* wk_va */
        "    ld.param.u64 %rd3, [ka+24];\n"  /* wv_va */
        "    ld.param.u64 %rd4, [ka+32];\n"  /* k_ex_va */
        "    ld.param.u64 %rd5, [ka+40];\n"  /* v_ex_va */
        "    ld.param.u64 %rd6, [ka+48];\n"  /* scr_va */
        "    ld.param.u64 %rd7, [ka+56];\n"  /* out_va */
        "    ld.param.u32 %r0,  [ka+64];\n"  /* gqa */
        "    ld.param.u32 %r1,  [ka+68];\n"  /* n_kv */
        "    ld.param.u32 %r2,  [ka+72];\n"  /* d_head */
        "    ld.param.u32 %r3,  [ka+76];\n"  /* n_lat_blocks */
        "    ld.param.u32 %r4,  [ka+80];\n"  /* slice_off */
        "    ld.param.u32 %r5,  [ka+84];\n"  /* slice_blocks */
        "    ld.param.u32 %r6,  [ka+88];\n"  /* tok_stride */
        "    ld.param.f32 %f0,  [ka+92];\n"  /* scale */
        "    ld.param.u32 %r7,  [ka+96];\n"  /* n_sink */
        "    ld.param.u32 %r8,  [ka+100];\n" /* n_recent */
        "    ld.param.u32 %r9,  [ka+104];\n" /* has_exact */
        "    mov.u32 %r10, %ctaid.x; mov.u32 %r11, %tid.x; div.u32 %r12, %r10, %r0;\n"
        "    shl.b32 %r13, %r5, 5;\n" /* d_slice */
        "    mul.lo.u32 %r14, %r10, %r2; mad.wide.u32 %rd0, %r14, 4, %rd0; mad.wide.u32 %rd7, %r14, 4, %rd7;\n"
        "    mul.lo.u32 %r14, %r12, %r13; mul.lo.u32 %r14, %r14, %r2;\n"
        "    mad.wide.u32 %rd2, %r14, 4, %rd2; mad.wide.u32 %rd3, %r14, 4, %rd3;\n"
        "    mul.lo.u32 %r14, %r12, %r1; mul.lo.u32 %r14, %r14, %r2;\n"
        "    mad.wide.u32 %rd4, %r14, 2, %rd4; mad.wide.u32 %rd5, %r14, 2, %rd5;\n"
        "    shl.b32 %r14, %r13, 1; mul.lo.u32 %r14, %r14, %r10; mad.wide.u32 %rd6, %r14, 4, %rd6;\n"
        "    mad.wide.u32 %rd8, %r13, 4, %rd6;\n" /* z_code = scr + d_slice */
        "    setp.ne.u32 %p1, %r9, 0;\n"
        "    setp.lt.u32 %p2, %r8, %r1; sub.u32 %r15, %r1, %r8; selp.u32 %r15, %r15, 0, %p2;\n"
        "    setp.eq.u32 %p2, %r8, 0; selp.u32 %r15, %r1, %r15, %p2;\n" /* recent_start */
        "    mov.u32 %r16, %r11;\n"
        "$Lql:\n"
        "    setp.ge.u32 %p0, %r16, %r2; @%p0 bra $Lql_dn;\n"
        "    mad.wide.u32 %rd9, %r16, 4, %rd0; ld.global.f32 %f2, [%rd9];\n"
        "    shl.b32 %r17, %r16, 2; cvt.u64.u32 %rd10, %r17;\n"
        "    mov.u64 %rd11, _q;  add.u64 %rd11, %rd11, %rd10; st.shared.f32 [%rd11], %f2;\n"
        "    mov.u64 %rd11, _ae; add.u64 %rd11, %rd11, %rd10; st.shared.f32 [%rd11], 0F00000000;\n"
        "    add.u32 %r16, %r16, 64; bra $Lql;\n"
        "$Lql_dn:\n"
        "    bar.sync 0;\n"
        "    mov.u32 %r16, %r11;\n"
        "$Lqf:\n");
    ops_sb_puts(&s,
        "    setp.ge.u32 %p0, %r16, %r13; @%p0 bra $Lqf_dn;\n"
        "    mov.f32 %f2, 0F00000000; mov.u32 %r17, 0;\n"
        "    mul.lo.u32 %r18, %r16, %r2; mad.wide.u32 %rd9, %r18, 4, %rd2;\n"
        "$Lqfi:\n"
        "    setp.ge.u32 %p2, %r17, %r2; @%p2 bra $Lqfi_dn;\n"
        "    shl.b32 %r19, %r17, 2; mov.u64 %rd11, _q; cvt.u64.u32 %rd10, %r19; add.u64 %rd11, %rd11, %rd10;\n"
        "    ld.shared.f32 %f3, [%rd11]; mad.wide.u32 %rd12, %r17, 4, %rd9; ld.global.f32 %f4, [%rd12];\n"
        "    fma.rn.f32 %f2, %f3, %f4, %f2; add.u32 %r17, %r17, 1; bra $Lqfi;\n"
        "$Lqfi_dn:\n"
        "    mad.wide.u32 %rd9, %r16, 4, %rd6; st.global.f32 [%rd9], %f2;\n"
        "    mad.wide.u32 %rd9, %r16, 4, %rd8; st.global.f32 [%rd9], 0F00000000;\n"
        "    add.u32 %r16, %r16, 64; bra $Lqf;\n"
        "$Lqf_dn:\n"
        "    bar.sync 0;\n"
        "    mov.f32 %f10, 0Ff1a10000; mov.f32 %f11, 0F00000000; mov.u32 %r16, 0;\n"
        "$Lt:\n"
        "    setp.ge.u32 %p0, %r16, %r1; @%p0 bra.uni $Lt_dn;\n"
        "    setp.lt.u32 %p2, %r16, %r7; setp.ge.u32 %p3, %r16, %r15; or.pred %p2, %p2, %p3; and.pred %p2, %p2, %p1;\n"
        "    mov.f32 %f6, 0F00000000;\n"
        "    @%p2 bra.uni $Lkex;\n"
        "    mad.wide.u32 %rd9, %r16, %r6, %rd1; mov.u32 %r17, 0;\n"
        "$Lkb:\n"
        "    setp.ge.u32 %p0, %r17, %r5; @%p0 bra $Lk_red;\n"
        "    setp.ge.u32 %p3, %r11, 32; @%p3 bra $Lkb_n;\n"
        "    add.u32 %r18, %r4, %r17; rem.u32 %r18, %r18, %r3; mul.lo.u32 %r19, %r18, 18;\n"
        "    cvt.u64.u32 %rd10, %r19; add.u64 %rd10, %rd9, %rd10;\n"
        "    ld.global.b16 %h0, [%rd10+0]; cvt.f32.f16 %f3, %h0;\n"
        "    and.b32 %r20, %r11, 15; add.u32 %r20, %r20, 2;\n"
        "    cvt.u64.u32 %rd11, %r20; add.u64 %rd11, %rd10, %rd11; ld.global.u8 %r21, [%rd11];\n"
        "    shr.u32 %r22, %r11, 4; shl.b32 %r22, %r22, 2; shr.u32 %r21, %r21, %r22; and.b32 %r21, %r21, 15;\n"
        "    sub.s32 %rs0, %r21, 8; cvt.rn.f32.s32 %f4, %rs0; mul.f32 %f4, %f4, %f3;\n"
        "    shl.b32 %r23, %r17, 5; add.u32 %r23, %r23, %r11; mad.wide.u32 %rd12, %r23, 4, %rd6;\n"
        "    ld.global.f32 %f5, [%rd12]; fma.rn.f32 %f6, %f5, %f4, %f6;\n"
        "$Lkb_n:\n"
        "    add.u32 %r17, %r17, 1; bra $Lkb;\n"
        "$Lkex:\n"
        "    mul.lo.u32 %r18, %r16, %r2; mad.wide.u32 %rd9, %r18, 2, %rd4; mov.u32 %r17, %r11;\n"
        "$Lkel:\n"
        "    setp.ge.u32 %p0, %r17, %r2; @%p0 bra $Lk_red;\n"
        "    shl.b32 %r19, %r17, 2; mov.u64 %rd11, _q; cvt.u64.u32 %rd10, %r19; add.u64 %rd11, %rd11, %rd10;\n"
        "    ld.shared.f32 %f3, [%rd11]; mad.wide.u32 %rd12, %r17, 2, %rd9; ld.global.b16 %h0, [%rd12]; cvt.f32.f16 %f4, %h0;\n"
        "    fma.rn.f32 %f6, %f3, %f4, %f6; add.u32 %r17, %r17, 64; bra $Lkel;\n"
        "$Lk_red:\n");
    ops_nv_emit_wg64_sum_f32(&s, "%f6", "k2d_kd");
    ops_sb_puts(&s,
        "    mul.f32 %f6, %f6, %f0;\n"
        "    max.f32 %f12, %f10, %f6;\n"
        "    sub.f32 %f13, %f10, %f12; mul.f32 %f13, %f13, 0F3fb8aa3b; ex2.approx.f32 %f13, %f13;\n"
        "    setp.eq.f32 %p0, %f11, 0F00000000; selp.f32 %f13, 0F00000000, %f13, %p0;\n"
        "    sub.f32 %f14, %f6, %f12; mul.f32 %f14, %f14, 0F3fb8aa3b; ex2.approx.f32 %f14, %f14;\n"
        "    fma.rn.f32 %f11, %f11, %f13, %f14; mov.f32 %f10, %f12;\n"
        "    mov.u32 %r17, %r11;\n"
        "$Lae_r:\n"
        "    setp.ge.u32 %p0, %r17, %r2; @%p0 bra $Lae_dn;\n"
        "    shl.b32 %r19, %r17, 2; mov.u64 %rd11, _ae; cvt.u64.u32 %rd10, %r19; add.u64 %rd11, %rd11, %rd10;\n"
        "    ld.shared.f32 %f3, [%rd11]; mul.f32 %f3, %f3, %f13;\n"
        "    @!%p2 bra $Lae_st;\n"
        "    mul.lo.u32 %r18, %r16, %r2; mad.wide.u32 %rd9, %r18, 2, %rd5;\n"
        "    mad.wide.u32 %rd12, %r17, 2, %rd9; ld.global.b16 %h0, [%rd12]; cvt.f32.f16 %f4, %h0;\n"
        "    fma.rn.f32 %f3, %f14, %f4, %f3;\n"
        "$Lae_st:\n"
        "    st.shared.f32 [%rd11], %f3; add.u32 %r17, %r17, 64; bra $Lae_r;\n"
        "$Lae_dn:\n"
        "    mad.wide.u32 %rd9, %r16, %r6, %rd1; mov.u32 %r17, 0;\n"
        "$Lzb:\n"
        "    setp.ge.u32 %p0, %r17, %r5; @%p0 bra $Lt_nx;\n"
        "    setp.ge.u32 %p3, %r11, 32; @%p3 bra $Lzb_n;\n"
        "    shl.b32 %r23, %r17, 5; add.u32 %r23, %r23, %r11; mad.wide.u32 %rd12, %r23, 4, %rd8;\n"
        "    ld.global.f32 %f5, [%rd12]; mul.f32 %f5, %f5, %f13;\n"
        "    @%p2 bra $Lzb_st;\n"
        "    add.u32 %r18, %r4, %r17; rem.u32 %r18, %r18, %r3; mul.lo.u32 %r19, %r18, 18;\n"
        "    cvt.u64.u32 %rd10, %r19; add.u64 %rd10, %rd9, %rd10;\n"
        "    ld.global.b16 %h0, [%rd10+0]; cvt.f32.f16 %f3, %h0;\n"
        "    and.b32 %r20, %r11, 15; add.u32 %r20, %r20, 2;\n"
        "    cvt.u64.u32 %rd11, %r20; add.u64 %rd11, %rd10, %rd11; ld.global.u8 %r21, [%rd11];\n"
        "    shr.u32 %r22, %r11, 4; shl.b32 %r22, %r22, 2; shr.u32 %r21, %r21, %r22; and.b32 %r21, %r21, 15;\n"
        "    sub.s32 %rs0, %r21, 8; cvt.rn.f32.s32 %f4, %rs0; mul.f32 %f4, %f4, %f3;\n"
        "    fma.rn.f32 %f5, %f14, %f4, %f5;\n"
        "$Lzb_st:\n"
        "    st.global.f32 [%rd12], %f5;\n"
        "$Lzb_n:\n"
        "    add.u32 %r17, %r17, 1; bra $Lzb;\n"
        "$Lt_nx:\n"
        "    add.u32 %r16, %r16, 1; bra.uni $Lt;\n"
        "$Lt_dn:\n"
        "    bar.sync 0;\n"
        "    max.f32 %f11, %f11, 0F0d800000; rcp.rn.f32 %f15, %f11; mov.u32 %r16, %r11;\n"
        "$Lout:\n"
        "    setp.ge.u32 %p0, %r16, %r2; @%p0 bra $Ldone;\n"
        "    shl.b32 %r19, %r16, 2; mov.u64 %rd11, _ae; cvt.u64.u32 %rd10, %r19; add.u64 %rd11, %rd11, %rd10;\n"
        "    ld.shared.f32 %f3, [%rd11]; mov.u32 %r17, 0;\n"
        "$Loj:\n"
        "    setp.ge.u32 %p2, %r17, %r13; @%p2 bra $Loj_dn;\n"
        "    mad.wide.u32 %rd12, %r17, 4, %rd8; ld.global.f32 %f4, [%rd12];\n"
        "    mul.lo.u32 %r18, %r17, %r2; add.u32 %r18, %r18, %r16; mad.wide.u32 %rd9, %r18, 4, %rd3;\n"
        "    ld.global.f32 %f5, [%rd9]; fma.rn.f32 %f3, %f4, %f5, %f3; add.u32 %r17, %r17, 1; bra $Loj;\n"
        "$Loj_dn:\n"
        "    mul.f32 %f3, %f3, %f15; mad.wide.u32 %rd9, %r16, 4, %rd7; st.global.f32 [%rd9], %f3;\n"
        "    add.u32 %r16, %r16, 64; bra $Lout;\n"
        "$Ldone:\n    ret;\n}\n");
    return s.err ? (ops_sb_free(&s), (char *)NULL) : s.buf;
}

const char *ops_nv_kv_compress_kernel_src(enum kiln_ops_kid kid, char **owned_out) {
    char *s = NULL;
    switch (kid) {
    case OPS_KID_KV_TQ_QJL_PACK:   s = gen_nv_kv_tq_qjl_pack();   break;
    case OPS_KID_KV_TQ_QJL_DECODE: s = gen_nv_kv_tq_qjl_decode(); break;
    case OPS_KID_KV_OSCAR_PACK:    s = gen_nv_kv_oscar_pack();    break;
    case OPS_KID_KV_OSCAR_DECODE:  s = gen_nv_kv_oscar_decode();  break;
    case OPS_KID_KV_2KB_ENCODE:    s = gen_nv_kv_2kb_encode();    break;
    case OPS_KID_KV_2KB_DECODE:    s = gen_nv_kv_2kb_decode();    break;
    default: return NULL;
    }
    *owned_out = s;
    return s;
}
