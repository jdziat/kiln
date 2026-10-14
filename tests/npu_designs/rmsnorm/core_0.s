// Core program from rmsnorm_128x1024.mlir.prj, listed by amdoss-aie2p-objdump.
// amdoss-aie2p-as reassembles it to the vendor bytes.
.return_align 0
	jl #0x1190	// 0000: 04 01 00 c8 08 00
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
	nopa; nopb; nops; acq #0x31, r8; nopm; nopv	// 0050: e1 00 00 78 a5 01 40 14 31 5b 01 20 00 f0 2c 00
	nop	// 0060: 00 00
	jl #0x4a0	// 0062: 04 01 00 50 02 00
	nop	// 0068: 00 00
	acq #0x32, r8	// 006a: 18 88 42 16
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
	acq #0x31, r8	// 009c: 18 88 22 16
	nop	// 00a0: 00 00
	jl #0x4a0	// 00a2: 04 01 00 50 02 00
	nop	// 00a8: 00 00
	acq #0x32, r8	// 00aa: 18 88 42 16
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
	acq #0x31, r8	// 00dc: 18 88 22 16
	nop	// 00e0: 00 00
	jl #0x4a0	// 00e2: 04 01 00 50 02 00
	nop	// 00e8: 00 00
	acq #0x32, r8	// 00ea: 18 88 42 16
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
	acq #0x31, r8	// 011c: 18 88 22 16
	nop	// 0120: 00 00
	jl #0x4a0	// 0122: 04 01 00 50 02 00
	nop	// 0128: 00 00
	acq #0x32, r8	// 012a: 18 88 42 16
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
	acq #0x31, r8	// 015c: 18 88 22 16
	nop	// 0160: 00 00
	jl #0x4a0	// 0162: 04 01 00 50 02 00
	nop	// 0168: 00 00
	acq #0x32, r8	// 016a: 18 88 42 16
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
	acq #0x31, r8	// 019c: 18 88 22 16
	nop	// 01a0: 00 00
	jl #0x4a0	// 01a2: 04 01 00 50 02 00
	nop	// 01a8: 00 00
	acq #0x32, r8	// 01aa: 18 88 42 16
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
	acq #0x31, r8	// 01dc: 18 88 22 16
	nop	// 01e0: 00 00
	jl #0x4a0	// 01e2: 04 01 00 50 02 00
	nop	// 01e8: 00 00
	acq #0x32, r8	// 01ea: 18 88 42 16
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
	acq #0x31, r8	// 021c: 18 88 22 16
	nop	// 0220: 00 00
	jl #0x4a0	// 0222: 04 01 00 50 02 00
	nop	// 0228: 00 00
	acq #0x32, r8	// 022a: 18 88 42 16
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
	acq #0x31, r8	// 025c: 18 88 22 16
	nop	// 0260: 00 00
	jl #0x4a0	// 0262: 04 01 00 50 02 00
	nop	// 0268: 00 00
	acq #0x32, r8	// 026a: 18 88 42 16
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
	acq #0x31, r8	// 029c: 18 88 22 16
	nop	// 02a0: 00 00
	jl #0x4a0	// 02a2: 04 01 00 50 02 00
	nop	// 02a8: 00 00
	acq #0x32, r8	// 02aa: 18 88 42 16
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
	acq #0x31, r8	// 02dc: 18 88 22 16
	nop	// 02e0: 00 00
	jl #0x4a0	// 02e2: 04 01 00 50 02 00
	nop	// 02e8: 00 00
	acq #0x32, r8	// 02ea: 18 88 42 16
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
	acq #0x31, r8	// 031c: 18 88 22 16
	nop	// 0320: 00 00
	jl #0x4a0	// 0322: 04 01 00 50 02 00
	nop	// 0328: 00 00
	acq #0x32, r8	// 032a: 18 88 42 16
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
	acq #0x31, r8	// 035c: 18 88 22 16
	nop	// 0360: 00 00
	jl #0x4a0	// 0362: 04 01 00 50 02 00
	nop	// 0368: 00 00
	acq #0x32, r8	// 036a: 18 88 42 16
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
	acq #0x31, r8	// 039c: 18 88 22 16
	nop	// 03a0: 00 00
	jl #0x4a0	// 03a2: 04 01 00 50 02 00
	nop	// 03a8: 00 00
	acq #0x32, r8	// 03aa: 18 88 42 16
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
	acq #0x31, r8	// 03dc: 18 88 22 16
	nop	// 03e0: 00 00
	jl #0x4a0	// 03e2: 04 01 00 50 02 00
	nop	// 03e8: 00 00
	acq #0x32, r8	// 03ea: 18 88 42 16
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
	acq #0x31, r8	// 041c: 18 88 22 16
	nop	// 0420: 00 00
	jl #0x4a0	// 0422: 04 01 00 50 02 00
	nop	// 0428: 00 00
	acq #0x32, r8	// 042a: 18 88 42 16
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
	paddxm  [sp], #0x40	// 04a0: c4 01 00 00 08 00
	st  p6, [sp, #-60]	// 04a6: 98 1d c7 0f
	st  p7, [sp, #-64]	// 04aa: 98 9d c3 0f
	st  r12, [sp, #-44]	// 04ae: 98 95 d5 0f
	st  lr, [sp, #-24]	// 04b2: 98 3d e8 0f
	st  r8, [sp, #-28]	// 04b6: 98 15 e5 0f
	st  r9, [sp, #-32]	// 04ba: 98 35 e1 0f
	st  r10, [sp, #-36]	// 04be: 98 55 dd 0f
	st  r11, [sp, #-40]	// 04c2: 98 75 d9 0f
	st  r13, [sp, #-48]	// 04c6: 98 b5 d1 0f
	st  r14, [sp, #-52]	// 04ca: 98 d5 cd 0f
	mova r4, #0xf; st  r15, [sp, #-56]; event #0; mov r8, r0	// 04ce: 76 78 10 08 01 80 80 f5 c9 07 e4 01
	ge  r15, r4, r8	// 04da: 98 89 1e 11
	mova r2, #-0x1f; jnz  r15, #0x5c0	// 04de: ba 60 00 10 b8 00 1e 00 22 fc
	mova r3, #0x20; ashl  r0, r0, r2; mov r1, #0x10	// 04e8: ba 58 10 28 74 01 00 00 03 04
	mova r2, #-0x1c; movx r10, #0x0; mov r6, #-0x4	// 04f2: ba 58 fc cf 08 a0 00 00 82 fc
	mova r7, #0x4; lshl  r2, r0, r2; vbcst.32  x0, r10	// 04fc: ba 78 39 15 6c 21 00 00 87 00
	mova r12, #0x33c; movs p6, p0; add  r5, r8, r2; vmov x2, x0	// 0506: 76 78 49 90 04 51 10 8b 80 06 8c 67
	mova r2, #0x8; movs p7, p1; ashl  r14, r5, r6; mov r0, #0x3c	// 0512: 76 58 3c 08 74 e3 0a 8b 84 07 02 01
	or  r11, r10, r10; add.nc lc, r14, #0x0	// 051e: 24 00 ee ba d4 52
	movxm ls, #0x540	// 0524: 44 80 ea 01 00 00
	movxm le, #0x5a0	// 052a: 44 40 eb 06 00 00
	mova r5, #0x0; nopb; nops; movx r4, #0x1; vbcst.64  x2, r11:r10; nopv	// 0530: e1 00 00 78 b9 95 28 40 00 5b 01 20 00 00 05 00
	nopa; nopb; nops; lshl  r6, r5, r4; nopm; nopv	// 0540: e1 00 00 78 a5 01 6c 62 0a 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; nopx; mov dj0, r6; nopv	// 0550: e1 00 00 78 90 41 00 00 00 5b 01 20 00 f0 2c 00
	nopa; vldb  wl6, [p6, dj0]; nopxm	// 0560: b6 00 00 00 00 00 00 48 03 fc 2c 00
	nop	// 056c: 00 00
	nop	// 056e: 00 00
	nop	// 0570: 00 00
	nop	// 0572: 00 00
	nop	// 0574: 00 00
	nop	// 0576: 00 00
	vmul.f dm0, x6, x6, r12	// 0578: 48 c1 ec 60
	nop	// 057c: 00 00
	nop	// 057e: 00 00
	nop	// 0580: 00 00
	nop	// 0582: 00 00
	vmov bmll1, x2	// 0584: f8 92 04 19
	vmov bmlh0, bmll0	// 0588: f8 12 40 18
	vmov bmhl0, bmll0; vadd.f dm1, dm1, dm0, r0	// 058c: 62 3d 20 01 e6 12 80 00
	vmov bmhh0, bmll0	// 0594: f8 12 c0 18
	nop	// 0598: 00 00
	nop	// 059a: 00 00
	nop	// 059c: 00 00
	nop	// 059e: 00 00
	nopa; nopb; nops; add r5, r5, #0x10; vmov x2, bmll1; nopv	// 05a0: e1 00 00 78 09 92 18 52 0a 5b 01 20 00 f0 2c 00
	nopa; nopb; nopx; vmov x2, bmll1; nops	// 05b0: 7e 60 2b 00 2f 41 12 00 00 20 00 f0 2c 00
	nop	// 05be: 00 00
	nopa; nopb; nops; nopx; vshift x4, x2, x0, r3; nopv	// 05c0: e1 00 00 68 07 08 01 00 00 5b 01 20 00 f0 2c 00
	vmov bmll0, x2; vadd.f dm0, dm0, dm1, r0	// 05d0: 62 3d 04 00 e6 92 04 00
	vmov bmll1, x4	// 05d8: f8 92 08 19
	nop	// 05dc: 00 00
	nop	// 05de: 00 00
	nop	// 05e0: 00 00
	nop	// 05e2: 00 00
	vmov x2, bmll0	// 05e4: f8 12 20 19
	vshift x2, x2, x0, r1; vadd.f dm0, dm0, dm1, r0	// 05e8: 62 3d 04 00 c6 06 10 01
	vmov bmll1, x2	// 05f0: f8 92 04 19
	nop	// 05f4: 00 00
	nop	// 05f6: 00 00
	nop	// 05f8: 00 00
	nop	// 05fa: 00 00
	vmov x2, bmll0	// 05fc: f8 12 20 19
	vshift x2, x2, x0, r2; vadd.f dm0, dm0, dm1, r0	// 0600: 62 3d 04 00 c6 0a 10 01
	vmov bmll1, x2	// 0608: f8 92 04 19
	nop	// 060c: 00 00
	nop	// 060e: 00 00
	nop	// 0610: 00 00
	nop	// 0612: 00 00
	vmov x2, bmll0	// 0614: f8 12 20 19
	vshift x0, x2, x0, r7; vadd.f dm0, dm0, dm1, r0	// 0618: 62 3d 04 00 c6 1e 10 00
	lshl  r0, r14, r7; vmov bmll1, x0	// 0620: e4 25 01 b2 0f 70
	sub  r1, r8, r0	// 0626: 98 01 02 12
	lt  r11, r10, r1	// 062a: 98 1a 96 12
	jz  r11, #0x6b0	// 062e: 84 01 00 58 03 58
	movxm r13, #0x3727c5ac	// 0634: 44 58 ab c6 27 37
	vmov x0, bmll0	// 063a: f8 12 20 18
	vmov x1, bmlh0	// 063e: f8 12 a1 18
	vshuffle x0, x0, x1, r7	// 0642: 78 9c 00 18
	vextract.32  r9, x0, #0x0, vaddsign1	// 0646: b8 81 42 1a
	mova r2, #0x3c; movx r1, #0x1	// 064a: 2c 0a 04 00 82 07
	nopa; nopb; lshl  r3, r0, r1; nopm	// 0650: b6 78 a5 01 ec 30 00 20 00 f0 2c 00
	mov dj0, r3	// 065c: f8 a0 81 18
	lda.s16  r3, [p6, dj0]	// 0660: 98 72 00 06
	nop	// 0664: 00 00
	nop	// 0666: 00 00
	nop	// 0668: 00 00
	nop	// 066a: 00 00
	nop	// 066c: 00 00
	nop	// 066e: 00 00
	vbcst.16  x4, r3	// 0670: f8 72 0d 1a
	nop	// 0674: 00 00
	vmul.f dm2, x4, x4, r2	// 0676: 48 81 e8 12
	nop	// 067a: 00 00
	vinsert.32  x6, x0, #0, r9	// 067c: 78 31 01 1b
	vmov bmlh1, x7	// 0680: f8 92 4e 19
	vmov bmlh0, x1	// 0684: f8 92 42 18
	vmov bmll1, x6	// 0688: f8 92 0c 19
	add r0, r0, #0x1; vmov x0, bmll2; vadd.f dm3, dm1, dm0, r2	// 068c: 5a 3d 20 13 2f 81 02 07 00 00
	ne  r3, r8, r0; vmov bmll0, x0	// 0696: e4 25 01 10 c1 40
	jnz  r3, #0x650	// 069c: 84 01 40 28 03 18
	nop	// 06a2: 00 00
	nop	// 06a4: 00 00
	nop	// 06a6: 00 00
	vmov x0, bmll3	// 06a8: f8 12 2c 18
	vextract.32  r9, x0, #0x0, vaddsign1	// 06ac: b8 81 42 1a
	nopa; nopb; nops; jl #0xd40; nopv	// 06b0: e1 00 00 40 00 00 a8 01 00 5b 01 20 00 f0 2c 00
	nopa; nopx	// 06c0: 2c 00 00 f0 2c 00
	nop	// 06c6: 00 00
	nop	// 06c8: 00 00
	nop	// 06ca: 00 00
	mov r1, r8	// 06cc: f8 20 54 18
	nopa; nopb; nops; jl #0x8b0; nopv	// 06d0: e1 00 00 40 00 00 16 01 00 5b 01 20 00 f0 2c 00
	nopx	// 06e0: 18 00 00 10
	nop	// 06e4: 00 00
	nop	// 06e6: 00 00
	nop	// 06e8: 00 00
	or  r1, r9, r9; mov r2, r0	// 06ea: e4 41 20 b1 52 48
	nopa; nopb; nops; nopx; vinsert.32  x0, x0, #0, r0; nopv	// 06f0: e1 00 00 b8 08 00 00 00 00 5b 01 20 00 f0 2c 00
	nopx; vmov bmlh0, x1	// 0700: e4 25 85 00 00 00
	vmov bmlh1, x3	// 0706: f8 92 46 19
	mova r0, #0x3c; vinsert.32  x2, x0, #0, r13	// 070a: d4 62 03 02 80 07
	vmov bmll0, x0; vadd.f dm0, dm0, dm1, r0	// 0710: 62 3d 04 00 e6 92 00 00
	vmov bmll1, x2	// 0718: f8 92 04 19
	nop	// 071c: 00 00
	nop	// 071e: 00 00
	nop	// 0720: 00 00
	nop	// 0722: 00 00
	vmov x0, bmll0	// 0724: f8 12 20 18
	vextract.32  r0, x0, #0x0, vaddsign1	// 0728: b8 81 02 18
	jnz  r15, #0x7e0	// 072c: 84 01 40 f0 03 78
	nop	// 0732: 00 00
	invsqrt  r9, r0	// 0734: 18 84 12 10
	nop	// 0738: 00 00
	nop	// 073a: 00 00
	nop	// 073c: 00 00
	movxm r0, #0x3f80	// 073e: 44 00 3f 30 00 00
	add.nc lc, r14, #0x0	// 0744: 18 00 77 1d
	vinsert.32  x0, x0, #0, r9	// 0748: 78 31 01 18
	vmov bmll0, x0	// 074c: f8 92 00 18
	movxm ls, #0x780	// 0750: 44 00 ef 01 00 00
	vconv.bf16.fp32  wl2, bmll0; movxm le, #0x7d0	// 0756: 3a 11 e8 bb 01 00 00 c0 02 28
	nopa; nopb; nops; nopx; vbcst.16  x0, r0; nopv	// 0760: e1 00 00 78 b9 00 00 00 00 5b 01 20 00 f0 2c 00
	mova r0, #0x1; nopb; nops; nopx; vextbcst.16  x2, x2, #0x0; nopv	// 0770: e1 00 00 a8 81 88 00 00 00 5b 01 20 00 00 20 00
	nopa; nopb; nops; lshl  r1, r10, r0; nopm; nopv	// 0780: e1 00 00 78 a5 01 6c 10 14 5b 01 20 00 f0 2c 00
	nopa; nopb; nopx; mov dj0, r1; nops	// 0790: 7e 60 2b 00 0f 0a 08 00 00 20 00 f0 2c 00
	vldb  wl8, [p6, dj0]	// 079e: 18 24 02 3e
	nop	// 07a2: 00 00
	nop	// 07a4: 00 00
	nop	// 07a6: 00 00
	nop	// 07a8: 00 00
	nop	// 07aa: 00 00
	nop	// 07ac: 00 00
	vmul.f dm2, x8, x2, r12	// 07ae: 48 41 f0 62
	nop	// 07b2: 00 00
	nop	// 07b4: 00 00
	nop	// 07b6: 00 00
	nop	// 07b8: 00 00
	nop	// 07ba: 00 00
	vconv.bf16.fp32  wl10, bmll2	// 07bc: 18 16 41 0d
	nop	// 07c0: 00 00
	vmul.f dm3, x10, x0, r12	// 07c2: 48 01 f4 63
	nop	// 07c6: 00 00
	nop	// 07c8: 00 00
	nop	// 07ca: 00 00
	nop	// 07cc: 00 00
	nop	// 07ce: 00 00
	nopa; nopb; vst.conv.bf16.fp32  bmll3, [p7, dj0]; add r10, r10, #0x10; nopm; nopv	// 07d0: e1 00 00 78 a5 01 18 a2 94 92 01 27 00 f0 2c 00
	jz  r11, #0x870	// 07e0: 84 01 00 38 04 58
	nopx	// 07e6: 18 00 00 10
	nop	// 07ea: 00 00
	nop	// 07ec: 00 00
	nop	// 07ee: 00 00
	nop	// 07f0: 00 00
	mova r0, #0x4	// 07f2: 18 00 04 00
	mova r12, #0x10; lshl  r10, r14, r0; mov r11, #0x1	// 07f6: ba 58 01 68 6d a0 1c 00 0c 02
	nopa; nopb; nops; lshl  r0, r10, r11; nopm; nopv	// 0800: e1 00 00 78 a5 01 ec 05 14 5b 01 20 00 f0 2c 00
	mov dj0, r0	// 0810: f8 20 80 18
	lda.s16  r0, [p6, dj0]	// 0814: 98 12 00 06
	nop	// 0818: 00 00
	jl #0xe40	// 081a: 04 01 00 20 07 00
	nop	// 0820: 00 00
	nop	// 0822: 00 00
	nop	// 0824: 00 00
	mov r1, r9	// 0826: f8 a0 54 18
	lshl  r2, r0, r12; mov r13, dj0	// 082a: e4 01 a2 b6 99 00
	nopa; nopb; nops; nopx; vinsert.32  x4, x0, #0, r0; nopv	// 0830: e1 00 00 b8 08 00 01 00 00 5b 01 20 00 f0 2c 00
	nopx; mov dj0, r13	// 0840: e4 41 0d 01 00 00
	st.s16  r0, [p7, dj0]; vmov bmll0, x4	// 0846: d4 25 11 e0 02 e0
	nop	// 084c: 00 00
	vconv.bf16.fp32  wl6, bmll0	// 084e: 18 16 40 0b
	nop	// 0852: 00 00
	vextract.16  r0, x6, #0x0, vaddsign1	// 0854: b8 81 19 18
	add r10, r10, #0x1	// 0858: 18 07 94 12
	ne  r0, r8, r10	// 085c: 98 a8 00 12
	jnz  r0, #0x800	// 0860: 84 01 40 00 04 00
	nop	// 0866: 00 00
	nop	// 0868: 00 00
	nop	// 086a: 00 00
	nop	// 086c: 00 00
	nop	// 086e: 00 00
	lda  p7, [sp, #-64]; event #1	// 0870: 2c 00 20 24 73 f8
	lda  p6, [sp, #-60]	// 0876: 18 19 c7 07
	lda  r15, [sp, #-56]	// 087a: 18 f1 c9 07
	lda  r14, [sp, #-52]	// 087e: 18 d1 cd 07
	lda  lr, [sp, #-24]	// 0882: 18 39 e8 07
	lda  r13, [sp, #-48]	// 0886: 18 b1 d1 07
	lda  r12, [sp, #-44]	// 088a: 18 91 d5 07
	lda  r11, [sp, #-40]	// 088e: 18 71 d9 07
	lda  r10, [sp, #-36]	// 0892: 18 51 dd 07
	lda  r9, [sp, #-32]	// 0896: 18 31 e1 07
	lda  r8, [sp, #-28]	// 089a: 18 11 e5 07
	ret lr	// 089e: 18 00 28 10
	nop	// 08a2: 00 00
	nop	// 08a4: 00 00
	nop	// 08a6: 00 00
	paddxm  [sp], #-0x40	// 08a8: c4 01 00 00 f8 ff
	nop	// 08ae: 00 00
	nopa; movxm r16, #0x7fffff	// 08b0: ba 90 ff 0f fe 1f 00 f0 2c 00
	movxm r18, #0x7f800000	// 08ba: 44 00 20 09 80 7f
	xor  r5, r2, r1	// 08c0: 98 16 8a 10
	movxm r4, #-0x80000000	// 08c4: 44 00 20 02 00 80
	mova r3, #-0x17; paddxm  [sp], #0x40	// 08ca: ba 70 00 00 00 02 00 00 23 fd
	lshl  r0, r1, r3	// 08d4: 98 3d 40 10
	st  r8, [sp, #-36]; and  r8, r5, r4	// 08d8: 5c 89 a0 b2 a2 fb
	mova r5, #-0xff; extend.u8  r0, r0	// 08de: 2c 20 01 00 25 e0
	mova r6, #-0xfe; st  r11, [sp, #-48]; add  r4, r0, r5	// 08e4: fa 50 08 00 80 75 d1 07 46 e0
	st  lr, [sp, #-32]; ltu  r7, r4, r6	// 08ee: 5c d9 1c b2 07 fc
	st  r9, [sp, #-40]; jnz  r7, #0xad0	// 08f4: 3a 61 00 10 5a 01 0e b0 26 fb
	st  r10, [sp, #-44]; movxm r19, #0x800000	// 08fe: 3a 11 00 68 02 20 00 b0 aa fa
	st  r12, [sp, #-52]; lshl  r3, r2, r3	// 0908: 5c 7b 0c b1 b2 f9
	st  r13, [sp, #-56]; and  r17, r1, r16	// 090e: 5c 09 c6 b0 36 f9
	st  r14, [sp, #-60]; extend.u8  r3, r3	// 0914: 5c 20 8d b1 ba f8
	mova r11, #0x0; st  r15, [sp, #-64]; and  r4, r2, r16	// 091a: fa 04 89 00 80 f5 c1 07 0b 00
	add  r5, r3, r5	// 0924: 98 50 ca 10
	geu  r5, r5, r6	// 0928: 98 6b 4a 11
	jz  r5, #0xad0	// 092c: 84 01 00 68 05 28
	nop	// 0932: 00 00
	nop	// 0934: 00 00
	nop	// 0936: 00 00
	nop	// 0938: 00 00
	nop	// 093a: 00 00
	mova r1, #0x0	// 093c: 18 08 00 00
	nopa; nopb; nops; sub  r0, r0, r3; nopm; nopv	// 0940: e1 00 00 78 a5 01 8c 01 00 5b 01 20 00 f0 2c 00
	or  r5, r17, r19	// 0950: 98 35 4b 14
	or  r4, r4, r19	// 0954: 98 35 09 11
	movxm r2, #0x7504f333	// 0958: 44 66 26 f1 04 75
	mova r3, #0x8; jl #0xde0	// 095e: ba 40 00 00 bc 01 00 00 03 01
	lshl  r9, r4, r3	// 0968: 98 3d 12 11
	mova r0, #0x7f; st  r17, [sp, #-20]; add  r15, r1, r0	// 096c: fa 00 5e 00 80 35 ee 07 e0 0f
	st  r5, [sp, #-28]; add  r12, r15, r0	// 0976: 5c 01 b0 b7 96 fc
	mova r3, #0x0; st  r4, [sp, #-24]; sub  r10, r2, r9	// 097c: fa 91 94 00 80 95 e8 07 03 00
	mova r5, #0x0; or  r4, r9, r9; mov r2, r10	// 0986: ba 78 90 4a ac 44 12 00 05 00
	nopa; nopb; jl #0xde0	// 0990: b6 40 00 00 bc 01 00 20 00 f0 2c 00
	nop	// 099c: 00 00
	nop	// 099e: 00 00
	nop	// 09a0: 00 00
	sub  r2, r11, r1	// 09a2: 98 11 c4 12
	mova r5, #0x0; movx r3, #0x0; mov r4, r10	// 09a6: ba 78 90 8a 08 30 00 00 05 00
	nopa; nopb; jl #0xde0; nops	// 09b0: 7e 60 2b 00 08 00 80 37 00 20 00 f0 2c 00
	mova r11, #-0x1f	// 09be: 18 58 e1 07
	mova r13, #0x1; lshl  r0, r0, r11	// 09c2: 2c 7b 01 00 2d 00
	lshl  r1, r1, r13	// 09c8: 98 dd 42 10
	mova r3, #0x0; or  r10, r0, r1; mov r14, #0x0	// 09cc: ba 58 00 c8 ad a0 00 00 03 00
	mova r5, #0x0; or  r4, r9, r9; mov r2, r10	// 09d6: ba 78 90 4a ac 44 12 00 05 00
	nopa; nopb; jl #0xde0	// 09e0: b6 40 00 00 bc 01 00 20 00 f0 2c 00
	nop	// 09ec: 00 00
	nop	// 09ee: 00 00
	nop	// 09f0: 00 00
	sub  r4, r14, r1	// 09f2: 98 11 88 13
	mova r5, #0x0; movx r3, #0x0; mov r2, r10	// 09f6: ba 78 90 4a 08 30 00 00 05 00
	jl #0xde0	// 0a00: 04 01 00 f0 06 00
	nop	// 0a06: 00 00
	lshl  r0, r0, r11	// 0a08: 98 bd 00 10
	lshl  r1, r1, r13	// 0a0c: 98 dd 42 10
	mova r3, #0x0; or  r10, r0, r1	// 0a10: 2c 2b 28 00 03 00
	mova r5, #0x0; or  r4, r9, r9; mov r2, r10	// 0a16: ba 78 90 4a ac 44 12 00 05 00
	nopa; jl #0xde0	// 0a20: ba 40 00 00 bc 01 00 f0 2c 00
	nop	// 0a2a: 00 00
	nop	// 0a2c: 00 00
	nop	// 0a2e: 00 00
	mova r3, #0x0; sub  r4, r14, r1	// 0a30: 2c 23 10 07 03 00
	mova r10, #0x1; movx r5, #0x0; mov r2, r10	// 0a36: ba 78 90 4a 08 50 00 00 2a 00
	lda  r14, [sp, #-28]; nopxm	// 0a40: ba 00 00 00 00 00 00 20 ba fc
	nop	// 0a4a: 00 00
	nop	// 0a4c: 00 00
	jl #0xde0	// 0a4e: 04 01 00 f0 06 00
	lshl  r0, r0, r11	// 0a54: 98 bd 00 10
	lshl  r1, r1, r13	// 0a58: 98 dd 42 10
	or  r0, r0, r1	// 0a5c: 98 15 00 10
	mova r3, #0x0; lshl  r9, r14, r10	// 0a60: 2c 5b 25 07 03 00
	mova r5, #0x0; add r2, r0, #-0xc; mov r4, r9	// 0a66: ba 78 50 8a 98 2e 00 00 05 00
	mova r0, #0x7e; nopb; nops; movxm r2, #0x800000; nopv	// 0a70: e1 00 00 10 00 48 00 20 00 5b 01 20 00 00 c0 0f
	nopa; nopb; add  r0, r15, r0	// 0a80: 92 00 c0 23 00 f0 2c 00
	ltu  r27, r1, r2	// 0a88: 98 2c 76 10
	movxm r2, #0x1000000	// 0a8c: 44 00 20 01 00 01
	sel.nez  r0, r0, r12, r27	// 0a92: 18 ca 00 10
	geu  r27, r1, r2; mov r3, r27	// 0a96: e4 41 bb 71 c5 0e
	add r0, r0, #-0x1	// 0a9c: 18 ff 01 10
	mova r2, #0xfe; sel.nez  r0, r12, r0, r27	// 0aa0: 2c 14 00 06 c2 1f
	ge  r2, r2, r0	// 0aa6: 98 09 84 10
	jnz  r2, #0xb10	// 0aaa: 84 01 40 88 05 10
	nop	// 0ab0: 00 00
	nop	// 0ab2: 00 00
	nop	// 0ab4: 00 00
	nop	// 0ab6: 00 00
	nop	// 0ab8: 00 00
	j #0xc40	// 0aba: 84 00 00 20 06 00
	nop	// 0ac0: 00 00
	nop	// 0ac2: 00 00
	nop	// 0ac4: 00 00
	movxm r0, #0x7f800000	// 0ac6: 44 00 20 00 80 7f
	or  r8, r8, r0	// 0acc: 98 05 10 12
	nopa; nopb; nops; movxm r7, #0x7fffffff; nopv	// 0ad0: e1 00 00 90 ff ef fc ff 1f 5b 01 20 00 f0 2c 00
	nopa; and  r5, r1, r7	// 0ae0: 2c e9 94 f0 2c 00
	geu  r16, r18, r5	// 0ae6: 98 5b a0 14
	jnz  r16, #0xb80	// 0aea: 84 01 40 c0 05 80
	nop	// 0af0: 00 00
	nop	// 0af2: 00 00
	nop	// 0af4: 00 00
	nop	// 0af6: 00 00
	movxm r6, #0x400000	// 0af8: 44 00 20 03 40 00
	j #0xc40	// 0afe: 84 00 00 20 06 00
	nop	// 0b04: 00 00
	nop	// 0b06: 00 00
	nop	// 0b08: 00 00
	nop	// 0b0a: 00 00
	or  r8, r1, r6	// 0b0c: 98 65 50 10
	mova r3, #-0x1; nopb; nops; lshl  r2, r1, r3; nopm; nopv	// 0b10: e1 00 00 78 a5 01 ec 21 02 5b 01 20 00 00 e3 ff
	mova r1, #0x0; lshl  r3, r1, r3	// 0b20: 2c 7b 8c 00 01 00
	ge  r4, r1, r0	// 0b26: 98 09 48 10
	jnz  r4, #0xbe0	// 0b2a: 84 01 40 f0 05 20
	nop	// 0b30: 00 00
	nop	// 0b32: 00 00
	nop	// 0b34: 00 00
	nop	// 0b36: 00 00
	sel.nez  r1, r3, r2, r27	// 0b38: 18 2a c2 10
	lda  r7, [sp, #-20]	// 0b3c: 18 f1 ec 07
	lda  r16, [sp, #-24]	// 0b40: 18 11 ea 07
	nop	// 0b44: 00 00
	nop	// 0b46: 00 00
	nop	// 0b48: 00 00
	mova r4, #0x17	// 0b4a: 18 20 17 00
	lshl  r0, r0, r4	// 0b4e: 98 4d 00 10
	lshl  r5, r7, r4	// 0b52: 98 4d ca 11
	mova r6, #0x18; msc r5, r5, r3, r16	// 0b56: 2c 1c 96 01 06 03
	lshl  r3, r7, r6	// 0b5c: 98 6d c6 11
	msc r3, r3, r2, r16	// 0b60: 18 0e 87 10
	j #0xc20	// 0b64: 84 00 00 10 06 00
	sel.nez  r2, r5, r3, r27	// 0b6a: 18 3a 44 11
	movxm r3, #0x7fffff	// 0b6e: 44 fe bf f1 7f 00
	and  r1, r1, r3	// 0b74: 98 34 42 10
	or  r0, r0, r1	// 0b78: 98 15 00 10
	lshl  r1, r2, r10	// 0b7c: 98 ad 82 10
	nopa; and  r27, r2, r7; nopm	// 0b80: ba 78 a5 01 a4 b3 05 f0 2c 00
	geu  r1, r18, r27	// 0b8a: 98 bb 83 14
	jnz  r1, #0xbb0	// 0b8e: 84 01 40 d8 05 08
	nop	// 0b94: 00 00
	nop	// 0b96: 00 00
	nop	// 0b98: 00 00
	nop	// 0b9a: 00 00
	nop	// 0b9c: 00 00
	j #0xc40	// 0b9e: 84 00 00 20 06 00
	nop	// 0ba4: 00 00
	nop	// 0ba6: 00 00
	nop	// 0ba8: 00 00
	nop	// 0baa: 00 00
	or  r8, r2, r6	// 0bac: 98 65 90 10
	nopa; ne  r2, r5, r18	// 0bb0: 2c 51 8a f2 2c 00
	jnz  r2, #0xc80	// 0bb6: 84 01 40 40 06 10
	nop	// 0bbc: 00 00
	nop	// 0bbe: 00 00
	nop	// 0bc0: 00 00
	nop	// 0bc2: 00 00
	movxm r1, #0x7fc00000	// 0bc4: 44 00 a0 00 c0 7f
	j #0xc40	// 0bca: 84 00 00 20 06 00
	nop	// 0bd0: 00 00
	nop	// 0bd2: 00 00
	eq  r27, r27, r18	// 0bd4: 98 27 f7 16
	or  r0, r8, r18	// 0bd8: 98 25 01 12
	sel.nez  r8, r1, r0, r27	// 0bdc: 18 0a 50 10
	mova r2, #-0x17	// 0be0: 18 10 e9 07
	ge  r2, r0, r2	// 0be4: 98 29 04 10
	jz  r2, #0xc40	// 0be8: 84 01 00 20 06 10
	nop	// 0bee: 00 00
	nop	// 0bf0: 00 00
	nop	// 0bf2: 00 00
	nop	// 0bf4: 00 00
	nop	// 0bf6: 00 00
	lda  r16, [sp, #-24]	// 0bf8: 18 11 ea 07
	add r3, r0, #0x17	// 0bfc: 18 5f 06 10
	sub  r0, r10, r0	// 0c00: 98 01 80 12
	mova r4, #0x0; sel.nez  r2, r14, r9, r27	// 0c04: 2c 34 09 07 04 00
	sub  r0, r4, r0	// 0c0a: 98 01 00 11
	lshl  r0, r1, r0	// 0c0e: 98 0d 40 10
	lshl  r1, r2, r3	// 0c12: 98 3d 82 10
	lshl  r2, r16, r10	// 0c16: 98 ad 04 14
	msc r1, r1, r2, r0	// 0c1a: 18 0e 82 10
	nop	// 0c1e: 00 00
	nopa; nopb; nops; and  r2, r0, r10; nopm; nopv	// 0c20: e1 00 00 78 a5 01 24 25 00 5b 01 20 00 f0 2c 00
	add  r1, r2, r1	// 0c30: 98 10 82 10
	ltu  r1, r16, r1	// 0c34: 98 1c 02 14
	add  r0, r0, r1	// 0c38: 98 10 00 10
	or  r8, r0, r8	// 0c3c: 98 85 10 10
	lda  r15, [sp, #-64]; nopb; nopxm	// 0c40: b6 00 00 00 00 00 00 20 00 20 3e f8
	lda  r14, [sp, #-60]	// 0c4c: 18 d1 c5 07
	lda  lr, [sp, #-32]	// 0c50: 18 39 e0 07
	lda  r13, [sp, #-56]	// 0c54: 18 b1 c9 07
	lda  r12, [sp, #-52]	// 0c58: 18 91 cd 07
	lda  r11, [sp, #-48]	// 0c5c: 18 71 d1 07
	lda  r10, [sp, #-44]	// 0c60: 18 51 d5 07
	lda  r9, [sp, #-40]	// 0c64: 18 31 d9 07
	lda  r8, [sp, #-36]	// 0c68: 18 11 dd 07
	ret lr	// 0c6c: 18 00 28 10
	nop	// 0c70: 00 00
	nop	// 0c72: 00 00
	nop	// 0c74: 00 00
	paddxm  [sp], #-0x40	// 0c76: c4 01 00 00 f8 ff
	mov r0, r8	// 0c7c: f8 20 14 18
	nopa; nopb; ne  r2, r27, r18	// 0c80: 92 28 c5 26 00 f0 2c 00
	jz  r2, #0xc40	// 0c88: 84 01 00 20 06 10
	nop	// 0c8e: 00 00
	nop	// 0c90: 00 00
	nop	// 0c92: 00 00
	nop	// 0c94: 00 00
	nop	// 0c96: 00 00
	jz  r5, #0xd00	// 0c98: 84 01 00 80 06 28
	nop	// 0c9e: 00 00
	nop	// 0ca0: 00 00
	nop	// 0ca2: 00 00
	nop	// 0ca4: 00 00
	nop	// 0ca6: 00 00
	jz  r27, #0xd20	// 0ca8: 84 01 00 90 06 d8
	nop	// 0cae: 00 00
	nop	// 0cb0: 00 00
	nop	// 0cb2: 00 00
	nop	// 0cb4: 00 00
	nop	// 0cb6: 00 00
	clz  r1, r17	// 0cb8: 18 30 42 14
	ltu  r5, r5, r19	// 0cbc: 98 3c 4b 11
	mova r2, #0x9; add r6, r1, #-0x8	// 0cc0: 2c c6 9b 00 22 01
	sub  r1, r2, r1; mov r7, r27	// 0cc6: e4 41 bb 33 42 10
	clz  r5, r4; mov r27, r5	// 0ccc: e4 41 a5 0d 46 21
	sel.nez  r2, r6, r11, r27	// 0cd2: 18 ba 84 11
	sel.nez  r1, r1, r11, r27	// 0cd6: 18 ba 42 10
	geu  r27, r7, r19	// 0cda: 98 3b f7 11
	add r6, r5, #-0x8	// 0cde: 18 e3 4d 11
	add  r5, r5, r1	// 0ce2: 98 10 4a 11
	j #0x940	// 0ce6: 84 00 00 a0 04 00
	lshl  r6, r4, r6	// 0cec: 98 6d 0c 11
	lshl  r17, r17, r2	// 0cf0: 98 2d 62 14
	add r5, r5, #-0x9	// 0cf4: 18 df 4b 11
	sel.nez  r4, r4, r6, r27	// 0cf8: 18 6a 08 11
	sel.nez  r1, r1, r5, r27	// 0cfc: 18 5a 42 10
	nopa; nopb; nops; j #0xc40; nopv	// 0d00: e1 00 00 20 00 00 88 01 00 5b 01 20 00 f0 2c 00
	nopa; nopx	// 0d10: 2c 00 00 f0 2c 00
	nop	// 0d16: 00 00
	nop	// 0d18: 00 00
	nop	// 0d1a: 00 00
	sel.eqz  r8, r1, r8, r27	// 0d1c: 18 82 50 10
	nopa; nopb; nops; j #0xc40; nopv	// 0d20: e1 00 00 20 00 00 88 01 00 5b 01 20 00 f0 2c 00
	nopa; nopx	// 0d30: 2c 00 00 f0 2c 00
	nop	// 0d36: 00 00
	nop	// 0d38: 00 00
	nop	// 0d3a: 00 00
	or  r8, r8, r18	// 0d3c: 98 25 11 12
	jz  r1, #0xdd0	// 0d40: 84 01 00 e8 06 08
	nop	// 0d46: 00 00
	nop	// 0d48: 00 00
	nop	// 0d4a: 00 00
	nop	// 0d4c: 00 00
	mova r0, #0x0	// 0d4e: 18 00 00 00
	abs  r4, r1	// 0d52: 18 10 49 10
	movxm r2, #-0x80000000	// 0d56: 44 00 20 01 00 80
	movxm r3, #0x800000	// 0d5c: 44 00 a0 01 80 00
	clz  r6, r4	// 0d62: 18 30 0c 11
	mova r5, #0x8; and  r1, r1, r2	// 0d66: 2c 49 84 00 05 01
	sub  r5, r5, r6	// 0d6c: 98 61 4a 11
	add r7, r6, #0x18	// 0d70: 18 63 8e 11
	sub  r5, r0, r5	// 0d74: 98 51 0a 10
	lshl  r7, r4, r7	// 0d78: 98 7d 0e 11
	lshl  r5, r4, r5	// 0d7c: 98 5d 0a 11
	ltu  r16, r2, r7	// 0d80: 98 7c a0 10
	eq  r27, r7, r2	// 0d84: 98 27 f6 11
	movxm r7, #0x1000000	// 0d88: 44 00 a0 03 00 01
	xor  r5, r5, r3	// 0d8e: 98 36 4a 11
	mova r17, #0x1; add  r5, r5, r16	// 0d92: 2c 01 96 02 31 00
	and  r16, r5, r17	// 0d98: 98 14 61 11
	sel.nez  r0, r16, r0, r27	// 0d9c: 18 0a 00 14
	geu  r27, r4, r7	// 0da0: 98 7b 36 11
	add  r0, r0, r5	// 0da4: 98 50 00 10
	add r5, r6, #-0x8	// 0da8: 18 e3 8b 11
	lshl  r5, r4, r5	// 0dac: 98 5d 0a 11
	mova r4, #0x17; xor  r3, r5, r3	// 0db0: 2c 6d 8c 02 e4 02
	lshl  r2, r6, r4	// 0db6: 98 4d 84 11
	sel.nez  r0, r0, r3, r27	// 0dba: 18 3a 00 10
	movxm r3, #0x4f000000	// 0dbe: 44 00 a0 01 00 4f
	sub  r0, r0, r2	// 0dc4: 98 21 00 10
	add  r0, r0, r3	// 0dc8: 98 30 00 10
	or  r0, r0, r1	// 0dcc: 98 15 00 10
	nopa; ret lr	// 0dd0: 2c 00 50 f0 2c 00
	nop	// 0dd6: 00 00
	nop	// 0dd8: 00 00
	nop	// 0dda: 00 00
	nop	// 0ddc: 00 00
	nop	// 0dde: 00 00
	nopa; nopb; nops; extend.u16  r0, r2; nopm; nopv	// 0de0: e1 00 00 78 a5 01 80 05 04 5b 01 20 00 f0 2c 00
	extend.u16  r1, r4	// 0df0: 18 b0 02 11
	mova r7, #-0x10; mul r3, r3, r4	// 0df4: 2c 9f 8c 01 07 fe
	lshl  r17, r2, r7	// 0dfa: 98 7d a2 10
	lshl  r18, r4, r7	// 0dfe: 98 7d 24 11
	mul r6, r1, r0	// 0e02: 98 0f 4c 10
	mac r3, r3, r5, r2	// 0e06: 18 26 46 11
	lshl  r16, r6, r7	// 0e0a: 98 7d a0 11
	mac r16, r16, r1, r17	// 0e0e: 18 16 61 10
	mac r3, r3, r18, r17	// 0e12: 18 16 87 14
	extend.u16  r1, r16	// 0e16: 18 b0 02 14
	mac r1, r1, r18, r0	// 0e1a: 18 06 82 14
	extend.u16  r0, r6	// 0e1e: 18 b0 80 11
	lshl  r16, r16, r7	// 0e22: 98 7d 20 14
	ret lr	// 0e26: 18 00 28 10
	mova r6, #0x10; add  r2, r3, r16	// 0e2a: 2c 01 8a 01 06 02
	lshl  r6, r1, r6	// 0e30: 98 6d 4c 10
	lshl  r1, r1, r7	// 0e34: 98 7d 42 10
	or  r0, r6, r0	// 0e38: 98 05 80 11
	add  r1, r2, r1	// 0e3c: 98 10 82 10
	nopa; nopb; movxm r7, #-0x80000000; nops	// 0e40: 7e 60 2b 00 02 00 1d 00 00 24 00 f0 2c 00
	movxm r16, #0x7f800000	// 0e4e: 44 00 20 08 80 7f
	movxm r17, #0x800000	// 0e54: 44 00 a0 08 80 00
	mova r0, #-0x17; paddxm  [sp], #0x40	// 0e5a: ba 70 00 00 00 02 00 00 20 fd
	lshl  r3, r1, r0	// 0e64: 98 0d 46 10
	lshl  r0, r2, r0	// 0e68: 98 0d 80 10
	st  r10, [sp, #-44]; movxm r10, #0x7fffff	// 0e6c: 3a 91 ff 4f fd 1f 00 b0 aa fa
	mova r4, #-0xff; st  r13, [sp, #-56]; extend.u8  r13, r3	// 0e76: 7a 90 da 00 80 b5 c9 07 24 e0
	mova r5, #-0xfe; add  r3, r13, r4	// 0e80: 2c 81 8c 06 45 e0
	st  r15, [sp, #-64]; ltu  r6, r3, r5	// 0e86: 5c b9 98 b1 3e f8
	st  lr, [sp, #-32]; jnz  r6, #0xf50	// 0e8c: 3a 61 00 10 ea 01 0c b0 07 fc
	st  r14, [sp, #-60]; extend.u8  r14, r0	// 0e96: 5c 20 39 b0 ba f8
	st  r9, [sp, #-40]; xor  r0, r2, r1	// 0e9c: 5c 2d 00 b1 26 fb
	st  r8, [sp, #-36]; and  r8, r0, r7	// 0ea2: 5c e9 20 b0 a2 fb
	st  r11, [sp, #-48]; and  r0, r1, r10	// 0ea8: 5c 49 81 b0 2e fa
	mova r15, #0x0; st  r12, [sp, #-52]; and  r3, r2, r10	// 0eae: fa a4 86 00 80 95 cd 07 0f 00
	add  r4, r14, r4	// 0eb8: 98 40 88 13
	geu  r4, r4, r5	// 0ebc: 98 5b 08 11
	jz  r4, #0xf50	// 0ec0: 84 01 00 a8 07 20
	nop	// 0ec6: 00 00
	nop	// 0ec8: 00 00
	nop	// 0eca: 00 00
	nop	// 0ecc: 00 00
	nop	// 0ece: 00 00
	nopa; nopb; jl #0xde0	// 0ed0: b6 40 00 00 bc 01 00 20 00 f0 2c 00
	nop	// 0edc: 00 00
	or  r4, r0, r17	// 0ede: 98 15 09 10
	mova r1, #0x8; movxm r12, #0x800000	// 0ee2: ba 10 00 88 01 20 00 00 01 01
	mova r9, #-0x7f; lshl  r0, r3, r1; mov r5, #0x0	// 0eec: ba 58 00 a8 ec 00 06 00 29 f0
	mova r3, #0x0; or  r2, r0, r7; mov r11, #0xfe	// 0ef6: ba 58 fe 68 ad 23 00 00 03 00
	mova r2, #-0x17; nopb; nops; and  r27, r1, r12; nopm; nopv	// 0f00: e1 00 00 78 a5 01 24 b6 03 5b 01 20 00 00 22 fd
	nopa; lshl  r5, r27, r2	// 0f10: 2c 5b 94 fd 2c 00
	add  r2, r13, r14	// 0f16: 98 e0 44 13
	add  r2, r2, r15	// 0f1a: 98 f0 84 10
	add  r2, r2, r5	// 0f1e: 98 50 84 10
	add  r4, r2, r9	// 0f22: 98 90 88 10
	ge  r3, r11, r4	// 0f26: 98 49 c6 12
	jnz  r3, #0xf90	// 0f2a: 84 01 40 c8 07 18
	nop	// 0f30: 00 00
	nop	// 0f32: 00 00
	nop	// 0f34: 00 00
	nop	// 0f36: 00 00
	nop	// 0f38: 00 00
	j #0x10b0	// 0f3a: 84 00 00 58 08 00
	nop	// 0f40: 00 00
	nop	// 0f42: 00 00
	nop	// 0f44: 00 00
	movxm r0, #0x7f800000	// 0f46: 44 00 20 00 80 7f
	or  r8, r8, r0	// 0f4c: 98 05 10 12
	nopa; nopb; nops; movxm r5, #0x7fffffff; nopv	// 0f50: e1 00 00 90 ff af fc ff 1f 5b 01 20 00 f0 2c 00
	nopa; and  r27, r1, r5	// 0f60: 2c a9 ec f0 2c 00
	geu  r6, r16, r27	// 0f66: 98 bb 0d 14
	jnz  r6, #0xfe0	// 0f6a: 84 01 40 f0 07 30
	nop	// 0f70: 00 00
	nop	// 0f72: 00 00
	nop	// 0f74: 00 00
	nop	// 0f76: 00 00
	movxm r4, #0x400000	// 0f78: 44 00 20 02 40 00
	j #0x10b0	// 0f7e: 84 00 00 58 08 00
	nop	// 0f84: 00 00
	nop	// 0f86: 00 00
	nop	// 0f88: 00 00
	nop	// 0f8a: 00 00
	or  r8, r1, r4	// 0f8c: 98 45 50 10
	mova r3, #0x1; nopx	// 0f90: 2c 00 00 00 23 00
	mova r6, #-0x1f; lshl  r3, r1, r3	// 0f96: 2c 7b 8c 00 26 fc
	lshl  r6, r0, r6	// 0f9c: 98 6d 0c 10
	or  r3, r3, r6	// 0fa0: 98 65 c6 10
	mova r1, #0x1; sel.eqz  r3, r3, r1, r27	// 0fa4: 2c 24 8c 01 21 00
	ge  r6, r4, r1	// 0faa: 98 19 0c 11
	jz  r6, #0x1040	// 0fae: 84 01 00 20 08 30
	nop	// 0fb4: 00 00
	nop	// 0fb6: 00 00
	nop	// 0fb8: 00 00
	xor  r5, r5, r1	// 0fba: 98 16 4a 11
	lshl  r0, r0, r5	// 0fbe: 98 5d 00 10
	j #0x1090	// 0fc2: 84 00 00 48 08 00
	nop	// 0fc8: 00 00
	and  r3, r3, r10	// 0fca: 98 a4 c6 10
	mova r2, #0x17; movxm r7, #-0x80000000	// 0fce: ba 10 00 e8 00 00 20 00 e2 02
	lshl  r2, r4, r2	// 0fd8: 98 2d 04 11
	or  r2, r3, r2	// 0fdc: 98 25 c4 10
	nopa; nopb; and  r1, r2, r5	// 0fe0: 92 54 82 20 00 f0 2c 00
	geu  r1, r16, r1; mov r5, r1	// 0fe8: e4 41 a1 72 43 80
	jnz  r1, #0x1010	// 0fee: 84 01 40 08 08 08
	nop	// 0ff4: 00 00
	nop	// 0ff6: 00 00
	nop	// 0ff8: 00 00
	nop	// 0ffa: 00 00
	nop	// 0ffc: 00 00
	j #0x10b0	// 0ffe: 84 00 00 58 08 00
	nop	// 1004: 00 00
	nop	// 1006: 00 00
	nop	// 1008: 00 00
	nop	// 100a: 00 00
	or  r8, r2, r4	// 100c: 98 45 90 10
	nopa; ne  r2, r27, r16	// 1010: 2c 11 8a fd 2c 00
	jnz  r2, #0x10f0	// 1016: 84 01 40 78 08 10
	nop	// 101c: 00 00
	nop	// 101e: 00 00
	nop	// 1020: 00 00
	nop	// 1022: 00 00
	movxm r1, #0x7fc00000	// 1024: 44 00 a0 00 c0 7f
	j #0x10b0	// 102a: 84 00 00 58 08 00
	nop	// 1030: 00 00
	nop	// 1032: 00 00
	nop	// 1034: 00 00
	or  r0, r8, r16; mov r27, r5	// 1036: e4 41 a5 bd 20 40
	sel.eqz  r8, r1, r0, r27	// 103c: 18 02 50 10
	mova r5, #0x20; nopb; sub  r4, r1, r4; nopm; nops	// 1040: 7e 60 2b 00 af 34 80 41 48 20 00 00 05 04
	geu  r5, r4, r5	// 104e: 98 5b 0a 11
	jnz  r5, #0x10b0	// 1052: 84 01 40 58 08 28
	nop	// 1058: 00 00
	nop	// 105a: 00 00
	nop	// 105c: 00 00
	nop	// 105e: 00 00
	movxm r7, #-0x80000000	// 1060: 44 00 a0 03 00 80
	mova r5, #-0x60	// 1066: 18 28 a0 07
	mova r6, #0x0; add  r2, r2, r5	// 106a: 2c a1 08 01 06 00
	sub  r4, r6, r4	// 1070: 98 41 88 11
	lshl  r5, r0, r2	// 1074: 98 2d 0a 10
	lshl  r2, r3, r2	// 1078: 98 2d c4 10
	lshl  r0, r0, r4	// 107c: 98 4d 00 10
	nez  r5, r5	// 1080: 18 f0 4a 11
	add  r0, r2, r0	// 1084: 98 00 80 10
	lshl  r2, r3, r4	// 1088: 98 4d c4 10
	or  r0, r0, r5	// 108c: 98 55 00 10
	or  r3, r2, r8	// 1090: 98 85 86 10
	and  r1, r2, r1	// 1094: 98 14 82 10
	ne  r27, r0, r7	// 1098: 98 78 36 10
	add  r1, r3, r1	// 109c: 98 10 c2 10
	add r2, r3, #0x1	// 10a0: 18 07 c4 10
	sel.nez  r1, r3, r1, r27	// 10a4: 18 1a c2 10
	geu  r27, r7, r0	// 10a8: 98 0b f6 11
	sel.nez  r8, r1, r2, r27	// 10ac: 18 2a 50 10
	lda  r15, [sp, #-64]; nopb; nopxm	// 10b0: b6 00 00 00 00 00 00 20 00 20 3e f8
	lda  r14, [sp, #-60]	// 10bc: 18 d1 c5 07
	lda  lr, [sp, #-32]	// 10c0: 18 39 e0 07
	lda  r13, [sp, #-56]	// 10c4: 18 b1 c9 07
	lda  r12, [sp, #-52]	// 10c8: 18 91 cd 07
	lda  r11, [sp, #-48]	// 10cc: 18 71 d1 07
	lda  r10, [sp, #-44]	// 10d0: 18 51 d5 07
	lda  r9, [sp, #-40]	// 10d4: 18 31 d9 07
	lda  r8, [sp, #-36]	// 10d8: 18 11 dd 07
	ret lr	// 10dc: 18 00 28 10
	nop	// 10e0: 00 00
	nop	// 10e2: 00 00
	nop	// 10e4: 00 00
	paddxm  [sp], #-0x40	// 10e6: c4 01 00 00 f8 ff
	mov r0, r8	// 10ec: f8 20 14 18
	nopa; nopb; ne  r2, r5, r16; nopm	// 10f0: b6 78 a5 01 44 28 0a 20 00 f0 2c 00
	jnz  r2, #0x1120	// 10fc: 84 01 40 90 08 10
	nop	// 1102: 00 00
	nop	// 1104: 00 00
	nop	// 1106: 00 00
	nop	// 1108: 00 00
	nop	// 110a: 00 00
	j #0x10b0	// 110c: 84 00 00 58 08 00
	nop	// 1112: 00 00
	nop	// 1114: 00 00
	nop	// 1116: 00 00
	or  r0, r8, r16	// 1118: 98 05 01 12
	sel.eqz  r8, r1, r0, r27	// 111c: 18 02 50 10
	nopa; nopb; nops; jz  r27, #0x10b0; nopv	// 1120: e1 00 00 60 00 00 16 02 36 5b 01 20 00 f0 2c 00
	nopx	// 1130: 18 00 00 10
	nop	// 1134: 00 00
	nop	// 1136: 00 00
	nop	// 1138: 00 00
	nop	// 113a: 00 00
	jz  r5, #0x10b0	// 113c: 84 01 00 58 08 28
	nop	// 1142: 00 00
	nop	// 1144: 00 00
	nop	// 1146: 00 00
	nop	// 1148: 00 00
	nop	// 114a: 00 00
	ltu  r27, r27, r17	// 114c: 98 1c f7 16
	clz  r1, r0	// 1150: 18 30 02 10
	mova r2, #0x9; add r4, r1, #-0x8	// 1154: 2c c6 93 00 22 01
	sub  r1, r2, r1	// 115a: 98 11 82 10
	sel.nez  r2, r4, r15, r27	// 115e: 18 fa 04 11
	sel.nez  r1, r1, r15, r27	// 1162: 18 fa 42 10
	geu  r27, r5, r17	// 1166: 98 1b 77 11
	clz  r4, r3	// 116a: 18 30 c8 10
	add r5, r4, #-0x8	// 116e: 18 e3 0b 11
	sub  r4, r1, r4	// 1172: 98 41 48 10
	j #0xed0	// 1176: 84 00 00 68 07 00
	lshl  r0, r0, r2	// 117c: 98 2d 00 10
	lshl  r5, r3, r5	// 1180: 98 5d ca 10
	add r4, r4, #0x9	// 1184: 18 27 08 11
	sel.nez  r3, r3, r5, r27	// 1188: 18 5a c6 10
	sel.nez  r15, r1, r4, r27	// 118c: 18 4a 5e 10
	nopa; nopb; nops; jl #0x20; nopv	// 1190: e1 00 00 40 00 00 04 00 00 5b 01 20 00 f0 2c 00
	nopa; paddxm  [sp], #0x40	// 11a0: ba 70 00 00 00 02 00 f0 2c 00
	st  p7, [sp, #-64]	// 11aa: 98 9d c3 0f
	st  lr, [sp, #-60]; mov p7, sp	// 11ae: 02 70 f0 b2 03 b0 87 f8
	padda  [p7], #-0x40	// 11b6: 98 67 fc 07
	mova p0, #0x0; movx r1, #0x0	// 11ba: 2c 02 04 40 03 00
	nopa; nopb; nops; done; nopm; nopv	// 11c0: e1 00 00 78 a5 01 00 40 00 5b 01 20 00 f0 2c 00
	nopx	// 11d0: 18 00 00 10
	nop	// 11d4: 00 00
	nop	// 11d6: 00 00
	nop	// 11d8: 00 00
	nop	// 11da: 00 00
	lda  lr, [sp, #-60]	// 11dc: 18 39 c4 07
	nop	// 11e0: 00 00
	nop	// 11e2: 00 00
	nop	// 11e4: 00 00
	nop	// 11e6: 00 00
	nop	// 11e8: 00 00
	lda  p7, [sp, #-64]	// 11ea: 18 99 c3 07
	ret lr	// 11ee: 18 00 28 10
	nop	// 11f2: 00 00
	nop	// 11f4: 00 00
	nop	// 11f6: 00 00
	paddxm  [sp], #-0x40	// 11f8: c4 01 00 00 f8 ff
	nop	// 11fe: 00 00
