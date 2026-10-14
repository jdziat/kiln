// SPDX-License-Identifier: MIT
// Stage 2 of the two-core pipeline (tile 0,3): out[i] = 2 * mid[i] + 3.
// It reads mid from the stage-1 tile through its south memory view
// (0x40000) and takes that tile's locks through lock ids 0-15; the
// generated symbols already hold those addresses. Structure follows
// square_plus7.s.
__start:
	mova r0, #0x1
	mova r1, #-0x1
	nop
	nop
	nop
	nop
.Lchunk:
	// Ping: mid_buff_0 -> out_buff_0.
	movxm p2, #mid_buff_0
	movxm p3, #out_buff_0
	jl #process
	nop
	nop
	nop
	nop
	nop
	// Pong: mid_buff_1 -> out_buff_1.
	movxm p2, #mid_buff_1
	movxm p3, #out_buff_1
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
	acq #mid_cons_lock, r1
	nop
	nop
	nop
	acq #out_prod_lock, r1
	nop
	nop
	nop
	mova r2, #mid_bytes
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
	add r4, r3, r3
	nop
	nop
	nop
	nop
	nop
	add r5, r4, #0x3
	nop
	st r5, [p3], #4
	jnz r2, #.Lword
	nop
	nop
	nop
	nop
	nop
	rel #mid_prod_lock, r0
	rel #out_cons_lock, r0
	ret lr
	nop
	nop
	nop
	nop
	nop
