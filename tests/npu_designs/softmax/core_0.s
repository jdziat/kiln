// Core program from softmax_2048x32.mlir.prj, listed by amdoss-aie2p-objdump.
// amdoss-aie2p-as reassembles it to the vendor bytes.
.return_align 0
	jl #0x860	// 0000: 04 01 00 30 04 00
	movxm sp, #0x70000	// 0006: 44 00 e0 09 07 00
	nop	// 000c: 00 00
	nop	// 000e: 00 00
	nop	// 0010: 00 00
	nop	// 0012: 00 00
	nopa; nopb; nopm; nopv	// 0014: 26 1c 00 00 e2 4a 03 20 00 f0 2c 00
	paddxm  [sp], #0x40	// 0020: c4 01 00 00 08 00
	st  r8, [sp, #-48]	// 0026: 98 15 d1 0f
	st  r9, [sp, #-52]	// 002a: 98 35 cd 0f
	st  r10, [sp, #-56]	// 002e: 98 55 c9 0f
	st  r11, [sp, #-60]	// 0032: 98 75 c5 0f
	st  r12, [sp, #-64]	// 0036: 98 95 c1 0f
	mova r10, #0x0; st  lr, [sp, #-44]; movx r9, #0x1; mov r8, #-0x1	// 003a: 76 58 ff 0f 29 90 80 3d d4 07 0a 00
	mova r12, #0x0; movxm r11, #0x7fffffff	// 0046: ba 90 ff 6f fd ff 1f 00 0c 00
	nopa; nopb; nops; acq #0x32, r8; nopm; nopv	// 0050: e1 00 00 78 a5 01 40 14 32 5b 01 20 00 f0 2c 00
	nop	// 0060: 00 00
	jl #0x4a0	// 0062: 04 01 00 50 02 00
	nop	// 0068: 00 00
	acq #0x31, r8	// 006a: 18 88 22 16
	movxm p0, #0x71400	// 006e: 44 00 c8 10 07 00
	movxm p1, #0x70400	// 0074: 44 00 c8 02 07 00
	movxm r0, #0x400	// 007a: 44 00 28 00 00 00
	nopa; nopb; rel #0x30, r9; nopm	// 0080: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 008c: 00 00
	nop	// 008e: 00 00
	nop	// 0090: 00 00
	rel #0x33, r9	// 0092: 18 98 60 16
	nop	// 0096: 00 00
	nop	// 0098: 00 00
	nop	// 009a: 00 00
	acq #0x32, r8	// 009c: 18 88 42 16
	nop	// 00a0: 00 00
	jl #0x4a0	// 00a2: 04 01 00 50 02 00
	nop	// 00a8: 00 00
	acq #0x31, r8	// 00aa: 18 88 22 16
	movxm p0, #0x71c00	// 00ae: 44 00 d8 10 07 00
	movxm p1, #0x70c00	// 00b4: 44 00 d8 02 07 00
	movxm r0, #0x400	// 00ba: 44 00 28 00 00 00
	nopa; nopb; rel #0x30, r9; nopm	// 00c0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 00cc: 00 00
	nop	// 00ce: 00 00
	nop	// 00d0: 00 00
	rel #0x33, r9	// 00d2: 18 98 60 16
	nop	// 00d6: 00 00
	nop	// 00d8: 00 00
	nop	// 00da: 00 00
	acq #0x32, r8	// 00dc: 18 88 42 16
	nop	// 00e0: 00 00
	jl #0x4a0	// 00e2: 04 01 00 50 02 00
	nop	// 00e8: 00 00
	acq #0x31, r8	// 00ea: 18 88 22 16
	movxm p0, #0x71400	// 00ee: 44 00 c8 10 07 00
	movxm p1, #0x70400	// 00f4: 44 00 c8 02 07 00
	movxm r0, #0x400	// 00fa: 44 00 28 00 00 00
	nopa; nopb; rel #0x30, r9; nopm	// 0100: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 010c: 00 00
	nop	// 010e: 00 00
	nop	// 0110: 00 00
	rel #0x33, r9	// 0112: 18 98 60 16
	nop	// 0116: 00 00
	nop	// 0118: 00 00
	nop	// 011a: 00 00
	acq #0x32, r8	// 011c: 18 88 42 16
	nop	// 0120: 00 00
	jl #0x4a0	// 0122: 04 01 00 50 02 00
	nop	// 0128: 00 00
	acq #0x31, r8	// 012a: 18 88 22 16
	movxm p0, #0x71c00	// 012e: 44 00 d8 10 07 00
	movxm p1, #0x70c00	// 0134: 44 00 d8 02 07 00
	movxm r0, #0x400	// 013a: 44 00 28 00 00 00
	nopa; nopb; rel #0x30, r9; nopm	// 0140: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 014c: 00 00
	nop	// 014e: 00 00
	nop	// 0150: 00 00
	rel #0x33, r9	// 0152: 18 98 60 16
	nop	// 0156: 00 00
	nop	// 0158: 00 00
	nop	// 015a: 00 00
	acq #0x32, r8	// 015c: 18 88 42 16
	nop	// 0160: 00 00
	jl #0x4a0	// 0162: 04 01 00 50 02 00
	nop	// 0168: 00 00
	acq #0x31, r8	// 016a: 18 88 22 16
	movxm p0, #0x71400	// 016e: 44 00 c8 10 07 00
	movxm p1, #0x70400	// 0174: 44 00 c8 02 07 00
	movxm r0, #0x400	// 017a: 44 00 28 00 00 00
	nopa; nopb; rel #0x30, r9; nopm	// 0180: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 018c: 00 00
	nop	// 018e: 00 00
	nop	// 0190: 00 00
	rel #0x33, r9	// 0192: 18 98 60 16
	nop	// 0196: 00 00
	nop	// 0198: 00 00
	nop	// 019a: 00 00
	acq #0x32, r8	// 019c: 18 88 42 16
	nop	// 01a0: 00 00
	jl #0x4a0	// 01a2: 04 01 00 50 02 00
	nop	// 01a8: 00 00
	acq #0x31, r8	// 01aa: 18 88 22 16
	movxm p0, #0x71c00	// 01ae: 44 00 d8 10 07 00
	movxm p1, #0x70c00	// 01b4: 44 00 d8 02 07 00
	movxm r0, #0x400	// 01ba: 44 00 28 00 00 00
	nopa; nopb; rel #0x30, r9; nopm	// 01c0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 01cc: 00 00
	nop	// 01ce: 00 00
	nop	// 01d0: 00 00
	rel #0x33, r9	// 01d2: 18 98 60 16
	nop	// 01d6: 00 00
	nop	// 01d8: 00 00
	nop	// 01da: 00 00
	acq #0x32, r8	// 01dc: 18 88 42 16
	nop	// 01e0: 00 00
	jl #0x4a0	// 01e2: 04 01 00 50 02 00
	nop	// 01e8: 00 00
	acq #0x31, r8	// 01ea: 18 88 22 16
	movxm p0, #0x71400	// 01ee: 44 00 c8 10 07 00
	movxm p1, #0x70400	// 01f4: 44 00 c8 02 07 00
	movxm r0, #0x400	// 01fa: 44 00 28 00 00 00
	nopa; nopb; rel #0x30, r9; nopm	// 0200: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 020c: 00 00
	nop	// 020e: 00 00
	nop	// 0210: 00 00
	rel #0x33, r9	// 0212: 18 98 60 16
	nop	// 0216: 00 00
	nop	// 0218: 00 00
	nop	// 021a: 00 00
	acq #0x32, r8	// 021c: 18 88 42 16
	nop	// 0220: 00 00
	jl #0x4a0	// 0222: 04 01 00 50 02 00
	nop	// 0228: 00 00
	acq #0x31, r8	// 022a: 18 88 22 16
	movxm p0, #0x71c00	// 022e: 44 00 d8 10 07 00
	movxm p1, #0x70c00	// 0234: 44 00 d8 02 07 00
	movxm r0, #0x400	// 023a: 44 00 28 00 00 00
	nopa; nopb; rel #0x30, r9; nopm	// 0240: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 024c: 00 00
	nop	// 024e: 00 00
	nop	// 0250: 00 00
	rel #0x33, r9	// 0252: 18 98 60 16
	nop	// 0256: 00 00
	nop	// 0258: 00 00
	nop	// 025a: 00 00
	acq #0x32, r8	// 025c: 18 88 42 16
	nop	// 0260: 00 00
	jl #0x4a0	// 0262: 04 01 00 50 02 00
	nop	// 0268: 00 00
	acq #0x31, r8	// 026a: 18 88 22 16
	movxm p0, #0x71400	// 026e: 44 00 c8 10 07 00
	movxm p1, #0x70400	// 0274: 44 00 c8 02 07 00
	movxm r0, #0x400	// 027a: 44 00 28 00 00 00
	nopa; nopb; rel #0x30, r9; nopm	// 0280: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 028c: 00 00
	nop	// 028e: 00 00
	nop	// 0290: 00 00
	rel #0x33, r9	// 0292: 18 98 60 16
	nop	// 0296: 00 00
	nop	// 0298: 00 00
	nop	// 029a: 00 00
	acq #0x32, r8	// 029c: 18 88 42 16
	nop	// 02a0: 00 00
	jl #0x4a0	// 02a2: 04 01 00 50 02 00
	nop	// 02a8: 00 00
	acq #0x31, r8	// 02aa: 18 88 22 16
	movxm p0, #0x71c00	// 02ae: 44 00 d8 10 07 00
	movxm p1, #0x70c00	// 02b4: 44 00 d8 02 07 00
	movxm r0, #0x400	// 02ba: 44 00 28 00 00 00
	nopa; nopb; rel #0x30, r9; nopm	// 02c0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 02cc: 00 00
	nop	// 02ce: 00 00
	nop	// 02d0: 00 00
	rel #0x33, r9	// 02d2: 18 98 60 16
	nop	// 02d6: 00 00
	nop	// 02d8: 00 00
	nop	// 02da: 00 00
	acq #0x32, r8	// 02dc: 18 88 42 16
	nop	// 02e0: 00 00
	jl #0x4a0	// 02e2: 04 01 00 50 02 00
	nop	// 02e8: 00 00
	acq #0x31, r8	// 02ea: 18 88 22 16
	movxm p0, #0x71400	// 02ee: 44 00 c8 10 07 00
	movxm p1, #0x70400	// 02f4: 44 00 c8 02 07 00
	movxm r0, #0x400	// 02fa: 44 00 28 00 00 00
	nopa; nopb; rel #0x30, r9; nopm	// 0300: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 030c: 00 00
	nop	// 030e: 00 00
	nop	// 0310: 00 00
	rel #0x33, r9	// 0312: 18 98 60 16
	nop	// 0316: 00 00
	nop	// 0318: 00 00
	nop	// 031a: 00 00
	acq #0x32, r8	// 031c: 18 88 42 16
	nop	// 0320: 00 00
	jl #0x4a0	// 0322: 04 01 00 50 02 00
	nop	// 0328: 00 00
	acq #0x31, r8	// 032a: 18 88 22 16
	movxm p0, #0x71c00	// 032e: 44 00 d8 10 07 00
	movxm p1, #0x70c00	// 0334: 44 00 d8 02 07 00
	movxm r0, #0x400	// 033a: 44 00 28 00 00 00
	nopa; nopb; rel #0x30, r9; nopm	// 0340: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 034c: 00 00
	nop	// 034e: 00 00
	nop	// 0350: 00 00
	rel #0x33, r9	// 0352: 18 98 60 16
	nop	// 0356: 00 00
	nop	// 0358: 00 00
	nop	// 035a: 00 00
	acq #0x32, r8	// 035c: 18 88 42 16
	nop	// 0360: 00 00
	jl #0x4a0	// 0362: 04 01 00 50 02 00
	nop	// 0368: 00 00
	acq #0x31, r8	// 036a: 18 88 22 16
	movxm p0, #0x71400	// 036e: 44 00 c8 10 07 00
	movxm p1, #0x70400	// 0374: 44 00 c8 02 07 00
	movxm r0, #0x400	// 037a: 44 00 28 00 00 00
	nopa; nopb; rel #0x30, r9; nopm	// 0380: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 038c: 00 00
	nop	// 038e: 00 00
	nop	// 0390: 00 00
	rel #0x33, r9	// 0392: 18 98 60 16
	nop	// 0396: 00 00
	nop	// 0398: 00 00
	nop	// 039a: 00 00
	acq #0x32, r8	// 039c: 18 88 42 16
	nop	// 03a0: 00 00
	jl #0x4a0	// 03a2: 04 01 00 50 02 00
	nop	// 03a8: 00 00
	acq #0x31, r8	// 03aa: 18 88 22 16
	movxm p0, #0x71c00	// 03ae: 44 00 d8 10 07 00
	movxm p1, #0x70c00	// 03b4: 44 00 d8 02 07 00
	movxm r0, #0x400	// 03ba: 44 00 28 00 00 00
	nopa; nopb; rel #0x30, r9; nopm	// 03c0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 03cc: 00 00
	nop	// 03ce: 00 00
	nop	// 03d0: 00 00
	rel #0x33, r9	// 03d2: 18 98 60 16
	nop	// 03d6: 00 00
	nop	// 03d8: 00 00
	nop	// 03da: 00 00
	acq #0x32, r8	// 03dc: 18 88 42 16
	nop	// 03e0: 00 00
	jl #0x4a0	// 03e2: 04 01 00 50 02 00
	nop	// 03e8: 00 00
	acq #0x31, r8	// 03ea: 18 88 22 16
	movxm p0, #0x71400	// 03ee: 44 00 c8 10 07 00
	movxm p1, #0x70400	// 03f4: 44 00 c8 02 07 00
	movxm r0, #0x400	// 03fa: 44 00 28 00 00 00
	nopa; nopb; rel #0x30, r9; nopm	// 0400: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 040c: 00 00
	nop	// 040e: 00 00
	nop	// 0410: 00 00
	rel #0x33, r9	// 0412: 18 98 60 16
	nop	// 0416: 00 00
	nop	// 0418: 00 00
	nop	// 041a: 00 00
	acq #0x32, r8	// 041c: 18 88 42 16
	nop	// 0420: 00 00
	jl #0x4a0	// 0422: 04 01 00 50 02 00
	nop	// 0428: 00 00
	acq #0x31, r8	// 042a: 18 88 22 16
	movxm p0, #0x71c00	// 042e: 44 00 d8 10 07 00
	movxm p1, #0x70c00	// 0434: 44 00 d8 02 07 00
	movxm r0, #0x400	// 043a: 44 00 28 00 00 00
	nopa; rel #0x30, r9; nopm	// 0440: ba 78 a5 01 c0 04 30 f0 2c 00
	add r10, r10, #0x1	// 044a: 18 07 94 12
	ltu  r0, r10, r9	// 044e: 98 9c 80 12
	add  r12, r12, r0	// 0452: 98 00 18 13
	xor  r0, r10, r8	// 0456: 98 86 80 12
	xor  r1, r12, r11	// 045a: 98 b6 02 13
	or  r0, r0, r1	// 045e: 98 15 00 10
	jnz  r0, #0x50	// 0462: 84 01 40 28 00 00
	nop	// 0468: 00 00
	rel #0x33, r9	// 046a: 18 98 60 16
	nop	// 046e: 00 00
	nop	// 0470: 00 00
	nop	// 0472: 00 00
	lda  lr, [sp, #-44]	// 0474: 18 39 d4 07
	nop	// 0478: 00 00
	lda  r12, [sp, #-64]	// 047a: 18 91 c1 07
	lda  r11, [sp, #-60]	// 047e: 18 71 c5 07
	lda  r10, [sp, #-56]	// 0482: 18 51 c9 07
	lda  r9, [sp, #-52]	// 0486: 18 31 cd 07
	lda  r8, [sp, #-48]	// 048a: 18 11 d1 07
	ret lr	// 048e: 18 00 28 10
	nop	// 0492: 00 00
	nop	// 0494: 00 00
	nop	// 0496: 00 00
	paddxm  [sp], #-0x40	// 0498: c4 01 00 00 f8 ff
	nop	// 049e: 00 00
	nopa; nopb; nops; paddxm  [sp], #0x180; nopv	// 04a0: e1 00 00 70 00 00 00 0c 00 5b 01 20 00 f0 2c 00
	st  lr, [sp, #-344]; nopx	// 04b0: 5c 00 00 b0 07 d5
	st  r8, [sp, #-348]	// 04b6: 98 15 a5 0e
	st  r9, [sp, #-352]	// 04ba: 98 35 a1 0e
	st  r10, [sp, #-356]	// 04be: 98 55 9d 0e
	mova r1, #0x1f; st  r11, [sp, #-360]	// 04c2: 0c eb 32 0d e1 03
	st  r12, [sp, #-364]; ge  r1, r1, r0	// 04c8: 5c 13 84 b0 b2 d2
	st  r13, [sp, #-368]; jnz  r1, #0x7c0	// 04ce: 3a 61 00 10 f8 00 02 b0 36 d2
	st  r14, [sp, #-372]	// 04d8: 98 d5 8d 0e
	st  r15, [sp, #-376]	// 04dc: 98 f5 89 0e
	st  p6, [sp, #-380]	// 04e0: 98 1d 87 0e
	st  p7, [sp, #-384]	// 04e4: 98 9d 83 0e
	event #0	// 04e8: 18 00 10 10
	movxm r1, #0x3fb9	// 04ec: 44 72 bf 30 00 00
	mova r10, #0x0; vbcst.16  x2, r1	// 04f2: d4 e5 0a 02 0a 00
	vbcst.32  x0, r10	// 04f8: f8 72 2a 18
	mov r11, r10	// 04fc: f8 20 d5 1a
	mova r1, #-0x1f; st  p1, [sp, #-256]; vbcst.64  x0, r11:r10	// 0500: ba 72 b9 15 80 9d 00 07 21 fc
	mova r2, #-0x1b; vst  x0, [sp, #-0xc0]; ashl  r1, r0, r1; vmov bmll0, x0	// 050a: 76 78 49 00 f4 10 00 33 f4 07 a2 fc
	vst  x2, [sp, #-0x140]; lshl  r1, r1, r2; vmov bmlh0, x0	// 0516: 3a 79 49 20 6c 11 02 60 96 fd
	mova r1, #-0x5; vst  bmll0, [sp, #-0x80]; add  r0, r0, r1; mov r3, #0x20	// 0520: 76 58 20 68 84 00 80 16 f8 07 61 ff
	mova r15, #0x10; vst  bmlh0, [sp, #-0x40]; ashl  r14, r0, r1; mov r9, #0x33c	// 052c: 76 58 3c 2b f5 e0 80 36 fc 07 0f 02
	mova r13, #0x0; st  r14, [sp, #-252]; movx r12, #0x3c; mov r4, #0x8	// 0538: 76 58 08 88 88 c7 80 d5 05 07 0d 00
	mova r11, #0x2; movs p6, p0; movx r2, #0x4; mov p7, p0	// 0544: 76 78 60 b0 8b 20 00 8b 80 06 4b 00
	nopa; vldb  x0, [p7], #0x40; nops; nopxm; nopv	// 0550: e1 00 00 00 00 00 00 00 00 5b 01 68 38 fe 2c 00
	nopx	// 0560: 18 00 00 10
	nop	// 0564: 00 00
	nop	// 0566: 00 00
	nop	// 0568: 00 00
	nop	// 056a: 00 00
	nop	// 056c: 00 00
	vmul.f dm1, x0, x2, r9	// 056e: 48 41 e0 49
	nop	// 0572: 00 00
	nop	// 0574: 00 00
	nop	// 0576: 00 00
	nop	// 0578: 00 00
	nop	// 057a: 00 00
	vconv.bf16.fp32  x2, cml1	// 057c: 18 96 10 09
	nop	// 0580: 00 00
	vshift x4, x2, x0, r3	// 0582: d8 0e 10 1a
	vmax_lt.bf16  x6, r16, x2, x4	// 0586: f8 6c 12 1b
	vshift x8, x6, x0, r15	// 058a: d8 3e 30 1c
	vmax_lt.bf16  x10, r16, x6, x8	// 058e: f8 6c 34 1d
	vshift x1, x10, x0, r4	// 0592: d8 12 d0 18
	vmax_lt.bf16  x3, r16, x10, x1	// 0596: f8 ec d0 19
	vshift x5, x3, x0, r2	// 059a: d8 0a 98 1a
	vmax_lt.bf16  x7, r16, x3, x5	// 059e: f8 ec 9a 1b
	vshift x9, x7, x0, r11	// 05a2: d8 2e b8 1c
	jl #0x800	// 05a6: 04 01 00 00 04 00
	vmax_lt.bf16  x11, r16, x7, x9	// 05ac: f8 ec bc 1d
	vextract.16  r0, x11, #0x0, vaddsign1	// 05b0: b8 81 2d 18
	nop	// 05b4: 00 00
	lshl  r8, r0, r15	// 05b6: 98 fd 10 10
	or  r1, r10, r10; mov r2, r8	// 05ba: e4 41 28 b1 54 50
	add r14, r14, #-0x1	// 05c0: 18 ff 9d 13
	jnz  r14, #0x550	// 05c4: 84 01 40 a8 02 70
	nop	// 05ca: 00 00
	nop	// 05cc: 00 00
	nop	// 05ce: 00 00
	mova r2, #0x4; lt  r27, r0, r13; mov r4, #0x8	// 05d0: ba 58 08 88 d4 b6 01 00 82 00
	vlda  x2, [sp, #-0x140]; sel.nez  r10, r8, r10, r27; mov r3, #0x20	// 05da: ba 58 20 68 50 a5 10 70 97 fd
	lda  r1, [sp, #-252]; vinsert.32  x0, x0, #0, r10	// 05e4: d4 a2 02 20 86 e0
	lda  p1, [sp, #-256]; vmov bmll0, x0	// 05ea: d4 25 01 20 13 e0
	nop	// 05f0: 00 00
	vconv.bf16.fp32  wl0, bmll0; movxm ls, #0x620	// 05f2: 3a 11 10 7b 00 00 00 c0 02 08
	movxm le, #0x680	// 05fc: 44 00 ed 06 00 00
	vextbcst.16  x0, x0, #0x0	// 0602: 58 03 01 18
	vconv.fp32.bf16 cml1, x0	// 0606: f8 8a 01 19
	vlda  bmlh0, [sp, #-0x40]; add.nc lc, r1, #0x0	// 060a: 14 00 e1 ba 85 ff
	vlda  bmll0, [sp, #-0x80]; nopb; nops; nopx; mov p0, p1; nopv	// 0610: e1 00 00 78 60 31 00 00 00 5b 01 20 00 b0 01 ff
	nopa; vldb  x8, [p6], #0x40; nops; nopxm; nopv	// 0620: e1 00 00 00 00 00 00 00 00 5b 01 68 3c fc 2c 00
	nopa; nopb; nops; nopxm; nopv	// 0630: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; nopxm; nopv	// 0640: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopxm	// 0650: ba 00 00 00 00 00 00 f0 2c 00
	nop	// 065a: 00 00
	nop	// 065c: 00 00
	nop	// 065e: 00 00
	vmul.f dm4, x8, x2, r9	// 0660: 48 41 f0 4c
	nop	// 0664: 00 00
	nop	// 0666: 00 00
	vsub.f dm3, dm4, dm1, r12	// 0668: 48 3f 84 63
	nop	// 066c: 00 00
	nop	// 066e: 00 00
	nop	// 0670: 00 00
	nop	// 0672: 00 00
	nop	// 0674: 00 00
	vexp2  wl6, bmll3	// 0676: f8 f2 58 1b
	vexp2  wh6, bmlh3	// 067a: f8 f2 1a 1b
	nop	// 067e: 00 00
	nopa; nopb; vst  x6, [p0], #0x40; nopx; vconv.fp32.bf16 cml2, x6; vadd.f dm0, dm0, dm2, r12	// 0680: eb 41 00 7b c5 06 01 00 00 93 1d 20 00 f0 2c 00
	nopa; nopx	// 0690: 2c 00 00 f0 2c 00
	nop	// 0696: 00 00
	nop	// 0698: 00 00
	nop	// 069a: 00 00
	vlda  x2, [sp, #-0xc0]; vadd.f dm0, dm0, dm1, r12	// 069c: 62 3d 04 60 04 70 97 fe
	vmov bmll1, bmlh0	// 06a4: f8 12 01 19
	nop	// 06a8: 00 00
	nop	// 06aa: 00 00
	nop	// 06ac: 00 00
	nop	// 06ae: 00 00
	vmov x0, bmll0	// 06b0: f8 12 20 18
	vshift x0, x0, x2, r3; vadd.f dm0, dm0, dm1, r12	// 06b4: 62 3d 04 60 c6 0e 01 00
	vmov bmll1, x0	// 06bc: f8 92 00 19
	nop	// 06c0: 00 00
	nop	// 06c2: 00 00
	nop	// 06c4: 00 00
	nop	// 06c6: 00 00
	vmov x0, bmll0	// 06c8: f8 12 20 18
	vshift x0, x0, x2, r15; vadd.f dm0, dm0, dm1, r12	// 06cc: 62 3d 04 60 c6 3e 01 00
	vmov bmll1, x0	// 06d4: f8 92 00 19
	nop	// 06d8: 00 00
	nop	// 06da: 00 00
	nop	// 06dc: 00 00
	nop	// 06de: 00 00
	vmov x0, bmll0	// 06e0: f8 12 20 18
	vshift x0, x0, x2, r4; vadd.f dm0, dm0, dm1, r12	// 06e4: 62 3d 04 60 c6 12 01 00
	vmov bmll1, x0	// 06ec: f8 92 00 19
	nop	// 06f0: 00 00
	nop	// 06f2: 00 00
	nop	// 06f4: 00 00
	nop	// 06f6: 00 00
	vmov x0, bmll0	// 06f8: f8 12 20 18
	vshift x0, x0, x2, r2; vadd.f dm0, dm0, dm1, r12	// 06fc: 62 3d 04 60 c6 0a 01 00
	vmov bmll1, x0	// 0704: f8 92 00 19
	nop	// 0708: 00 00
	nop	// 070a: 00 00
	nop	// 070c: 00 00
	nop	// 070e: 00 00
	vmov x0, bmll0	// 0710: f8 12 20 18
	vextract.32  r0, x0, #0x0, vaddsign1	// 0714: b8 81 02 18
	nop	// 0718: 00 00
	inv  r0, r0	// 071a: 18 04 01 10
	nop	// 071e: 00 00
	nop	// 0720: 00 00
	nop	// 0722: 00 00
	vinsert.32  x0, x0, #0, r0	// 0724: 78 11 00 18
	vmov bmll0, x0	// 0728: f8 92 00 18
	add.nc lc, r1, #0x0	// 072c: 18 80 70 1d
	vconv.bf16.fp32  wl0, bmll0; movxm ls, #0x750	// 0730: 3a 11 a8 7b 00 00 00 c0 02 08
	movxm le, #0x7b0	// 073a: 44 60 ef 06 00 00
	nopa; nopb; movs p0, p1; nopx; vextbcst.16  x0, x0, #0x0; nopv	// 0740: e1 00 00 a8 81 00 00 00 00 8b 84 20 00 f0 2c 00
	nopa; vldb  x4, [p0], #0x40; nops; nopxm; nopv	// 0750: e1 00 00 00 00 00 00 00 00 5b 01 68 3a f0 2c 00
	nopa; nopb; nops; nopxm; nopv	// 0760: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; nopxm; nopv	// 0770: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; nopxm; nopv	// 0780: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nopxm; nops	// 0790: 7e 60 2b 00 00 00 00 00 00 20 00 f0 2c 00
	nop	// 079e: 00 00
	nop	// 07a0: 00 00
	vmul.f dm1, x4, x0, r9	// 07a2: 48 01 e8 49
	nop	// 07a6: 00 00
	nop	// 07a8: 00 00
	nop	// 07aa: 00 00
	nop	// 07ac: 00 00
	nop	// 07ae: 00 00
	nopa; nopb; vst.conv.bf16.fp32  cml1, [p1, #0x0]; nopx; mov p1, p0; nopv	// 07b0: e1 00 00 78 60 b0 00 00 00 a3 04 21 00 f0 2c 00
	lda  p7, [sp, #-384]; event #1	// 07c0: 2c 00 20 24 73 d0
	lda  p6, [sp, #-380]	// 07c6: 18 19 87 06
	lda  r15, [sp, #-376]	// 07ca: 18 f1 89 06
	lda  r14, [sp, #-372]	// 07ce: 18 d1 8d 06
	lda  lr, [sp, #-344]	// 07d2: 18 39 a8 06
	lda  r13, [sp, #-368]	// 07d6: 18 b1 91 06
	lda  r12, [sp, #-364]	// 07da: 18 91 95 06
	lda  r11, [sp, #-360]	// 07de: 18 71 99 06
	lda  r10, [sp, #-356]	// 07e2: 18 51 9d 06
	lda  r9, [sp, #-352]	// 07e6: 18 31 a1 06
	lda  r8, [sp, #-348]	// 07ea: 18 11 a5 06
	ret lr	// 07ee: 18 00 28 10
	nop	// 07f2: 00 00
	nop	// 07f4: 00 00
	nop	// 07f6: 00 00
	paddxm  [sp], #-0x180	// 07f8: c4 01 00 00 d0 ff
	nop	// 07fe: 00 00
	nopa; nopb; ne  r0, r1, r2; nopm; nops	// 0800: 7e 60 2b 00 af 34 80 28 40 20 00 f0 2c 00
	lt  r27, r2, r1	// 080e: 98 1a b6 10
	mova r3, #-0x1; and  r5, r2, r1	// 0812: 2c 29 14 01 e3 ff
	sel.nez  r4, r3, r0, r27	// 0818: 18 0a c8 10
	lt  r27, r1, r2	// 081c: 98 2a 76 10
	sel.nez  r0, r3, r0, r27	// 0820: 18 0a c0 10
	ge  r27, r3, r5	// 0824: 98 59 f6 10
	movxm r3, #0x7fffffff	// 0828: 44 fe bf f1 ff 7f
	sel.nez  r0, r4, r0, r27	// 082e: 18 0a 00 11
	and  r1, r1, r3	// 0832: 98 34 42 10
	and  r2, r2, r3	// 0836: 98 34 84 10
	mova r3, #0x0; or  r27, r2, r1	// 083a: 2c 2b 6c 01 03 00
	sel.eqz  r0, r3, r0, r27	// 0840: 18 02 c0 10
	ret lr	// 0844: 18 00 28 10
	movxm r3, #0x7f800000	// 0848: 44 00 a0 01 80 7f
	mova r4, #0x1; ltu  r27, r3, r2	// 084e: 2c 59 ec 01 24 00
	sel.nez  r0, r4, r0, r27	// 0854: 18 0a 00 11
	ltu  r27, r3, r1	// 0858: 98 1c f6 10
	sel.nez  r0, r4, r0, r27	// 085c: 18 0a 00 11
	nopa; nopb; nops; jl #0x20; nopv	// 0860: e1 00 00 40 00 00 04 00 00 5b 01 20 00 f0 2c 00
	nopa; paddxm  [sp], #0x40	// 0870: ba 70 00 00 00 02 00 f0 2c 00
	st  p7, [sp, #-64]	// 087a: 98 9d c3 0f
	st  lr, [sp, #-60]; mov p7, sp	// 087e: 02 70 f0 b2 03 b0 87 f8
	padda  [p7], #-0x40	// 0886: 98 67 fc 07
	mova p0, #0x0; movx r1, #0x0	// 088a: 2c 02 04 40 03 00
	nopa; nopb; nops; done; nopm; nopv	// 0890: e1 00 00 78 a5 01 00 40 00 5b 01 20 00 f0 2c 00
	nopx	// 08a0: 18 00 00 10
	nop	// 08a4: 00 00
	nop	// 08a6: 00 00
	nop	// 08a8: 00 00
	nop	// 08aa: 00 00
	lda  lr, [sp, #-60]	// 08ac: 18 39 c4 07
	nop	// 08b0: 00 00
	nop	// 08b2: 00 00
	nop	// 08b4: 00 00
	nop	// 08b6: 00 00
	nop	// 08b8: 00 00
	lda  p7, [sp, #-64]	// 08ba: 18 99 c3 07
	ret lr	// 08be: 18 00 28 10
	nop	// 08c2: 00 00
	nop	// 08c4: 00 00
	nop	// 08c6: 00 00
	paddxm  [sp], #-0x40	// 08c8: c4 01 00 00 f8 ff
	nop	// 08ce: 00 00
