// SPDX-License-Identifier: MIT
// Minimal AIE2P program for the pipeline hazard checker. A vector load
// completes after 7 cycles and vmul.f reads the vector it loads, so the
// multiply must issue far enough behind the load (the checker's RAW
// window). This file has that separation.
.return_align 0
__start:
	movxm p2, #0x1000
	movxm p0, #0x1000
	mova r3, #0x33c
	mov crrnd, #0xc
	vlda x0, [p2], #0x40
	nop
	nop
	nop
	nop
	nop
	nop
	vmul.f dm0, x0, x0, r3
	nop
	nop
	nop
	nop
	nop
	vst.conv.bf16.fp32 cml0, [p0], #0x40
	ret lr
	nop
	nop
	nop
	nop
	nop

