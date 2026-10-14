// SPDX-License-Identifier: MIT
// A load in a loop-closing branch's delay slots feeds the loop head on the
// next iteration. Only two bundles separate them on the taken path, so the
// checker must follow the branch target and refuse this program.
.return_align 0
__start:
	movxm p2, #0x1000
	mova r3, #0x33c
	mova r0, #0x4
.Lloop:
	vmul.f dm0, x0, x0, r3
	add r0, r0, #-0x1
	jnz r0, #.Lloop
	nop
	nop
	nop
	vlda x0, [p2], #0x40
	nop
	ret lr
	nop
	nop
	nop
	nop
	nop
