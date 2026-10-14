// SPDX-License-Identifier: MIT
// AIE2P bf16 matrix-vector product written from scratch for the in-repo
// toolchain: y = W * x with W 256x64 and x 64 long, fp32 accumulation.
//
// The host sends x once (FIFO x, depth 1) and streams W in eight chunks of
// 32 output rows (FIFO w, 4096 bytes per buffer). Each chunk is stored
// column by column: 64 groups of 32 bf16 values, group k holding
// W[row0 + j][k] for j = 0..31, so one 64-byte vector load fetches column
// k of the chunk. For every k the core broadcasts x[k] to 32 lanes
// (vbcst.16) and accumulates column * x[k] into dm0 with vmac.f
// (configuration 0x33c: bf16 x bf16 into fp32, as LLVM-AIE emits for
// aie::mac). k = 0 uses vmul.f to start the sum. The chunk's 32 results
// are rounded to bf16 on the store into FIFO y.
//
// Spacing is generous: every dependent step waits 8 bundles, and branches,
// calls and returns run 5 delay-slot bundles.
__start:
	// Round fp32 to bf16 to nearest even (crrnd 12, what
	// aie::set_rounding(conv_even) emits); the reset mode is floor.
	mov crrnd, #0xc
	mova r0, #0x1
	mova r1, #-0x1
	mova r3, #0x33c
	nop
	nop
	nop
.Lvector:
	acq #x_cons_lock, r1
	mova r4, #0x4
	nop
	nop
	nop
.Lpair:
	movxm p2, #w_buff_0
	movxm p3, #y_buff_0
	jl #chunk
	nop
	nop
	nop
	nop
	nop
	movxm p2, #w_buff_1
	movxm p3, #y_buff_1
	jl #chunk
	nop
	nop
	nop
	nop
	nop
	add r4, r4, #-0x1
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	jnz r4, #.Lpair
	nop
	nop
	nop
	nop
	nop
	rel #x_prod_lock, r0
	j #.Lvector
	nop
	nop
	nop
	nop
	nop

// One chunk: p2 = W chunk, p3 = output buffer. Clobbers p1, r5, r6.
chunk:
	acq #w_cons_lock, r1
	nop
	nop
	nop
	acq #y_prod_lock, r1
	movxm p1, #x_buff_0
	mova r6, #0x3f
	nop
	nop
	// k = 0 starts the sum.
	lda.s16 r5, [p1], #0x2
	vlda x0, [p2], #0x40
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	vbcst.16 x2, r5
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	vmul.f dm0, x0, x2, r3
	nop
	nop
	nop
	nop
	nop
	nop
	nop
.Lcolumn:
	lda.s16 r5, [p1], #0x2
	vlda x0, [p2], #0x40
	add r6, r6, #-0x1
	nop
	nop
	nop
	nop
	nop
	nop
	vbcst.16 x2, r5
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	vmac.f dm0, dm0, x0, x2, r3
	jnz r6, #.Lcolumn
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	vst.conv.bf16.fp32 cml0, [p3, #0x0]
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	rel #w_prod_lock, r0
	rel #y_cons_lock, r0
	ret lr
	nop
	nop
	nop
	nop
	nop
