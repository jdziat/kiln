// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Core program of the MLIR-AIE LLM bf16 matmul (llm_inference/matmul,
// 64x64x32 microkernel over the mm.cc AIE2P kernel). This listing is
// amdoss-aie2p-objdump's output for the vendor core ELF; the in-repo
// assembler turns it back into the same bytes, so the 32-core PDI is built
// from source by this repository's toolchain. The inner loops are software
// pipelined (they read a vector one iteration late on purpose), so the build
// rule uses NO_HAZARD_CHECK for it.
.return_align 0
	jl #0xba0	// 0000: 04 01 00 d0 05 00
	movxm sp, #0x70000	// 0006: 44 00 e0 09 07 00
	nop	// 000c: 00 00
	nop	// 000e: 00 00
	nop	// 0010: 00 00
	nop	// 0012: 00 00
	nopa; nopb; nopm; nopv	// 0014: 26 1c 00 00 e2 4a 03 20 00 f0 2c 00
	paddxm  [sp], #0x40	// 0020: c4 01 00 00 08 00
	st  r9, [sp, #-36]; nopx	// 0026: 5c 00 00 b0 a6 fb
	st  r11, [sp, #-44]	// 002c: 98 75 d5 0f
	st  p6, [sp, #-64]	// 0030: 98 1d c3 0f
	st  r15, [sp, #-60]	// 0034: 98 f5 c5 0f
	st  r14, [sp, #-56]	// 0038: 98 d5 c9 0f
	st  r8, [sp, #-32]	// 003c: 98 15 e1 0f
	st  r13, [sp, #-52]	// 0040: 98 b5 cd 0f
	st  lr, [sp, #-28]	// 0044: 98 3d e4 0f
	st  r10, [sp, #-40]; movxm r2, #0x75d00	// 0048: 3a 11 80 4e d4 01 00 b0 2a fb
	mova r0, #0x0; st  r12, [sp, #-48]; movxm p1, #0x78d00	// 0052: 76 10 80 b6 e0 01 80 95 d1 07 00 00
	st  r0, [p1], #4; movxm r3, #0x74d00	// 005e: 3a 11 80 6e d0 01 00 30 82 23
	st  r2, [sp, #-20]; movxm p6, #0x78d00	// 0068: 3a 11 80 36 e3 01 00 b0 8a fd
	mova r4, #0x0; st  r3, [sp, #-16]; movxm r15, #0x72d00	// 0072: 76 10 80 ee c9 01 80 75 f0 07 04 00
	mova r5, #0x0; st  r0, [p1, #0]; movxm r14, #0x70d00	// 007e: 76 10 80 ce c1 01 80 11 04 01 05 00
	mova r9, #-0x1; st  r0, [p1, #4]; movxm r8, #0x77d00	// 008a: 76 10 80 0e dd 01 80 11 14 01 e9 ff
	mova r11, #0x1; movxm r13, #0x76d00	// 0096: ba 10 80 ae d9 01 00 00 2b 00
	st  r5, [sp, #-8]; nopx	// 00a0: 5c 00 00 b0 16 ff
	st  r4, [sp, #-12]	// 00a6: 98 95 f4 0f
	mova r27, #0x0; movx r10, #0x0	// 00aa: 2c 02 28 00 1b 00
	nopa; nopb; st  r27, [sp, #-24]; nopxm; nopv	// 00b0: e1 00 00 00 00 00 00 00 80 75 eb 27 00 f0 2c 00
	nop	// 00c0: 00 00
	nop	// 00c2: 00 00
	nop	// 00c4: 00 00
	acq #0x34, r9	// 00c6: 18 98 82 16
	nop	// 00ca: 00 00
	nop	// 00cc: 00 00
	nop	// 00ce: 00 00
	lda  r0, [p6, #0]	// 00d0: 98 16 04 06
	nop	// 00d4: 00 00
	nop	// 00d6: 00 00
	nop	// 00d8: 00 00
	jl #0xaf0	// 00da: 04 01 00 78 05 00
	nop	// 00e0: 00 00
	nop	// 00e2: 00 00
	eq  r27, r0, r11	// 00e4: 98 b7 36 10
	sel.nez  r12, r2, r3, r27	// 00e8: 18 3a 98 10
	mov p0, r12	// 00ec: f8 20 66 18
	nopa; nopb; acq #0x31, r9; nopm	// 00f0: b6 78 a5 01 c0 14 31 20 00 f0 2c 00
	nop	// 00fc: 00 00
	nop	// 00fe: 00 00
	nop	// 0100: 00 00
	lda  r0, [p6, #4]	// 0102: 98 16 14 06
	nop	// 0106: 00 00
	nop	// 0108: 00 00
	nop	// 010a: 00 00
	acq #0x33, r9	// 010c: 18 98 62 16
	nop	// 0110: 00 00
	nop	// 0112: 00 00
	nop	// 0114: 00 00
	lda  r1, [p6, #8]	// 0116: 98 36 24 06
	nop	// 011a: 00 00
	nop	// 011c: 00 00
	nop	// 011e: 00 00
	jl #0x750	// 0120: 04 01 00 a8 03 00
	eq  r27, r0, r11	// 0126: 98 b7 36 10
	sel.nez  r0, r15, r14, r27	// 012a: 18 ea c0 13
	eq  r27, r1, r11	// 012e: 98 b7 76 10
	movs p2, r12; sel.nez  r1, r8, r13, r27	// 0132: 5c b4 05 64 81 51
	movs p0, r0; mov p1, r1	// 0138: 02 70 50 b0 00 60 01 10
	rel #0x30, r11	// 0140: 18 b8 00 16
	nop	// 0144: 00 00
	nop	// 0146: 00 00
	nop	// 0148: 00 00
	lda  r0, [p6, #4]	// 014a: 98 16 14 06
	nop	// 014e: 00 00
	nop	// 0150: 00 00
	nop	// 0152: 00 00
	nop	// 0154: 00 00
	nop	// 0156: 00 00
	nop	// 0158: 00 00
	add r1, r0, #0x1	// 015a: 18 07 02 10
	add r0, r0, #-0x1	// 015e: 18 ff 01 10
	lt  r27, r11, r1	// 0162: 98 1a f6 12
	sel.nez  r0, r0, r1, r27	// 0166: 18 1a 00 10
	st  r0, [p6, #4]	// 016a: 98 11 14 0e
	nop	// 016e: 00 00
	nop	// 0170: 00 00
	nop	// 0172: 00 00
	rel #0x32, r11	// 0174: 18 b8 40 16
	nop	// 0178: 00 00
	nop	// 017a: 00 00
	nop	// 017c: 00 00
	lda  r0, [p6, #8]	// 017e: 98 16 24 06
	nop	// 0182: 00 00
	nop	// 0184: 00 00
	nop	// 0186: 00 00
	nop	// 0188: 00 00
	nop	// 018a: 00 00
	nop	// 018c: 00 00
	add r1, r0, #0x1	// 018e: 18 07 02 10
	add r0, r0, #-0x1	// 0192: 18 ff 01 10
	lt  r27, r11, r1	// 0196: 98 1a f6 12
	sel.nez  r0, r0, r1, r27	// 019a: 18 1a 00 10
	st  r0, [p6, #8]	// 019e: 98 11 24 0e
	nop	// 01a2: 00 00
	nop	// 01a4: 00 00
	nop	// 01a6: 00 00
	acq #0x31, r9	// 01a8: 18 98 22 16
	nop	// 01ac: 00 00
	nop	// 01ae: 00 00
	nop	// 01b0: 00 00
	lda  r0, [p6, #4]	// 01b2: 98 16 14 06
	nop	// 01b6: 00 00
	nop	// 01b8: 00 00
	nop	// 01ba: 00 00
	acq #0x33, r9	// 01bc: 18 98 62 16
	nop	// 01c0: 00 00
	nop	// 01c2: 00 00
	nop	// 01c4: 00 00
	lda  r1, [p6, #8]	// 01c6: 98 36 24 06
	nop	// 01ca: 00 00
	nop	// 01cc: 00 00
	nop	// 01ce: 00 00
	jl #0x750	// 01d0: 04 01 00 a8 03 00
	eq  r27, r0, r11	// 01d6: 98 b7 36 10
	sel.nez  r0, r15, r14, r27	// 01da: 18 ea c0 13
	eq  r27, r1, r11	// 01de: 98 b7 76 10
	movs p2, r12; sel.nez  r1, r8, r13, r27	// 01e2: 5c b4 05 64 81 51
	movs p0, r0; mov p1, r1	// 01e8: 02 70 50 b0 00 60 01 10
	rel #0x30, r11	// 01f0: 18 b8 00 16
	nop	// 01f4: 00 00
	nop	// 01f6: 00 00
	nop	// 01f8: 00 00
	lda  r0, [p6, #4]	// 01fa: 98 16 14 06
	nop	// 01fe: 00 00
	nop	// 0200: 00 00
	nop	// 0202: 00 00
	nop	// 0204: 00 00
	nop	// 0206: 00 00
	nop	// 0208: 00 00
	add r1, r0, #0x1	// 020a: 18 07 02 10
	add r0, r0, #-0x1	// 020e: 18 ff 01 10
	lt  r27, r11, r1	// 0212: 98 1a f6 12
	sel.nez  r0, r0, r1, r27	// 0216: 18 1a 00 10
	st  r0, [p6, #4]	// 021a: 98 11 14 0e
	nop	// 021e: 00 00
	nop	// 0220: 00 00
	nop	// 0222: 00 00
	rel #0x32, r11	// 0224: 18 b8 40 16
	nop	// 0228: 00 00
	nop	// 022a: 00 00
	nop	// 022c: 00 00
	lda  r0, [p6, #8]	// 022e: 98 16 24 06
	nop	// 0232: 00 00
	nop	// 0234: 00 00
	nop	// 0236: 00 00
	nop	// 0238: 00 00
	nop	// 023a: 00 00
	nop	// 023c: 00 00
	add r1, r0, #0x1	// 023e: 18 07 02 10
	add r0, r0, #-0x1	// 0242: 18 ff 01 10
	lt  r27, r11, r1	// 0246: 98 1a f6 12
	sel.nez  r0, r0, r1, r27	// 024a: 18 1a 00 10
	st  r0, [p6, #8]	// 024e: 98 11 24 0e
	nop	// 0252: 00 00
	nop	// 0254: 00 00
	nop	// 0256: 00 00
	acq #0x31, r9	// 0258: 18 98 22 16
	nop	// 025c: 00 00
	nop	// 025e: 00 00
	nop	// 0260: 00 00
	lda  r0, [p6, #4]	// 0262: 98 16 14 06
	nop	// 0266: 00 00
	nop	// 0268: 00 00
	nop	// 026a: 00 00
	acq #0x33, r9	// 026c: 18 98 62 16
	nop	// 0270: 00 00
	nop	// 0272: 00 00
	nop	// 0274: 00 00
	lda  r1, [p6, #8]	// 0276: 98 36 24 06
	nop	// 027a: 00 00
	nop	// 027c: 00 00
	nop	// 027e: 00 00
	jl #0x750	// 0280: 04 01 00 a8 03 00
	eq  r27, r0, r11	// 0286: 98 b7 36 10
	sel.nez  r0, r15, r14, r27	// 028a: 18 ea c0 13
	eq  r27, r1, r11	// 028e: 98 b7 76 10
	movs p2, r12; sel.nez  r1, r8, r13, r27	// 0292: 5c b4 05 64 81 51
	movs p0, r0; mov p1, r1	// 0298: 02 70 50 b0 00 60 01 10
	rel #0x30, r11	// 02a0: 18 b8 00 16
	nop	// 02a4: 00 00
	nop	// 02a6: 00 00
	nop	// 02a8: 00 00
	lda  r0, [p6, #4]	// 02aa: 98 16 14 06
	nop	// 02ae: 00 00
	nop	// 02b0: 00 00
	nop	// 02b2: 00 00
	nop	// 02b4: 00 00
	nop	// 02b6: 00 00
	nop	// 02b8: 00 00
	add r1, r0, #0x1	// 02ba: 18 07 02 10
	add r0, r0, #-0x1	// 02be: 18 ff 01 10
	lt  r27, r11, r1	// 02c2: 98 1a f6 12
	sel.nez  r0, r0, r1, r27	// 02c6: 18 1a 00 10
	st  r0, [p6, #4]	// 02ca: 98 11 14 0e
	nop	// 02ce: 00 00
	nop	// 02d0: 00 00
	nop	// 02d2: 00 00
	rel #0x32, r11	// 02d4: 18 b8 40 16
	nop	// 02d8: 00 00
	nop	// 02da: 00 00
	nop	// 02dc: 00 00
	lda  r0, [p6, #8]	// 02de: 98 16 24 06
	nop	// 02e2: 00 00
	nop	// 02e4: 00 00
	nop	// 02e6: 00 00
	nop	// 02e8: 00 00
	nop	// 02ea: 00 00
	nop	// 02ec: 00 00
	add r1, r0, #0x1	// 02ee: 18 07 02 10
	add r0, r0, #-0x1	// 02f2: 18 ff 01 10
	lt  r27, r11, r1	// 02f6: 98 1a f6 12
	sel.nez  r0, r0, r1, r27	// 02fa: 18 1a 00 10
	st  r0, [p6, #8]	// 02fe: 98 11 24 0e
	nop	// 0302: 00 00
	nop	// 0304: 00 00
	nop	// 0306: 00 00
	acq #0x31, r9	// 0308: 18 98 22 16
	nop	// 030c: 00 00
	nop	// 030e: 00 00
	nop	// 0310: 00 00
	lda  r0, [p6, #4]	// 0312: 98 16 14 06
	nop	// 0316: 00 00
	nop	// 0318: 00 00
	nop	// 031a: 00 00
	acq #0x33, r9	// 031c: 18 98 62 16
	nop	// 0320: 00 00
	nop	// 0322: 00 00
	nop	// 0324: 00 00
	lda  r1, [p6, #8]	// 0326: 98 36 24 06
	nop	// 032a: 00 00
	nop	// 032c: 00 00
	nop	// 032e: 00 00
	jl #0x750	// 0330: 04 01 00 a8 03 00
	eq  r27, r0, r11	// 0336: 98 b7 36 10
	sel.nez  r0, r15, r14, r27	// 033a: 18 ea c0 13
	eq  r27, r1, r11	// 033e: 98 b7 76 10
	movs p2, r12; sel.nez  r1, r8, r13, r27	// 0342: 5c b4 05 64 81 51
	movs p0, r0; mov p1, r1	// 0348: 02 70 50 b0 00 60 01 10
	rel #0x30, r11	// 0350: 18 b8 00 16
	nop	// 0354: 00 00
	nop	// 0356: 00 00
	nop	// 0358: 00 00
	lda  r0, [p6, #4]	// 035a: 98 16 14 06
	nop	// 035e: 00 00
	nop	// 0360: 00 00
	nop	// 0362: 00 00
	nop	// 0364: 00 00
	nop	// 0366: 00 00
	nop	// 0368: 00 00
	add r1, r0, #0x1	// 036a: 18 07 02 10
	add r0, r0, #-0x1	// 036e: 18 ff 01 10
	lt  r27, r11, r1	// 0372: 98 1a f6 12
	sel.nez  r0, r0, r1, r27	// 0376: 18 1a 00 10
	st  r0, [p6, #4]	// 037a: 98 11 14 0e
	nop	// 037e: 00 00
	nop	// 0380: 00 00
	nop	// 0382: 00 00
	rel #0x32, r11	// 0384: 18 b8 40 16
	nop	// 0388: 00 00
	nop	// 038a: 00 00
	nop	// 038c: 00 00
	lda  r0, [p6, #8]	// 038e: 98 16 24 06
	nop	// 0392: 00 00
	nop	// 0394: 00 00
	nop	// 0396: 00 00
	nop	// 0398: 00 00
	nop	// 039a: 00 00
	nop	// 039c: 00 00
	add r1, r0, #0x1	// 039e: 18 07 02 10
	add r0, r0, #-0x1	// 03a2: 18 ff 01 10
	lt  r27, r11, r1	// 03a6: 98 1a f6 12
	sel.nez  r0, r0, r1, r27	// 03aa: 18 1a 00 10
	st  r0, [p6, #8]	// 03ae: 98 11 24 0e
	nop	// 03b2: 00 00
	nop	// 03b4: 00 00
	nop	// 03b6: 00 00
	acq #0x31, r9	// 03b8: 18 98 22 16
	nop	// 03bc: 00 00
	nop	// 03be: 00 00
	nop	// 03c0: 00 00
	lda  r0, [p6, #4]	// 03c2: 98 16 14 06
	nop	// 03c6: 00 00
	nop	// 03c8: 00 00
	nop	// 03ca: 00 00
	acq #0x33, r9	// 03cc: 18 98 62 16
	nop	// 03d0: 00 00
	nop	// 03d2: 00 00
	nop	// 03d4: 00 00
	lda  r1, [p6, #8]	// 03d6: 98 36 24 06
	nop	// 03da: 00 00
	nop	// 03dc: 00 00
	nop	// 03de: 00 00
	jl #0x750	// 03e0: 04 01 00 a8 03 00
	eq  r27, r0, r11	// 03e6: 98 b7 36 10
	sel.nez  r0, r15, r14, r27	// 03ea: 18 ea c0 13
	eq  r27, r1, r11	// 03ee: 98 b7 76 10
	movs p2, r12; sel.nez  r1, r8, r13, r27	// 03f2: 5c b4 05 64 81 51
	movs p0, r0; mov p1, r1	// 03f8: 02 70 50 b0 00 60 01 10
	rel #0x30, r11	// 0400: 18 b8 00 16
	nop	// 0404: 00 00
	nop	// 0406: 00 00
	nop	// 0408: 00 00
	lda  r0, [p6, #4]	// 040a: 98 16 14 06
	nop	// 040e: 00 00
	nop	// 0410: 00 00
	nop	// 0412: 00 00
	nop	// 0414: 00 00
	nop	// 0416: 00 00
	nop	// 0418: 00 00
	add r1, r0, #0x1	// 041a: 18 07 02 10
	add r0, r0, #-0x1	// 041e: 18 ff 01 10
	lt  r27, r11, r1	// 0422: 98 1a f6 12
	sel.nez  r0, r0, r1, r27	// 0426: 18 1a 00 10
	st  r0, [p6, #4]	// 042a: 98 11 14 0e
	nop	// 042e: 00 00
	nop	// 0430: 00 00
	nop	// 0432: 00 00
	rel #0x32, r11	// 0434: 18 b8 40 16
	nop	// 0438: 00 00
	nop	// 043a: 00 00
	nop	// 043c: 00 00
	lda  r0, [p6, #8]	// 043e: 98 16 24 06
	nop	// 0442: 00 00
	nop	// 0444: 00 00
	nop	// 0446: 00 00
	nop	// 0448: 00 00
	nop	// 044a: 00 00
	nop	// 044c: 00 00
	add r1, r0, #0x1	// 044e: 18 07 02 10
	add r0, r0, #-0x1	// 0452: 18 ff 01 10
	lt  r27, r11, r1	// 0456: 98 1a f6 12
	sel.nez  r0, r0, r1, r27	// 045a: 18 1a 00 10
	st  r0, [p6, #8]	// 045e: 98 11 24 0e
	nop	// 0462: 00 00
	nop	// 0464: 00 00
	nop	// 0466: 00 00
	acq #0x31, r9	// 0468: 18 98 22 16
	nop	// 046c: 00 00
	nop	// 046e: 00 00
	nop	// 0470: 00 00
	lda  r0, [p6, #4]	// 0472: 98 16 14 06
	nop	// 0476: 00 00
	nop	// 0478: 00 00
	nop	// 047a: 00 00
	acq #0x33, r9	// 047c: 18 98 62 16
	nop	// 0480: 00 00
	nop	// 0482: 00 00
	nop	// 0484: 00 00
	lda  r1, [p6, #8]	// 0486: 98 36 24 06
	nop	// 048a: 00 00
	nop	// 048c: 00 00
	nop	// 048e: 00 00
	jl #0x750	// 0490: 04 01 00 a8 03 00
	eq  r27, r0, r11	// 0496: 98 b7 36 10
	sel.nez  r0, r15, r14, r27	// 049a: 18 ea c0 13
	eq  r27, r1, r11	// 049e: 98 b7 76 10
	movs p2, r12; sel.nez  r1, r8, r13, r27	// 04a2: 5c b4 05 64 81 51
	movs p0, r0; mov p1, r1	// 04a8: 02 70 50 b0 00 60 01 10
	rel #0x30, r11	// 04b0: 18 b8 00 16
	nop	// 04b4: 00 00
	nop	// 04b6: 00 00
	nop	// 04b8: 00 00
	lda  r0, [p6, #4]	// 04ba: 98 16 14 06
	nop	// 04be: 00 00
	nop	// 04c0: 00 00
	nop	// 04c2: 00 00
	nop	// 04c4: 00 00
	nop	// 04c6: 00 00
	nop	// 04c8: 00 00
	add r1, r0, #0x1	// 04ca: 18 07 02 10
	add r0, r0, #-0x1	// 04ce: 18 ff 01 10
	lt  r27, r11, r1	// 04d2: 98 1a f6 12
	sel.nez  r0, r0, r1, r27	// 04d6: 18 1a 00 10
	st  r0, [p6, #4]	// 04da: 98 11 14 0e
	nop	// 04de: 00 00
	nop	// 04e0: 00 00
	nop	// 04e2: 00 00
	rel #0x32, r11	// 04e4: 18 b8 40 16
	nop	// 04e8: 00 00
	nop	// 04ea: 00 00
	nop	// 04ec: 00 00
	lda  r0, [p6, #8]	// 04ee: 98 16 24 06
	nop	// 04f2: 00 00
	nop	// 04f4: 00 00
	nop	// 04f6: 00 00
	nop	// 04f8: 00 00
	nop	// 04fa: 00 00
	nop	// 04fc: 00 00
	add r1, r0, #0x1	// 04fe: 18 07 02 10
	add r0, r0, #-0x1	// 0502: 18 ff 01 10
	lt  r27, r11, r1	// 0506: 98 1a f6 12
	sel.nez  r0, r0, r1, r27	// 050a: 18 1a 00 10
	st  r0, [p6, #8]	// 050e: 98 11 24 0e
	nop	// 0512: 00 00
	nop	// 0514: 00 00
	nop	// 0516: 00 00
	acq #0x31, r9	// 0518: 18 98 22 16
	nop	// 051c: 00 00
	nop	// 051e: 00 00
	nop	// 0520: 00 00
	lda  r0, [p6, #4]	// 0522: 98 16 14 06
	nop	// 0526: 00 00
	nop	// 0528: 00 00
	nop	// 052a: 00 00
	acq #0x33, r9	// 052c: 18 98 62 16
	nop	// 0530: 00 00
	nop	// 0532: 00 00
	nop	// 0534: 00 00
	lda  r1, [p6, #8]	// 0536: 98 36 24 06
	nop	// 053a: 00 00
	nop	// 053c: 00 00
	nop	// 053e: 00 00
	jl #0x750	// 0540: 04 01 00 a8 03 00
	eq  r27, r0, r11	// 0546: 98 b7 36 10
	sel.nez  r0, r15, r14, r27	// 054a: 18 ea c0 13
	eq  r27, r1, r11	// 054e: 98 b7 76 10
	movs p2, r12; sel.nez  r1, r8, r13, r27	// 0552: 5c b4 05 64 81 51
	movs p0, r0; mov p1, r1	// 0558: 02 70 50 b0 00 60 01 10
	rel #0x30, r11	// 0560: 18 b8 00 16
	nop	// 0564: 00 00
	nop	// 0566: 00 00
	nop	// 0568: 00 00
	lda  r0, [p6, #4]	// 056a: 98 16 14 06
	nop	// 056e: 00 00
	nop	// 0570: 00 00
	nop	// 0572: 00 00
	nop	// 0574: 00 00
	nop	// 0576: 00 00
	nop	// 0578: 00 00
	add r1, r0, #0x1	// 057a: 18 07 02 10
	add r0, r0, #-0x1	// 057e: 18 ff 01 10
	lt  r27, r11, r1	// 0582: 98 1a f6 12
	sel.nez  r0, r0, r1, r27	// 0586: 18 1a 00 10
	st  r0, [p6, #4]	// 058a: 98 11 14 0e
	nop	// 058e: 00 00
	nop	// 0590: 00 00
	nop	// 0592: 00 00
	rel #0x32, r11	// 0594: 18 b8 40 16
	nop	// 0598: 00 00
	nop	// 059a: 00 00
	nop	// 059c: 00 00
	lda  r0, [p6, #8]	// 059e: 98 16 24 06
	nop	// 05a2: 00 00
	nop	// 05a4: 00 00
	nop	// 05a6: 00 00
	nop	// 05a8: 00 00
	nop	// 05aa: 00 00
	nop	// 05ac: 00 00
	add r1, r0, #0x1	// 05ae: 18 07 02 10
	add r0, r0, #-0x1	// 05b2: 18 ff 01 10
	lt  r27, r11, r1	// 05b6: 98 1a f6 12
	sel.nez  r0, r0, r1, r27	// 05ba: 18 1a 00 10
	st  r0, [p6, #8]	// 05be: 98 11 24 0e
	nop	// 05c2: 00 00
	nop	// 05c4: 00 00
	nop	// 05c6: 00 00
	acq #0x31, r9	// 05c8: 18 98 22 16
	nop	// 05cc: 00 00
	nop	// 05ce: 00 00
	nop	// 05d0: 00 00
	lda  r0, [p6, #4]	// 05d2: 98 16 14 06
	nop	// 05d6: 00 00
	nop	// 05d8: 00 00
	nop	// 05da: 00 00
	acq #0x33, r9	// 05dc: 18 98 62 16
	nop	// 05e0: 00 00
	nop	// 05e2: 00 00
	nop	// 05e4: 00 00
	lda  r1, [p6, #8]	// 05e6: 98 36 24 06
	nop	// 05ea: 00 00
	nop	// 05ec: 00 00
	nop	// 05ee: 00 00
	jl #0x750	// 05f0: 04 01 00 a8 03 00
	eq  r27, r0, r11	// 05f6: 98 b7 36 10
	sel.nez  r0, r15, r14, r27	// 05fa: 18 ea c0 13
	eq  r27, r1, r11	// 05fe: 98 b7 76 10
	movs p2, r12; sel.nez  r1, r8, r13, r27	// 0602: 5c b4 05 64 81 51
	movs p0, r0; mov p1, r1	// 0608: 02 70 50 b0 00 60 01 10
	nopa; nopb; rel #0x30, r11; nopm; nops	// 0610: 7e 60 2b 00 af 34 00 b8 00 26 00 f0 2c 00
	nop	// 061e: 00 00
	nop	// 0620: 00 00
	nop	// 0622: 00 00
	lda  r0, [p6, #4]	// 0624: 98 16 14 06
	nop	// 0628: 00 00
	nop	// 062a: 00 00
	nop	// 062c: 00 00
	nop	// 062e: 00 00
	nop	// 0630: 00 00
	nop	// 0632: 00 00
	add r1, r0, #0x1	// 0634: 18 07 02 10
	add r0, r0, #-0x1	// 0638: 18 ff 01 10
	lt  r27, r11, r1	// 063c: 98 1a f6 12
	sel.nez  r0, r0, r1, r27	// 0640: 18 1a 00 10
	st  r0, [p6, #4]	// 0644: 98 11 14 0e
	nop	// 0648: 00 00
	nop	// 064a: 00 00
	nop	// 064c: 00 00
	rel #0x32, r11	// 064e: 18 b8 40 16
	nop	// 0652: 00 00
	nop	// 0654: 00 00
	nop	// 0656: 00 00
	lda  r0, [p6, #8]	// 0658: 98 16 24 06
	nop	// 065c: 00 00
	nop	// 065e: 00 00
	nop	// 0660: 00 00
	nop	// 0662: 00 00
	nop	// 0664: 00 00
	nop	// 0666: 00 00
	add r1, r0, #0x1	// 0668: 18 07 02 10
	add r0, r0, #-0x1	// 066c: 18 ff 01 10
	lt  r27, r11, r1	// 0670: 98 1a f6 12
	sel.nez  r0, r0, r1, r27	// 0674: 18 1a 00 10
	st  r0, [p6, #8]	// 0678: 98 11 24 0e
	nop	// 067c: 00 00
	nop	// 067e: 00 00
	nop	// 0680: 00 00
	rel #0x35, r11	// 0682: 18 b8 a0 16
	nop	// 0686: 00 00
	nop	// 0688: 00 00
	nop	// 068a: 00 00
	lda  r0, [p6, #0]	// 068c: 98 16 04 06
	nop	// 0690: 00 00
	nop	// 0692: 00 00
	nop	// 0694: 00 00
	nop	// 0696: 00 00
	lda  r27, [sp, #-24]	// 0698: 18 71 eb 07
	nop	// 069c: 00 00
	add r1, r0, #0x1	// 069e: 18 07 02 10
	add r0, r0, #-0x1	// 06a2: 18 ff 01 10
	lt  r27, r11, r1	// 06a6: 98 1a f6 12
	mova r2, #0x3; sel.nez  r0, r0, r1, r27	// 06aa: 2c 34 00 00 62 00
	ltu  r1, r10, r2; mov r3, #0x0	// 06b0: 64 01 a0 91 45 50
	sel.eqz  r1, r1, r3, r27	// 06b6: 18 32 42 10
	jnz  r1, #0xb0	// 06ba: 84 01 40 58 00 08
	nop	// 06c0: 00 00
	nop	// 06c2: 00 00
	add r10, r10, #0x1	// 06c4: 18 07 94 12
	lda  r3, [sp, #-16]; ltu  r2, r10, r11	// 06c8: 2c 79 09 25 0e fe
	lda  r2, [sp, #-20]; st  r0, [p6, #0]; add  r27, r27, r2	// 06ce: fa 20 f6 06 80 11 04 26 8a fd
	lda  r4, [sp, #-12]	// 06d8: 18 91 f4 07
	nop	// 06dc: 00 00
	lda  r5, [sp, #-8]	// 06de: 18 b1 f8 07
	nop	// 06e2: 00 00
	nop	// 06e4: 00 00
	nop	// 06e6: 00 00
	movxm r1, #0x7fffffff	// 06e8: 44 fe bf f0 ff 7f
	add r4, r4, #0x1	// 06ee: 18 07 08 11
	ltu  r0, r4, r11	// 06f2: 98 bc 00 11
	add  r5, r5, r0	// 06f6: 98 00 4a 11
	xor  r0, r4, r9	// 06fa: 98 96 00 11
	xor  r1, r5, r1	// 06fe: 98 16 42 11
	or  r0, r0, r1	// 0702: 98 15 00 10
	jnz  r0, #0xa0	// 0706: 84 01 40 50 00 00
	nop	// 070c: 00 00
	nop	// 070e: 00 00
	nop	// 0710: 00 00
	nop	// 0712: 00 00
	nop	// 0714: 00 00
	lda  p6, [sp, #-64]	// 0716: 18 19 c3 07
	lda  r15, [sp, #-60]	// 071a: 18 f1 c5 07
	lda  r14, [sp, #-56]	// 071e: 18 d1 c9 07
	lda  lr, [sp, #-28]	// 0722: 18 39 e4 07
	lda  r13, [sp, #-52]	// 0726: 18 b1 cd 07
	lda  r12, [sp, #-48]	// 072a: 18 91 d1 07
	lda  r11, [sp, #-44]	// 072e: 18 71 d5 07
	lda  r10, [sp, #-40]	// 0732: 18 51 d9 07
	lda  r9, [sp, #-36]	// 0736: 18 31 dd 07
	lda  r8, [sp, #-32]	// 073a: 18 11 e1 07
	ret lr	// 073e: 18 00 28 10
	nop	// 0742: 00 00
	nop	// 0744: 00 00
	nop	// 0746: 00 00
	paddxm  [sp], #-0x40	// 0748: c4 01 00 00 f8 ff
	nop	// 074e: 00 00
	mova r0, #0x0; nopb; nopx	// 0750: 12 00 00 20 00 00 00 00
	mova r3, #0x1d; movx r2, #0x8; mov r1, #0x100	// 0758: ba 58 00 29 08 21 00 00 a3 03
	mova r6, #0xe; movx r5, #0x200; mov r4, #0x3c	// 0762: ba 58 3c 88 08 50 10 00 c6 01
	mova r17, #0x1; movx r16, #-0x2; mov r7, #0x80	// 076c: ba 58 80 e8 c8 07 3f 00 31 00
	mova r18, #-0x100; paddxm  [sp], #0x40	// 0776: ba 70 00 00 00 02 00 00 12 e0
	mova r20, #0x3; st  r8, [sp, #-52]; movx r19, #0x2; mov r31, p0	// 0780: 76 78 60 e8 4b 30 81 15 cd 07 74 00
	mova r22, #0x5; st  r9, [sp, #-56]; movx r21, #0x4; mov p0, p1	// 078c: 76 78 60 31 88 50 81 35 c9 07 b6 00
	mova r25, #0x80; st  p6, [sp, #-60]; movx r24, #0x7; mov r23, #0x6	// 0798: 76 58 06 e8 ea 80 81 1d c7 07 19 10
	mova r29, #0x1c; st  p7, [sp, #-64]; event #0; mov r26, #0x0	// 07a4: 76 58 00 48 03 80 80 9d c3 07 9d 03
	nopa; nopb; nops; lshl  r27, r25, r17; nopm; nopv	// 07b0: e1 00 00 78 a5 01 ec b8 33 5b 01 20 00 f0 2c 00
	nopa; add  r28, r27, r18	// 07c0: 2c 41 f2 fd 2c 00
	movs p3, p2; mov m0, r28	// 07c6: 02 70 10 07 00 60 11 71
	padda  [p3], m0; movs p4, p2; lshl  r28, r26, r17; mov m0, r27	// 07ce: 76 78 d0 06 ec c8 35 8b 88 f4 0c 61
	padda  [p4], m0; movs p5, r31; add  r27, r28, r5; mov m0, r28	// 07da: 76 78 10 07 84 b2 39 0b 9f f5 0c 81
	padda  [p5], m0; movs p1, r31; mov m0, r27	// 07e6: ba 72 d0 06 00 0b 9f f1 0c a1
	padda  [p1], m0; mov r8, p5	// 07f0: d4 81 35 f4 0c 21
	mova r28, #0x1; movx r30, #0x0; mov r9, p1	// 07f6: ba 78 60 29 09 e0 01 00 3c 00
	nopa; nopb; lshl  r27, r30, r17; nopm	// 0800: b6 78 a5 01 ec b8 3d 20 00 f0 2c 00
	movs p1, p0; lshl  r30, r30, r17; mov p7, p0	// 080c: 3a 79 60 b0 ef e8 3d 60 11 30
	movs p5, r8; or  r30, r30, r7; mov m0, r27	// 0816: 3a 79 d0 06 ac e3 3d 60 01 b1
	padda  [p7], m0; vldb  x8, [p5], #0x40; movs p6, r9; mov m0, r30	// 0820: f6 70 90 07 00 0b 89 6e 3c fa 0c e1
	padda  [p1], m0; vldb  x1, [p6], #0x40	// 082c: 3c e8 38 fc 0c 21
	vldb  x5, [p7], #0x40	// 0832: 18 74 1d 3f
	vldb  x7, [p1], #0x40	// 0836: 18 f4 1d 39
	add.nc lc, r2, #-0x1	// 083a: 98 7f 71 1d
	vlda.conv.fp32.bf16  cml2, [p3, #0x0]; movxm ls, #0x930	// 083e: ba 10 98 7c 00 00 00 70 a5 60
	vlda.conv.fp32.bf16  cml1, [p3, #0x40]; movxm le, #0xa40	// 0848: ba 10 20 bd 01 00 00 70 95 62
	vlda.conv.fp32.bf16  cml4, [p4, #0x0]; vshuffle x10, x8, x8, r3	// 0852: d4 18 88 7a c5 80
	vlda.conv.fp32.bf16  cml0, [p4, #0x40]; vshuffle x3, x1, x1, r3	// 0858: d4 18 11 73 85 82
	vextbcstshfl.64  x9, x10, r0, r29	// 085e: 78 33 d0 1c
	vextbcst.128  x11, x5, #0x0	// 0862: 58 03 ac 1d
	vextbcst.128  x0, x7, #0x0	// 0866: 58 03 3c 18
	vextbcstshfl.64  x2, x3, r0, r29; vmac.f dm2, dm2, x9, x11, r4	// 086a: 62 61 53 22 66 33 18 01
	vldb  x8, [p7], #0x1c0; vextbcstshfl.64  x4, x10, r17, r29; vmac.f dm3, dm1, x9, x0, r4	// 0872: 4a 01 32 23 66 73 54 6a fc 0e
	vldb  x1, [p1], #0x1c0; vextbcst.128  x6, x5, #0x1; vmac.f dm4, dm4, x2, x11, r4	// 087c: 4a 61 85 24 46 07 2c eb f8 02
	vextbcst.128  x8, x7, #0x1; vmac.f dm0, dm0, x2, x0, r4	// 0886: 62 01 04 20 46 07 3c 04
	vextbcstshfl.64  x1, x3, r17, r29; vmac.f dm1, dm2, x4, x6, r4	// 088e: 62 c1 48 21 66 73 9c 00
	vextbcstshfl.64  x9, x10, r19, r29; vmac.f dm3, dm3, x4, x8, r4	// 0896: 62 01 69 23 66 f3 d4 04
	vextbcst.128  x11, x5, #0x2; vmac.f dm4, dm4, x1, x6, r4	// 089e: 62 c1 82 24 46 0b ac 05
	vextbcst.128  x0, x7, #0x2; vmac.f dm0, dm0, x1, x8, r4	// 08a6: 62 01 03 20 46 0b 3c 00
	vextbcstshfl.64  x4, x3, r19, r29; vmac.f dm1, dm1, x9, x11, r4	// 08ae: 62 61 33 21 66 f3 1c 02
	vextbcst.128  x5, x5, #0x3; vmac.f dm3, dm3, x9, x0, r4	// 08b6: 62 01 72 23 46 0f ac 02
	vextbcstshfl.64  x2, x10, r20, r29; vmac.f dm4, dm4, x4, x11, r4	// 08be: 62 61 89 24 66 33 55 01
	vextbcst.128  x7, x7, #0x3; vmac.f dm0, dm0, x4, x0, r4	// 08c6: 62 01 08 20 46 0f bc 03
	vextbcstshfl.64  x6, x3, r20, r29; vmac.f dm1, dm1, x2, x5, r4	// 08ce: 62 a1 24 21 66 33 1d 03
	vextbcstshfl.64  x9, x10, r21, r29; vmac.f dm3, dm3, x2, x7, r4	// 08d6: 62 e1 64 23 66 73 d5 04
	vextbcst.128  x11, x8, #0x0; vmac.f dm4, dm4, x6, x5, r4	// 08de: 62 a1 8c 24 46 03 c4 05
	vextbcst.128  x0, x1, #0x0; vmac.f dm0, dm0, x6, x7, r4	// 08e6: 62 e1 0c 20 46 03 0c 00
	vextbcstshfl.64  x5, x3, r21, r29; vmac.f dm1, dm1, x9, x11, r4	// 08ee: 62 61 33 21 66 73 9d 02
	vextbcstshfl.64  x2, x10, r22, r29; vmac.f dm3, dm3, x9, x0, r4	// 08f6: 62 01 72 23 66 b3 55 01
	vextbcst.128  x7, x8, #0x1; vmac.f dm4, dm4, x5, x11, r4	// 08fe: 62 61 8b 24 46 07 c4 03
	vextbcst.128  x4, x1, #0x1; vmac.f dm0, dm0, x5, x0, r4	// 0906: 62 01 0a 20 46 07 0c 02
	vextbcstshfl.64  x6, x3, r22, r29; vmac.f dm1, dm1, x2, x7, r4	// 090e: 62 e1 24 21 66 b3 1d 03
	vextbcstshfl.64  x9, x10, r23, r29; vmac.f dm3, dm3, x2, x4, r4	// 0916: 62 81 64 23 66 f3 d5 04
	vextbcst.128  x11, x8, #0x2; vmac.f dm4, dm4, x6, x7, r4	// 091e: 62 e1 8c 24 46 0b c4 05
	or  r27, r28, r28; vextbcst.128  x0, x1, #0x2; vmac.f dm0, dm0, x6, x4, r4	// 0926: 5a 81 0c 20 b5 c0 80 c5 37 07
	nopa; vldb  x8, [p5], #0x40; nopx; vextbcstshfl.64  x5, x3, r23, r29; vmac.f dm1, dm1, x9, x11, r4	// 0930: 4e 61 33 21 37 df 29 00 00 68 3c fa 2c 00
	vldb  x1, [p6], #0x40; vextbcstshfl.64  x10, x10, r24, r29; vmac.f dm3, dm3, x9, x0, r4	// 093e: 4a 01 72 23 66 33 56 ed 38 0c
	vldb  x5, [p7], #0x40; vextbcst.128  x8, x8, #0x3; vmac.f dm4, dm4, x5, x11, r4	// 0948: 4a 61 8b 24 46 0f 44 ec 3a 0e
	vldb  x7, [p1], #0x40; vextbcst.128  x1, x1, #0x3; vmac.f dm0, dm0, x5, x0, r4	// 0952: 4a 01 0a 20 46 0f 8c e8 3b 02
	vextbcstshfl.64  x3, x3, r24, r29; vmac.f dm2, dm1, x10, x8, r4	// 095c: 62 01 35 22 66 33 9e 01
	vmac.f dm1, dm3, x10, x1, r4	// 0964: 48 21 74 21
	vmac.f dm4, dm4, x3, x8, r4	// 0968: 48 01 87 24
	vshuffle x10, x8, x8, r3; vmac.f dm0, dm0, x3, x1, r4	// 096c: 62 21 06 20 66 0c 44 05
	vshuffle x3, x1, x1, r3	// 0974: 78 8c 88 19
	vextbcstshfl.64  x9, x10, r0, r29	// 0978: 78 33 d0 1c
	vextbcst.128  x11, x5, #0x0	// 097c: 58 03 ac 1d
	vextbcst.128  x0, x7, #0x0	// 0980: 58 03 3c 18
	vextbcstshfl.64  x2, x3, r0, r29; vmac.f dm2, dm2, x9, x11, r4	// 0984: 62 61 53 22 66 33 18 01
	vldb  x8, [p7], #0x1c0; vextbcstshfl.64  x4, x10, r17, r29; vmac.f dm3, dm1, x9, x0, r4	// 098c: 4a 01 32 23 66 73 54 6a fc 0e
	vldb  x1, [p1], #0x1c0; vextbcst.128  x6, x5, #0x1; vmac.f dm4, dm4, x2, x11, r4	// 0996: 4a 61 85 24 46 07 2c eb f8 02
	vextbcst.128  x8, x7, #0x1; vmac.f dm0, dm0, x2, x0, r4	// 09a0: 62 01 04 20 46 07 3c 04
	vextbcstshfl.64  x1, x3, r17, r29; vmac.f dm1, dm2, x4, x6, r4	// 09a8: 62 c1 48 21 66 73 9c 00
	vextbcstshfl.64  x9, x10, r19, r29; vmac.f dm3, dm3, x4, x8, r4	// 09b0: 62 01 69 23 66 f3 d4 04
	vextbcst.128  x11, x5, #0x2; vmac.f dm4, dm4, x1, x6, r4	// 09b8: 62 c1 82 24 46 0b ac 05
	vextbcst.128  x0, x7, #0x2; vmac.f dm0, dm0, x1, x8, r4	// 09c0: 62 01 03 20 46 0b 3c 00
	vextbcstshfl.64  x4, x3, r19, r29; vmac.f dm1, dm1, x9, x11, r4	// 09c8: 62 61 33 21 66 f3 1c 02
	vextbcst.128  x5, x5, #0x3; vmac.f dm3, dm3, x9, x0, r4	// 09d0: 62 01 72 23 46 0f ac 02
	vextbcstshfl.64  x2, x10, r20, r29; vmac.f dm4, dm4, x4, x11, r4	// 09d8: 62 61 89 24 66 33 55 01
	vextbcst.128  x7, x7, #0x3; vmac.f dm0, dm0, x4, x0, r4	// 09e0: 62 01 08 20 46 0f bc 03
	vextbcstshfl.64  x6, x3, r20, r29; vmac.f dm1, dm1, x2, x5, r4	// 09e8: 62 a1 24 21 66 33 1d 03
	vextbcstshfl.64  x9, x10, r21, r29; vmac.f dm3, dm3, x2, x7, r4	// 09f0: 62 e1 64 23 66 73 d5 04
	vextbcst.128  x11, x8, #0x0; vmac.f dm4, dm4, x6, x5, r4	// 09f8: 62 a1 8c 24 46 03 c4 05
	vextbcst.128  x0, x1, #0x0; vmac.f dm0, dm0, x6, x7, r4	// 0a00: 62 e1 0c 20 46 03 0c 00
	vextbcstshfl.64  x5, x3, r21, r29; vmac.f dm1, dm1, x9, x11, r4	// 0a08: 62 61 33 21 66 73 9d 02
	vextbcstshfl.64  x2, x10, r22, r29; vmac.f dm3, dm3, x9, x0, r4	// 0a10: 62 01 72 23 66 b3 55 01
	vextbcst.128  x7, x8, #0x1; vmac.f dm4, dm4, x5, x11, r4	// 0a18: 62 61 8b 24 46 07 c4 03
	vextbcst.128  x4, x1, #0x1; vmac.f dm0, dm0, x5, x0, r4	// 0a20: 62 01 0a 20 46 07 0c 02
	vextbcstshfl.64  x6, x3, r22, r29; vmac.f dm1, dm1, x2, x7, r4	// 0a28: 62 e1 24 21 66 b3 1d 03
	vextbcstshfl.64  x9, x10, r23, r29; vmac.f dm3, dm3, x2, x4, r4	// 0a30: 62 81 64 23 66 f3 d5 04
	vextbcst.128  x11, x8, #0x2; vmac.f dm4, dm4, x6, x7, r4	// 0a38: 62 e1 8c 24 46 0b c4 05
	nopa; nopb; nops; nopx; vextbcst.128  x0, x1, #0x2; vmac.f dm0, dm0, x6, x4, r4	// 0a40: 0b 64 00 a9 05 06 00 00 00 5b 01 20 00 f0 2c 00
	mova r28, #0x0; nopb; nops; movx r30, #0x80; vextbcstshfl.64  x5, x3, r23, r29; vmac.f dm1, dm1, x9, x11, r4	// 0a50: 0b 9b 09 b9 f9 4e 09 e0 05 5b 01 20 00 00 1c 00
	nopa; nopb; nopx; vextbcstshfl.64  x10, x10, r24, r29; vmac.f dm3, dm3, x9, x0, r4	// 0a60: 4e 01 72 23 37 63 55 00 00 20 00 f0 2c 00
	vextbcst.128  x8, x8, #0x3; vmac.f dm4, dm4, x5, x11, r4	// 0a6e: 62 61 8b 24 46 0f 44 04
	vextbcst.128  x1, x1, #0x3; vmac.f dm0, dm0, x5, x0, r4	// 0a76: 62 01 0a 20 46 0f 8c 00
	vextbcstshfl.64  x3, x3, r24, r29; vmac.f dm2, dm1, x10, x8, r4	// 0a7e: 62 01 35 22 66 33 9e 01
	vmac.f dm1, dm3, x10, x1, r4	// 0a86: 48 21 74 21
	vmac.f dm4, dm4, x3, x8, r4	// 0a8a: 48 01 87 24
	vmac.f dm0, dm0, x3, x1, r4	// 0a8e: 48 21 06 20
	nop	// 0a92: 00 00
	nop	// 0a94: 00 00
	vst.conv.bf16.fp32  cml2, [p3], #0x40	// 0a96: 18 23 1d 0b
	jnz  r27, #0x800	// 0a9a: 84 01 40 00 04 d8
	nop	// 0aa0: 00 00
	vst.conv.bf16.fp32  cml1, [p3], #0x40	// 0aa2: 18 a3 1c 0b
	vst.conv.bf16.fp32  cml4, [p4], #0x40	// 0aa6: 18 23 1e 0c
	vst.conv.bf16.fp32  cml0, [p4], #0x40	// 0aaa: 18 23 1c 0c
	nop	// 0aae: 00 00
	add r16, r16, #0x2	// 0ab0: 18 0b 20 14
	ltu  r27, r16, r6	// 0ab4: 98 6c 36 14
	jnz  r27, #0x7b0	// 0ab8: 84 01 40 d8 03 d8
	nop	// 0abe: 00 00
	nop	// 0ac0: 00 00
	nop	// 0ac2: 00 00
	add  r26, r26, r5	// 0ac4: 98 50 b4 16
	add  r25, r25, r1	// 0ac8: 98 10 72 16
	lda  p7, [sp, #-64]; event #1	// 0acc: 2c 00 20 24 73 f8
	lda  p6, [sp, #-60]	// 0ad2: 18 19 c7 07
	lda  r9, [sp, #-56]	// 0ad6: 18 31 c9 07
	lda  r8, [sp, #-52]	// 0ada: 18 11 cd 07
	ret lr	// 0ade: 18 00 28 10
	nop	// 0ae2: 00 00
	nop	// 0ae4: 00 00
	nop	// 0ae6: 00 00
	paddxm  [sp], #-0x40	// 0ae8: c4 01 00 00 f8 ff
	nop	// 0aee: 00 00
	nopa; nopb; nops; movxm ls, #0xb70; nopv	// 0af0: e1 00 00 10 b8 7d 00 00 00 5b 01 20 00 f0 2c 00
	mova r0, #0x40; nopb; movxm le, #0xb80	// 0b00: b6 10 c0 bd 01 00 00 20 00 00 00 08
	add.nc lc, r0, #0x0	// 0b0c: 18 00 70 1d
	nopa; nopb; nops; nopxm; nopv	// 0b10: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; nopxm; nopv	// 0b20: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; nopxm; nopv	// 0b30: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; nopxm; nopv	// 0b40: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	mova r1, #0x0; nopb; nops; nopxm; nopv	// 0b50: e1 00 00 00 00 00 00 00 00 5b 01 20 00 00 01 00
	nopa; nopb; nops; event #0; vbcst.16  x0, r1; nopv	// 0b60: e1 00 00 78 b9 02 00 80 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; add  r2, r1, r0; mov dj0, r1; nopv	// 0b70: e1 00 00 78 50 40 04 20 02 5b 01 20 00 f0 2c 00
	nopa; nopb; vst  x0, [p0, dj0]; nopx; mov r1, r2; nopv	// 0b80: e1 00 00 78 90 28 00 00 00 13 00 20 00 f0 2c 00
	ret lr	// 0b90: 18 00 28 10
	nop	// 0b94: 00 00
	nop	// 0b96: 00 00
	nop	// 0b98: 00 00
	nop	// 0b9a: 00 00
	event #1	// 0b9c: 18 00 10 12
	nopa; nopb; nops; jl #0x20; nopv	// 0ba0: e1 00 00 40 00 00 04 00 00 5b 01 20 00 f0 2c 00
	nopa; paddxm  [sp], #0x40	// 0bb0: ba 70 00 00 00 02 00 f0 2c 00
	st  p7, [sp, #-64]	// 0bba: 98 9d c3 0f
	st  lr, [sp, #-60]; mov p7, sp	// 0bbe: 02 70 f0 b2 03 b0 87 f8
	padda  [p7], #-0x40	// 0bc6: 98 67 fc 07
	mova p0, #0x0; movx r1, #0x0	// 0bca: 2c 02 04 40 03 00
	nopa; nopb; nops; done; nopm; nopv	// 0bd0: e1 00 00 78 a5 01 00 40 00 5b 01 20 00 f0 2c 00
	nopx	// 0be0: 18 00 00 10
	nop	// 0be4: 00 00
	nop	// 0be6: 00 00
	nop	// 0be8: 00 00
	nop	// 0bea: 00 00
	lda  lr, [sp, #-60]	// 0bec: 18 39 c4 07
	nop	// 0bf0: 00 00
	nop	// 0bf2: 00 00
	nop	// 0bf4: 00 00
	nop	// 0bf6: 00 00
	nop	// 0bf8: 00 00
	lda  p7, [sp, #-64]	// 0bfa: 18 99 c3 07
	ret lr	// 0bfe: 18 00 28 10
	nop	// 0c02: 00 00
	nop	// 0c04: 00 00
	nop	// 0c06: 00 00
	paddxm  [sp], #-0x40	// 0c08: c4 01 00 00 f8 ff
	nop	// 0c0e: 00 00
