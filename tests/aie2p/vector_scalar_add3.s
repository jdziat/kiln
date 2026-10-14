// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Custom AIE2P core program: the MLIR-AIE vector_scalar_add kernel
// (tile 0,2) with every +1 fused on the scalar add changed to +3, so a
// hardware run proves the PDI was built from *this* source by amdoss'
// own assembler/CDO/PDI toolchain rather than copied from the vendor
// vector-add fixture. The rest is identical to vector_scalar_add.s.
// Buffer addresses and lock ids are the names amdoss-npu-irgen --symbols
// derives from the placed design (in_fwd_*, out_*); amdoss_add_npu_kernel
// assembles that generated file ahead of this one.
// Like vector_scalar_add.s, keep LLVM-AIE's unaligned return addresses.
.return_align 0
__start:
	jl #_main_init
	movxm sp, #0x70000
	nop
	nop
	nop
	nop
	nopa ; nopb ; nopm ; nopv
main:
	mova r1, #-0x1; nopb ; nops ; movxm p1, #in_fwd_buff_0; nopv
	mova r0, #0x1; nopb ; movxm p0, #out_buff_0
	mova r4, #-0x2; movx r3, #0x0; mov r2, #0x2
	mova r6, #0x0; movxm r5, #0x7fffffff
.LBB0_1:
	acq #in_fwd_cons_lock, r1
	nop
	nop
	nop
	acq #out_prod_lock, r1
	nop
	nop
	movxm p2, #in_fwd_buff_0
	lda r7, [p2], #4
	lda r16, [p2], #4
	lda r17, [p2], #4
	lda r18, [p2], #4
	lda r19, [p2], #4
	lda r20, [p2], #4
	lda r21, [p2], #4; movxm p3, #out_buff_0
	lda r22, [p2], #4; add r7, r7, #0x3
	lda r7, [p2], #4; st r7, [p3], #4; add r16, r16, #0x3
	lda r16, [p2], #4; st r16, [p3], #4; add r17, r17, #0x3
	lda r17, [p2], #4; st r17, [p3], #4; add r18, r18, #0x3
	lda r18, [p2], #4; st r18, [p3], #4; add r19, r19, #0x3
	lda r19, [p2], #4; st r19, [p3], #4; add r20, r20, #0x3
	lda r20, [p2], #4; st r20, [p3], #4; add r21, r21, #0x3
	lda r21, [p2], #4; st r21, [p3], #4; add r22, r22, #0x3
	lda r22, [p2], #4; st r22, [p3], #4; add r7, r7, #0x3
	lda r7, [p2], #4; st r7, [p3], #4; add r16, r16, #0x3
	lda r16, [p2], #4; st r16, [p3], #4; add r17, r17, #0x3
	lda r17, [p2], #4; st r17, [p3], #4; add r18, r18, #0x3
	lda r18, [p2], #4; st r18, [p3], #4; add r19, r19, #0x3
	lda r19, [p2], #4; st r19, [p3], #4; add r20, r20, #0x3
	lda r20, [p2], #4; st r20, [p3], #4; add r21, r21, #0x3
	lda r21, [p2], #4; st r21, [p3], #4; add r22, r22, #0x3
	lda r22, [p2], #4; st r22, [p3], #4; add r7, r7, #0x3
	lda r7, [p2], #4; st r7, [p3], #4; add r16, r16, #0x3
	lda r16, [p2], #4; st r16, [p3], #4; add r17, r17, #0x3
	lda r17, [p2], #4; st r17, [p3], #4; add r18, r18, #0x3
	lda r18, [p2], #4; st r18, [p3], #4; add r19, r19, #0x3
	lda r19, [p2], #4; st r19, [p3], #4; add r20, r20, #0x3
	lda r20, [p2], #4; st r20, [p3], #4; add r21, r21, #0x3
	lda r22, [p2, #0]; st r21, [p3], #4; add r21, r22, #0x3
	lda r21, [p2, #4]; st r21, [p3], #4; add r7, r7, #0x3
	st r7, [p3], #4; add r7, r16, #0x3
	st r7, [p3], #4; add r7, r17, #0x3
	st r7, [p3], #4; add r7, r18, #0x3
	st r7, [p3], #4; add r7, r19, #0x3
	st r7, [p3], #4; add r7, r20, #0x3
	st r7, [p3], #4; add r7, r22, #0x3
	st r7, [p3, #0]; add r7, r21, #0x3
	st r7, [p3, #4]
	nop
	nop
	nop
	rel #in_fwd_prod_lock, r0
	nop
	nop
	nop
	rel #out_cons_lock, r0
	nop
	nop
	nop
	acq #in_fwd_cons_lock, r1
	nop
	nop
	nop
	acq #out_prod_lock, r1
	nop
	nop
	movxm p2, #in_fwd_buff_1
	lda r7, [p2], #4
	lda r16, [p2], #4
	lda r17, [p2], #4
	lda r18, [p2], #4
	lda r19, [p2], #4
	lda r20, [p2], #4; add r3, r3, #0x2
	lda r21, [p2], #4; movxm p3, #out_buff_1
	lda r22, [p2], #4; add r7, r7, #0x3
	lda r7, [p2], #4; st r7, [p3], #4; add r16, r16, #0x3
	lda r16, [p2], #4; st r16, [p3], #4; add r17, r17, #0x3
	lda r17, [p2], #4; st r17, [p3], #4; add r18, r18, #0x3
	lda r18, [p2], #4; st r18, [p3], #4; add r19, r19, #0x3
	lda r19, [p2], #4; st r19, [p3], #4; add r20, r20, #0x3
	lda r20, [p2], #4; st r20, [p3], #4; add r21, r21, #0x3
	lda r21, [p2], #4; st r21, [p3], #4; add r22, r22, #0x3
	lda r22, [p2], #4; st r22, [p3], #4; add r7, r7, #0x3
	lda r7, [p2], #4; st r7, [p3], #4; add r16, r16, #0x3
	lda r16, [p2], #4; st r16, [p3], #4; add r17, r17, #0x3
	lda r17, [p2], #4; st r17, [p3], #4; add r18, r18, #0x3
	lda r18, [p2], #4; st r18, [p3], #4; add r19, r19, #0x3
	lda r19, [p2], #4; st r19, [p3], #4; add r20, r20, #0x3
	lda r20, [p2], #4; st r20, [p3], #4; add r21, r21, #0x3
	lda r21, [p2], #4; st r21, [p3], #4; add r22, r22, #0x3
	lda r22, [p2], #4; st r22, [p3], #4; add r7, r7, #0x3
	lda r7, [p2], #4; st r7, [p3], #4; add r16, r16, #0x3
	lda r16, [p2], #4; st r16, [p3], #4; add r17, r17, #0x3
	lda r17, [p2], #4; st r17, [p3], #4; add r18, r18, #0x3
	lda r18, [p2], #4; st r18, [p3], #4; add r19, r19, #0x3
	lda r19, [p2], #4; st r19, [p3], #4; add r20, r20, #0x3
	lda r20, [p2], #4; st r20, [p3], #4; add r21, r21, #0x3
	lda r22, [p2, #0]; st r21, [p3], #4; add r21, r22, #0x3
	lda r21, [p2, #4]; st r21, [p3], #4; add r7, r7, #0x3
	st r7, [p3], #4; add r7, r16, #0x3
	st r7, [p3], #4; add r7, r17, #0x3
	st r7, [p3], #4; add r7, r18, #0x3
	st r7, [p3], #4; add r7, r19, #0x3
	st r7, [p3], #4; add r7, r20, #0x3
	st r7, [p3], #4; add r7, r22, #0x3
	st r7, [p3, #0]; add r7, r21, #0x3
	st r7, [p3, #4]; ltu r7, r3, r2
	add r6, r6, r7
	xor r7, r3, r4
	xor r16, r6, r5
	rel #in_fwd_prod_lock, r0
	or r7, r7, r16
	jnz r7, #.LBB0_1
	nop
	rel #out_cons_lock, r0
	nop
	nop
	nop
	acq #in_fwd_cons_lock, r1
	nop
	nop
	nop
	acq #out_prod_lock, r1
	nop
	nop
	nop
	lda r1, [p1], #4
	lda r2, [p1], #4
	lda r3, [p1], #4
	lda r4, [p1], #4
	lda r5, [p1], #4
	lda r6, [p1], #4
	lda r7, [p1], #4
	lda r16, [p1], #4; add r1, r1, #0x3
	lda r1, [p1], #4; st r1, [p0], #4; add r2, r2, #0x3
	lda r2, [p1], #4; st r2, [p0], #4; add r3, r3, #0x3
	lda r3, [p1], #4; st r3, [p0], #4; add r4, r4, #0x3
	lda r4, [p1], #4; st r4, [p0], #4; add r5, r5, #0x3
	lda r5, [p1], #4; st r5, [p0], #4; add r6, r6, #0x3
	lda r6, [p1], #4; st r6, [p0], #4; add r7, r7, #0x3
	lda r7, [p1], #4; st r7, [p0], #4; add r16, r16, #0x3
	lda r16, [p1], #4; st r16, [p0], #4; add r1, r1, #0x3
	lda r1, [p1], #4; st r1, [p0], #4; add r2, r2, #0x3
	lda r2, [p1], #4; st r2, [p0], #4; add r3, r3, #0x3
	lda r3, [p1], #4; st r3, [p0], #4; add r4, r4, #0x3
	lda r4, [p1], #4; st r4, [p0], #4; add r5, r5, #0x3
	lda r5, [p1], #4; st r5, [p0], #4; add r6, r6, #0x3
	lda r6, [p1], #4; st r6, [p0], #4; add r7, r7, #0x3
	lda r7, [p1], #4; st r7, [p0], #4; add r16, r16, #0x3
	lda r16, [p1], #4; st r16, [p0], #4; add r1, r1, #0x3
	lda r1, [p1], #4; st r1, [p0], #4; add r2, r2, #0x3
	lda r2, [p1], #4; st r2, [p0], #4; add r3, r3, #0x3
	lda r3, [p1], #4; st r3, [p0], #4; add r4, r4, #0x3
	lda r4, [p1], #4; st r4, [p0], #4; add r5, r5, #0x3
	lda r5, [p1], #4; st r5, [p0], #4; add r6, r6, #0x3
	lda r6, [p1], #4; st r6, [p0], #4; add r7, r7, #0x3
	lda r16, [p1, #0]; st r7, [p0], #4; add r7, r16, #0x3
	lda r7, [p1, #4]; st r7, [p0], #4; add r1, r1, #0x3
	st r1, [p0], #4; add r1, r2, #0x3
	st r1, [p0], #4; add r1, r3, #0x3
	st r1, [p0], #4; add r1, r4, #0x3
	st r1, [p0], #4; add r1, r5, #0x3
	st r1, [p0], #4; add r1, r6, #0x3
	st r1, [p0], #4; add r1, r16, #0x3
	st r1, [p0, #0]; add r1, r7, #0x3
	st r1, [p0, #4]
	nop
	nop
	nop
	rel #in_fwd_prod_lock, r0
	nop
	ret lr
	nop
	rel #out_cons_lock, r0
	nop
	nop
	nop
_main_init:
	nopa ; nopb ; nops ; jl #main; nopv
	nopa ; paddxm [sp], #0x40
	st p7, [sp, #-64]
	st lr, [sp, #-60]; mov p7, sp
	padda [p7], #-0x40
	mova p0, #0x0; movx r1, #0x0
	nopa ; nopb ; nops ; done ; nopm ; nopv
	nopx
	nop
	nop
	nop
	nop
	lda lr, [sp, #-60]
	nop
	nop
	nop
	nop
	nop
	lda p7, [sp, #-64]
	ret lr
	nop
	nop
	nop
	paddxm [sp], #-0x40
	nop
