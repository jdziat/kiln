// SPDX-License-Identifier: MIT
// AIE2P core program written from scratch for the in-repo toolchain:
// out[i] = in[i] * in[i] + 7 for every 32-word buffer the in_fwd FIFO
// delivers, double-buffered on both FIFOs. Buffer addresses and lock ids
// come from amdoss-npu-irgen --symbols; nothing here is copied from a
// vendor kernel.
//
// AIE2P exposes its pipeline, so the spacing is explicit: a loaded value
// is ready 7 cycles after lda and a mul result 2 cycles after mul (LLVM-AIE
// itineraries; the padding below is generous), and every branch, call and
// return runs 5 delay-slot bundles. The assembler aligns each call's return
// address to 16 bytes. Lock operands are deltas: acquire waits for the lock
// to be >= 1 and adds -1, release adds +1.
__start:
	mova r0, #0x1
	mova r1, #-0x1
	nop
	nop
	nop
	nop
.Lchunk:
	// Ping: in_fwd_buff_0 -> out_buff_0.
	movxm p2, #in_fwd_buff_0
	movxm p3, #out_buff_0
	jl #process
	nop
	nop
	nop
	nop
	nop
	// Pong: in_fwd_buff_1 -> out_buff_1.
	movxm p2, #in_fwd_buff_1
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
	acq #in_fwd_cons_lock, r1
	nop
	nop
	nop
	acq #out_prod_lock, r1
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
	rel #out_cons_lock, r0
	ret lr
	nop
	nop
	nop
	nop
	nop
