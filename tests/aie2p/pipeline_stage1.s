// SPDX-License-Identifier: MIT
// Stage 1 of the two-core pipeline (tile 0,2): mid[i] = in[i] * in[i] + 7.
// mid is a core-to-core FIFO whose ring lives in this tile's memory; the
// stage-2 core reads it through its south memory view. Structure, timing
// and lock protocol follow square_plus7.s. Names come from
// amdoss-npu-irgen --symbols --tile 0,2.
__start:
	mova r0, #0x1
	mova r1, #-0x1
	nop
	nop
	nop
	nop
.Lchunk:
	// Ping: in_fwd_buff_0 -> mid_buff_0.
	movxm p2, #in_fwd_buff_0
	movxm p3, #mid_buff_0
	jl #process
	nop
	nop
	nop
	nop
	nop
	// Pong: in_fwd_buff_1 -> mid_buff_1.
	movxm p2, #in_fwd_buff_1
	movxm p3, #mid_buff_1
	jl #process
	nop
	nop
	nop
	nop
	nop
	j #.Lchunk
	nop
	nop
	nop
	nop
	nop

// Transform one buffer pair: p2 = input, p3 = output. Clobbers r2..r5.
process:
	acq #in_fwd_cons_lock, r1
	nop
	nop
	nop
	acq #mid_prod_lock, r1
	nop
	nop
	nop
	mova r2, #in_fwd_bytes
	nop
	nop
	nop
	nop
	nop
.Lword:
	lda r3, [p2], #4
	add r2, r2, #-0x4
	nop
	nop
	nop
	nop
	nop
	nop
	mul r4, r3, r3
	nop
	nop
	nop
	nop
	nop
	add r5, r4, #0x7
	nop
	st r5, [p3], #4
	jnz r2, #.Lword
	nop
	nop
	nop
	nop
	nop
	rel #in_fwd_prod_lock, r0
	rel #mid_cons_lock, r0
	ret lr
	nop
	nop
	nop
	nop
	nop
