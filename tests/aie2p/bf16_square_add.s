// SPDX-License-Identifier: MIT
// AIE2P bf16 vector kernel written from scratch for the in-repo toolchain:
// out[i] = in[i] * in[i] + in[i] over bf16 lanes, 32 lanes per vector
// instruction. Each FIFO buffer is 128 bytes, two 64-byte vectors.
//
// The bf16 path: vlda loads 32 bf16 lanes into an x register; vmul.f with
// configuration word 0x33c (bf16 x bf16 -> fp32, the value LLVM-AIE emits
// for aie::mul on bf16) multiplies into the dm0 accumulator;
// vconv.fp32.bf16 widens the input into cml1 (the low half of dm1);
// vadd.f with configuration 0x3c adds the two fp32 accumulators; and
// vst.conv.bf16.fp32 narrows cml0 back to bf16 as it stores. Vector loads
// complete after 7 cycles and the multiply/add pipeline is deeper than the
// scalar one, so every dependent step below waits 8 bundles.
__start:
	// Round fp32 to bf16 to nearest even (crrnd 12, what
	// aie::set_rounding(conv_even) emits); the reset mode is floor.
	mov crrnd, #0xc
	mova r0, #0x1
	mova r1, #-0x1
	nop
	nop
	nop
	nop
.Lchunk:
	movxm p2, #in_fwd_buff_0
	movxm p3, #out_buff_0
	jl #process
	nop
	nop
	nop
	nop
	nop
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

// Transform one buffer pair: p2 = input, p3 = output. Clobbers r2..r4.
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
	mova r3, #0x33c
	mova r4, #0x3c
	nop
	nop
	nop
.Lvector:
	vlda x0, [p2], #0x40
	add r2, r2, #-0x40
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	vmul.f dm0, x0, x0, r3
	vconv.fp32.bf16 cml1, x0
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	vadd.f dm0, dm0, dm1, r4
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	vst.conv.bf16.fp32 cml0, [p3], #0x40
	jnz r2, #.Lvector
	nop
	nop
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
