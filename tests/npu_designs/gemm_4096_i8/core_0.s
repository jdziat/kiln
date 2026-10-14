// Core program from aie_4096x4096x4096_64x64x64_8c.mlir.prj, listed by amdoss-aie2p-objdump.
// amdoss-aie2p-as reassembles it to the vendor bytes.
.return_align 0
	jl #0x8a0	// 0000: 04 01 00 50 04 00
	movxm sp, #0x70000	// 0006: 44 00 e0 09 07 00
	nop	// 000c: 00 00
	nop	// 000e: 00 00
	nop	// 0010: 00 00
	nop	// 0012: 00 00
	nopa; nopb; nopm; nopv	// 0014: 26 1c 00 00 e2 4a 03 20 00 f0 2c 00
	nopa; nopb; nops; paddxm  [sp], #0x40; nopv	// 0020: e1 00 00 70 00 00 00 02 00 5b 01 20 00 f0 2c 00
	st  r8, [sp, #-36]	// 0030: 98 15 dd 0f
	st  r9, [sp, #-40]	// 0034: 98 35 d9 0f
	st  lr, [sp, #-32]	// 0038: 98 3d e0 0f
	st  r10, [sp, #-44]	// 003c: 98 55 d5 0f
	st  r11, [sp, #-48]	// 0040: 98 75 d1 0f
	st  r12, [sp, #-52]	// 0044: 98 95 cd 0f
	st  r13, [sp, #-56]	// 0048: 98 b5 c9 0f
	st  r14, [sp, #-60]	// 004c: 98 d5 c5 0f
	mova r2, #0x0; st  r15, [sp, #-64]	// 0050: 0c eb 83 0f 02 00
	mova r9, #0x1; movx r8, #-0x1; mov r27, #0x0	// 0056: ba 58 00 68 eb 87 3e 00 29 00
	st  r2, [sp, #-20]; nopx	// 0060: 5c 00 00 b0 8a fd
	st  r27, [sp, #-16]	// 0066: 98 75 f3 0f
	mova r27, #0x0; movx r2, #0x0	// 006a: 2c 02 08 00 1b 00
	st  r27, [sp, #-24]	// 0070: 98 75 eb 0f
	st  r2, [sp, #-28]	// 0074: 98 55 e4 0f
	nop	// 0078: 00 00
	jl #0x7f0	// 007a: 04 01 00 f8 03 00
	nop	// 0080: 00 00
	acq #0x34, r8	// 0082: 18 88 82 16
	nop	// 0086: 00 00
	nop	// 0088: 00 00
	movxm p0, #0x70d00	// 008a: 44 00 da 00 07 00
	mova r27, #0x0; movx r15, #0x0	// 0090: 2c 02 3c 00 1b 00
	mova r12, #0x6; movx r13, #0x0; mov r11, #0x3e	// 0096: ba 58 3e 68 09 d0 00 00 cc 00
	nopa; nopb; acq #0x31, r8; nopm; nops	// 00a0: 7e 60 2b 00 af 34 00 88 22 26 00 f0 2c 00
	nop	// 00ae: 00 00
	jl #0x5b0	// 00b0: 04 01 00 d8 02 00
	movxm p0, #0x7ad00	// 00b6: 44 00 da a0 07 00
	acq #0x33, r8	// 00bc: 18 88 62 16
	movxm p1, #0x78d00	// 00c0: 44 00 da 82 07 00
	movxm p2, #0x70d00	// 00c6: 44 00 da 04 07 00
	mov r10, r27	// 00cc: f8 a0 9d 1a
	nopa; nopb; rel #0x30, r9; nopm	// 00d0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 00dc: 00 00
	nop	// 00de: 00 00
	nop	// 00e0: 00 00
	rel #0x32, r9	// 00e2: 18 98 40 16
	nop	// 00e6: 00 00
	nop	// 00e8: 00 00
	nop	// 00ea: 00 00
	acq #0x31, r8	// 00ec: 18 88 22 16
	nop	// 00f0: 00 00
	jl #0x5b0	// 00f2: 04 01 00 d8 02 00
	nop	// 00f8: 00 00
	acq #0x33, r8	// 00fa: 18 88 62 16
	movxm p0, #0x7bd00	// 00fe: 44 00 da b0 07 00
	movxm p1, #0x79d00	// 0104: 44 00 da 92 07 00
	movxm p2, #0x70d00	// 010a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0110: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 011c: 00 00
	nop	// 011e: 00 00
	nop	// 0120: 00 00
	rel #0x32, r9	// 0122: 18 98 40 16
	nop	// 0126: 00 00
	nop	// 0128: 00 00
	nop	// 012a: 00 00
	acq #0x31, r8	// 012c: 18 88 22 16
	nop	// 0130: 00 00
	jl #0x5b0	// 0132: 04 01 00 d8 02 00
	nop	// 0138: 00 00
	acq #0x33, r8	// 013a: 18 88 62 16
	movxm p0, #0x7ad00	// 013e: 44 00 da a0 07 00
	movxm p1, #0x78d00	// 0144: 44 00 da 82 07 00
	movxm p2, #0x70d00	// 014a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0150: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 015c: 00 00
	nop	// 015e: 00 00
	nop	// 0160: 00 00
	rel #0x32, r9	// 0162: 18 98 40 16
	nop	// 0166: 00 00
	nop	// 0168: 00 00
	nop	// 016a: 00 00
	acq #0x31, r8	// 016c: 18 88 22 16
	nop	// 0170: 00 00
	jl #0x5b0	// 0172: 04 01 00 d8 02 00
	nop	// 0178: 00 00
	acq #0x33, r8	// 017a: 18 88 62 16
	movxm p0, #0x7bd00	// 017e: 44 00 da b0 07 00
	movxm p1, #0x79d00	// 0184: 44 00 da 92 07 00
	movxm p2, #0x70d00	// 018a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0190: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 019c: 00 00
	nop	// 019e: 00 00
	nop	// 01a0: 00 00
	rel #0x32, r9	// 01a2: 18 98 40 16
	nop	// 01a6: 00 00
	nop	// 01a8: 00 00
	nop	// 01aa: 00 00
	acq #0x31, r8	// 01ac: 18 88 22 16
	nop	// 01b0: 00 00
	jl #0x5b0	// 01b2: 04 01 00 d8 02 00
	nop	// 01b8: 00 00
	acq #0x33, r8	// 01ba: 18 88 62 16
	movxm p0, #0x7ad00	// 01be: 44 00 da a0 07 00
	movxm p1, #0x78d00	// 01c4: 44 00 da 82 07 00
	movxm p2, #0x70d00	// 01ca: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 01d0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 01dc: 00 00
	nop	// 01de: 00 00
	nop	// 01e0: 00 00
	rel #0x32, r9	// 01e2: 18 98 40 16
	nop	// 01e6: 00 00
	nop	// 01e8: 00 00
	nop	// 01ea: 00 00
	acq #0x31, r8	// 01ec: 18 88 22 16
	nop	// 01f0: 00 00
	jl #0x5b0	// 01f2: 04 01 00 d8 02 00
	nop	// 01f8: 00 00
	acq #0x33, r8	// 01fa: 18 88 62 16
	movxm p0, #0x7bd00	// 01fe: 44 00 da b0 07 00
	movxm p1, #0x79d00	// 0204: 44 00 da 92 07 00
	movxm p2, #0x70d00	// 020a: 44 00 da 04 07 00
	nopa; rel #0x30, r9; nopm	// 0210: ba 78 a5 01 c0 04 30 f0 2c 00
	nop	// 021a: 00 00
	nop	// 021c: 00 00
	nop	// 021e: 00 00
	rel #0x32, r9	// 0220: 18 98 40 16
	nop	// 0224: 00 00
	nop	// 0226: 00 00
	nop	// 0228: 00 00
	acq #0x31, r8	// 022a: 18 88 22 16
	nop	// 022e: 00 00
	jl #0x5b0	// 0230: 04 01 00 d8 02 00
	or  r14, r15, r12	// 0236: 98 c5 dc 13
	acq #0x33, r8	// 023a: 18 88 62 16
	movxm p0, #0x7ad00	// 023e: 44 00 da a0 07 00
	movxm p1, #0x78d00	// 0244: 44 00 da 82 07 00
	movxm p2, #0x70d00	// 024a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0250: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 025c: 00 00
	nop	// 025e: 00 00
	nop	// 0260: 00 00
	rel #0x32, r9	// 0262: 18 98 40 16
	nop	// 0266: 00 00
	nop	// 0268: 00 00
	nop	// 026a: 00 00
	acq #0x31, r8	// 026c: 18 88 22 16
	nop	// 0270: 00 00
	jl #0x5b0	// 0272: 04 01 00 d8 02 00
	nop	// 0278: 00 00
	acq #0x33, r8	// 027a: 18 88 62 16
	movxm p0, #0x7bd00	// 027e: 44 00 da b0 07 00
	movxm p1, #0x79d00	// 0284: 44 00 da 92 07 00
	movxm p2, #0x70d00	// 028a: 44 00 da 04 07 00
	nopa; nopb; nops; rel #0x30, r9; nopm; nopv	// 0290: e1 00 00 78 a5 01 c0 04 30 5b 01 20 00 f0 2c 00
	ltu  r1, r14, r11; mov r27, r10	// 02a0: e4 41 aa 9d 57 70
	sel.eqz  r1, r1, r13, r27	// 02a6: 18 d2 42 10
	jnz  r1, #0xa0	// 02aa: 84 01 40 50 00 08
	nop	// 02b0: 00 00
	rel #0x32, r9	// 02b2: 18 98 40 16
	mova r0, #0x8; add r15, r15, #0x8	// 02b6: 2c 46 bc 07 00 01
	ltu  r0, r15, r0	// 02bc: 98 0c c0 13
	add  r27, r10, r0	// 02c0: 98 00 b6 12
	rel #0x35, r9	// 02c4: 18 98 a0 16
	nop	// 02c8: 00 00
	jl #0x7f0	// 02ca: 04 01 00 f8 03 00
	nop	// 02d0: 00 00
	acq #0x34, r8	// 02d2: 18 88 82 16
	nop	// 02d6: 00 00
	nop	// 02d8: 00 00
	movxm p0, #0x74d00	// 02da: 44 00 da 40 07 00
	mova r27, #0x0; movx r15, #0x0	// 02e0: 2c 02 3c 00 1b 00
	mova r11, #0x3e; movx r12, #0x8; mov r10, #0x6	// 02e6: ba 58 06 48 09 c1 00 00 cb 07
	nopa; nopb; acq #0x31, r8; nopm; nops	// 02f0: 7e 60 2b 00 af 34 00 88 22 26 00 f0 2c 00
	nop	// 02fe: 00 00
	jl #0x5b0	// 0300: 04 01 00 d8 02 00
	movxm p0, #0x7ad00	// 0306: 44 00 da a0 07 00
	acq #0x33, r8	// 030c: 18 88 62 16
	movxm p1, #0x78d00	// 0310: 44 00 da 82 07 00
	movxm p2, #0x74d00	// 0316: 44 00 da 44 07 00
	mov r13, r27	// 031c: f8 a0 5d 1b
	nopa; nopb; rel #0x30, r9; nopm	// 0320: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 032c: 00 00
	nop	// 032e: 00 00
	nop	// 0330: 00 00
	rel #0x32, r9	// 0332: 18 98 40 16
	nop	// 0336: 00 00
	nop	// 0338: 00 00
	nop	// 033a: 00 00
	acq #0x31, r8	// 033c: 18 88 22 16
	nop	// 0340: 00 00
	jl #0x5b0	// 0342: 04 01 00 d8 02 00
	nop	// 0348: 00 00
	acq #0x33, r8	// 034a: 18 88 62 16
	movxm p0, #0x7bd00	// 034e: 44 00 da b0 07 00
	movxm p1, #0x79d00	// 0354: 44 00 da 92 07 00
	movxm p2, #0x74d00	// 035a: 44 00 da 44 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0360: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 036c: 00 00
	nop	// 036e: 00 00
	nop	// 0370: 00 00
	rel #0x32, r9	// 0372: 18 98 40 16
	nop	// 0376: 00 00
	nop	// 0378: 00 00
	nop	// 037a: 00 00
	acq #0x31, r8	// 037c: 18 88 22 16
	nop	// 0380: 00 00
	jl #0x5b0	// 0382: 04 01 00 d8 02 00
	nop	// 0388: 00 00
	acq #0x33, r8	// 038a: 18 88 62 16
	movxm p0, #0x7ad00	// 038e: 44 00 da a0 07 00
	movxm p1, #0x78d00	// 0394: 44 00 da 82 07 00
	movxm p2, #0x74d00	// 039a: 44 00 da 44 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 03a0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 03ac: 00 00
	nop	// 03ae: 00 00
	nop	// 03b0: 00 00
	rel #0x32, r9	// 03b2: 18 98 40 16
	nop	// 03b6: 00 00
	nop	// 03b8: 00 00
	nop	// 03ba: 00 00
	acq #0x31, r8	// 03bc: 18 88 22 16
	nop	// 03c0: 00 00
	jl #0x5b0	// 03c2: 04 01 00 d8 02 00
	nop	// 03c8: 00 00
	acq #0x33, r8	// 03ca: 18 88 62 16
	movxm p0, #0x7bd00	// 03ce: 44 00 da b0 07 00
	movxm p1, #0x79d00	// 03d4: 44 00 da 92 07 00
	movxm p2, #0x74d00	// 03da: 44 00 da 44 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 03e0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 03ec: 00 00
	nop	// 03ee: 00 00
	nop	// 03f0: 00 00
	rel #0x32, r9	// 03f2: 18 98 40 16
	nop	// 03f6: 00 00
	nop	// 03f8: 00 00
	nop	// 03fa: 00 00
	acq #0x31, r8	// 03fc: 18 88 22 16
	nop	// 0400: 00 00
	jl #0x5b0	// 0402: 04 01 00 d8 02 00
	nop	// 0408: 00 00
	acq #0x33, r8	// 040a: 18 88 62 16
	movxm p0, #0x7ad00	// 040e: 44 00 da a0 07 00
	movxm p1, #0x78d00	// 0414: 44 00 da 82 07 00
	movxm p2, #0x74d00	// 041a: 44 00 da 44 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0420: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 042c: 00 00
	nop	// 042e: 00 00
	nop	// 0430: 00 00
	rel #0x32, r9	// 0432: 18 98 40 16
	nop	// 0436: 00 00
	nop	// 0438: 00 00
	nop	// 043a: 00 00
	acq #0x31, r8	// 043c: 18 88 22 16
	nop	// 0440: 00 00
	jl #0x5b0	// 0442: 04 01 00 d8 02 00
	nop	// 0448: 00 00
	acq #0x33, r8	// 044a: 18 88 62 16
	movxm p0, #0x7bd00	// 044e: 44 00 da b0 07 00
	movxm p1, #0x79d00	// 0454: 44 00 da 92 07 00
	movxm p2, #0x74d00	// 045a: 44 00 da 44 07 00
	nopa; rel #0x30, r9; nopm	// 0460: ba 78 a5 01 c0 04 30 f0 2c 00
	nop	// 046a: 00 00
	nop	// 046c: 00 00
	nop	// 046e: 00 00
	rel #0x32, r9	// 0470: 18 98 40 16
	nop	// 0474: 00 00
	nop	// 0476: 00 00
	nop	// 0478: 00 00
	acq #0x31, r8	// 047a: 18 88 22 16
	nop	// 047e: 00 00
	jl #0x5b0	// 0480: 04 01 00 d8 02 00
	or  r14, r15, r10	// 0486: 98 a5 dc 13
	acq #0x33, r8	// 048a: 18 88 62 16
	movxm p0, #0x7ad00	// 048e: 44 00 da a0 07 00
	movxm p1, #0x78d00	// 0494: 44 00 da 82 07 00
	movxm p2, #0x74d00	// 049a: 44 00 da 44 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 04a0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 04ac: 00 00
	nop	// 04ae: 00 00
	nop	// 04b0: 00 00
	rel #0x32, r9	// 04b2: 18 98 40 16
	nop	// 04b6: 00 00
	nop	// 04b8: 00 00
	nop	// 04ba: 00 00
	acq #0x31, r8	// 04bc: 18 88 22 16
	nop	// 04c0: 00 00
	jl #0x5b0	// 04c2: 04 01 00 d8 02 00
	nop	// 04c8: 00 00
	acq #0x33, r8	// 04ca: 18 88 62 16
	movxm p0, #0x7bd00	// 04ce: 44 00 da b0 07 00
	movxm p1, #0x79d00	// 04d4: 44 00 da 92 07 00
	movxm p2, #0x74d00	// 04da: 44 00 da 44 07 00
	nopa; rel #0x30, r9; nopm	// 04e0: ba 78 a5 01 c0 04 30 f0 2c 00
	mova r2, #0x0; ltu  r1, r14, r11; mov r27, r13	// 04ea: ba 78 50 6b e7 15 1c 00 02 00
	sel.eqz  r1, r1, r2, r27	// 04f4: 18 22 42 10
	jnz  r1, #0x2f0	// 04f8: 84 01 40 78 01 08
	nop	// 04fe: 00 00
	rel #0x32, r9	// 0500: 18 98 40 16
	add r15, r15, #0x8	// 0504: 18 23 de 13
	ltu  r0, r15, r12	// 0508: 98 cc c0 13
	add  r27, r13, r0	// 050c: 98 00 76 13
	lda  r2, [sp, #-28]	// 0510: 18 51 e4 07
	lda  r27, [sp, #-24]	// 0514: 18 71 eb 07
	nop	// 0518: 00 00
	nop	// 051a: 00 00
	nop	// 051c: 00 00
	nop	// 051e: 00 00
	movx r0, #0x7e	// 0520: 18 f9 40 10
	ltu  r0, r2, r0; mov r3, #0x0	// 0524: 64 01 a0 91 01 10
	sel.eqz  r0, r0, r3, r27	// 052a: 18 32 00 10
	jnz  r0, #0x70	// 052e: 84 01 40 38 00 00
	nop	// 0534: 00 00
	rel #0x35, r9	// 0536: 18 98 a0 16
	mova r1, #0x2; add r2, r2, #0x2	// 053a: 2c 16 08 01 41 00
	ltu  r1, r2, r1	// 0540: 98 1c 82 10
	add  r27, r27, r1	// 0544: 98 10 f6 16
	lda  r2, [sp, #-20]	// 0548: 18 51 ec 07
	lda  r27, [sp, #-16]	// 054c: 18 71 f3 07
	nop	// 0550: 00 00
	nop	// 0552: 00 00
	nop	// 0554: 00 00
	nop	// 0556: 00 00
	movx r0, #-0x2	// 0558: 18 f9 c0 17
	ltu  r0, r2, r0	// 055c: 98 0c 80 10
	sel.eqz  r0, r0, r3, r27	// 0560: 18 32 00 10
	jnz  r0, #0x60	// 0564: 84 01 40 30 00 00
	nop	// 056a: 00 00
	nop	// 056c: 00 00
	add r2, r2, #0x1	// 056e: 18 07 84 10
	ltu  r1, r2, r9	// 0572: 98 9c 82 10
	add  r27, r27, r1	// 0576: 98 10 f6 16
	lda  r15, [sp, #-64]	// 057a: 18 f1 c1 07
	lda  r14, [sp, #-60]	// 057e: 18 d1 c5 07
	lda  lr, [sp, #-32]	// 0582: 18 39 e0 07
	lda  r13, [sp, #-56]	// 0586: 18 b1 c9 07
	lda  r12, [sp, #-52]	// 058a: 18 91 cd 07
	lda  r11, [sp, #-48]	// 058e: 18 71 d1 07
	lda  r10, [sp, #-44]	// 0592: 18 51 d5 07
	lda  r9, [sp, #-40]	// 0596: 18 31 d9 07
	lda  r8, [sp, #-36]	// 059a: 18 11 dd 07
	ret lr	// 059e: 18 00 28 10
	nop	// 05a2: 00 00
	nop	// 05a4: 00 00
	nop	// 05a6: 00 00
	paddxm  [sp], #-0x40	// 05a8: c4 01 00 00 f8 ff
	nop	// 05ae: 00 00
	mova r2, #0x308; nopb; nops; movx r1, #0x8; mov r0, #-0x200; nopv	// 05b0: e1 00 00 58 00 0e 08 11 00 5b 01 20 00 00 02 61
	mova r5, #0x6; nopb; movx r3, #0x80; mov r20, p0	// 05c0: b6 78 60 88 0a 30 04 20 00 00 c5 00
	mova r6, #0x200; movs p0, p1; paddxm  [sp], #0x40	// 05cc: 76 70 00 00 00 02 00 8b 84 00 06 40
	mova r7, #-0x2; st  p6, [sp, #-60]; movxm r4, #0x400	// 05d8: 76 10 00 8a 00 00 80 1d c7 07 c7 ff
	mova m0, #0x200; st  p7, [sp, #-64]; event #0; mov r16, #0x2	// 05e4: 76 58 02 08 02 80 80 9d c3 87 00 40
	nopa; add  r17, r6, r0; mov p4, p2	// 05f0: ba 78 60 32 06 10 0d f0 2c 00
	movs p3, p2; lshl  r18, r17, r16; mov m1, r17	// 05fa: 3a 79 50 84 6c 28 23 60 11 71
	movs p5, r20; mov m2, r18	// 0604: 02 70 90 04 01 60 81 b2
	padda  [p5], m1; movs p1, r20; lshl  r19, r6, r16; mov m1, r6	// 060c: 76 78 90 81 6c 38 0d 0b 94 f1 0c a5
	padda  [p1], m1; paddb  [p3], m2; movx r17, #0x40; mov r21, p5; movs m2, r19	// 0618: 7e 60 61 4e 0f ac 55 01 62 20 97 f6 0c 25
	padda  [p4], m2; movx r18, #-0x2; mov r22, p1	// 0626: ba 78 60 c9 ca 27 3f f0 0c 89
	nopa; nopb; nops; nopx; mov p1, p3; nopv	// 0630: e1 00 00 78 60 b3 00 00 00 5b 01 20 00 f0 2c 00
	vlda  bmll2, [p1], #0x40	// 0640: 98 15 1d 01
	vlda  bmlh2, [p1], #0x40	// 0644: 98 35 1d 01
	vlda  bmhl2, [p1], #0x40	// 0648: 98 55 1d 01
	vlda  bmhh2, [p1], #0x40	// 064c: 98 75 1d 01
	vlda  bmll1, [p1], #0x40	// 0650: 98 95 1c 01
	vlda  bmlh1, [p1], #0x40	// 0654: 98 b5 1c 01
	vlda  bmhl1, [p1, #0x0]	// 0658: 98 d5 04 01
	vlda  bmhh1, [p1, #0x40]; mov p1, p4	// 065c: d4 81 d1 b2 9e 22
	vlda  bmll0, [p1], #0x40	// 0662: 98 15 1c 01
	vlda  bmlh0, [p1], #0x40	// 0666: 98 35 1c 01
	vlda  bmhl0, [p1], #0x40	// 066a: 98 55 1c 01
	vlda  bmhh0, [p1], #0x40	// 066e: 98 75 1c 01
	vlda  bmll4, [p1], #0x40	// 0672: 98 15 1e 01
	vlda  bmlh4, [p1], #0x40	// 0676: 98 35 1e 01
	vlda  bmhl4, [p1, #0x0]	// 067a: 98 55 06 01
	vlda  bmhh4, [p1, #0x40]	// 067e: 98 75 16 01
	nop	// 0682: 00 00
	add r19, r17, #-0x40	// 0684: 18 03 67 14
	movs p7, p0; mov m1, r19	// 0688: 02 70 d0 84 00 60 11 f0
	padda  [p7], m1; movs m1, r17; mov p1, p0	// 0690: ba 72 60 b0 00 0b 71 f1 0c e5
	padda  [p1], m1; mov p5, r21	// 069a: d4 41 d5 fa 0c 25
	vlda  x3, [p5], #0x40; vldb  x1, [p7], m0; add.nc lc, r1, #-0x2	// 06a0: ba 8e 7f b8 02 74 08 77 9b a3
	vldb  x10, [p1], m0; mov p6, r22	// 06aa: f4 41 d6 8c 56 21
	vldb  x8, [p6], #0x40; movxm ls, #0x700	// 06b0: 3a 10 80 7b 00 00 00 68 3c 0c
	movxm le, #0x730	// 06ba: 44 60 ee 06 00 00
	vlda  x3, [p5], #0x40; vldb  x1, [p7], m0; nops; nopxm; nopv	// 06c0: e1 00 00 00 00 00 00 00 00 5b 01 e8 10 7e 9b a3
	nopa; vldb  x10, [p1], m0; nops; nopxm; nopv	// 06d0: e1 00 00 00 00 00 00 00 00 5b 01 68 15 f2 2c 00
	nopa; vldb  x8, [p6], #0x40; nops; nopxm; nopv	// 06e0: e1 00 00 00 00 00 00 00 00 5b 01 68 3c fc 2c 00
	nopa; nopb; nops; nopxm; vmac dm2, dm2, x3, x1,r2	// 06f0: 09 31 92 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	vlda  x3, [p5], #0x40; vldb  x1, [p7], m0; nops; nopxm; vmac dm1, dm1, x3, x10,r2	// 0700: 09 3a 89 00 00 00 00 00 00 5b 01 e8 10 7e 9b a3
	nopa; vldb  x10, [p1], m0; nops; nopxm; vmac dm0, dm0, x8, x1,r2	// 0710: 09 81 80 00 00 00 00 00 00 5b 01 68 15 f2 2c 00
	nopa; vldb  x8, [p6], #0x40; nops; nopxm; vmac dm4, dm4, x8, x10,r2	// 0720: 09 8a a4 00 00 00 00 00 00 5b 01 68 3c fc 2c 00
	nopa; nopb; nops; nopxm; vmac dm2, dm2, x3, x1,r2	// 0730: 09 31 92 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; add r18, r18, #0x2; nopm; vmac dm1, dm1, x3, x10,r2	// 0740: 0e 41 27 11 af 34 00 0b a4 24 00 f0 2c 00
	ltu  r19, r18, r5; vmac dm0, dm0, x8, x1,r2	// 074e: 22 21 10 10 e5 32 25 00
	add  r17, r17, r3; vmac dm4, dm4, x8, x10,r2	// 0756: 22 41 91 14 85 11 23 00
	vmac dm2, dm2, x3, x1,r2	// 075e: 08 21 46 12
	vmac dm1, dm1, x3, x10,r2	// 0762: 08 41 27 11
	vmac dm0, dm0, x8, x1,r2	// 0766: 08 21 10 10
	vmac dm4, dm4, x8, x10,r2	// 076a: 08 41 91 14
	nop	// 076e: 00 00
	nop	// 0770: 00 00
	vst  bmll2, [p3], #0x40	// 0772: 98 06 1d 0b
	vst  bmlh2, [p3], #0x40	// 0776: 98 26 1d 0b
	vst  bmhl2, [p3], #0x40	// 077a: 98 46 1d 0b
	vst  bmhh2, [p3], #0x40	// 077e: 98 66 1d 0b
	vst  bmll1, [p3], #0x40	// 0782: 98 86 1c 0b
	vst  bmlh1, [p3], #0x40	// 0786: 98 a6 1c 0b
	vst  bmhl1, [p3], #0x40	// 078a: 98 c6 1c 0b
	vst  bmhh1, [p3], #0x40	// 078e: 98 e6 1c 0b
	vst  bmll0, [p4], #0x40	// 0792: 98 06 1c 0c
	vst  bmlh0, [p4], #0x40	// 0796: 98 26 1c 0c
	vst  bmhl0, [p4], #0x40	// 079a: 98 46 1c 0c
	vst  bmhh0, [p4], #0x40; jnz  r19, #0x630	// 079e: 3a 61 00 10 c6 00 26 d0 8c 83
	vst  bmll4, [p4], #0x40	// 07a8: 98 06 1e 0c
	vst  bmlh4, [p4], #0x40	// 07ac: 98 26 1e 0c
	vst  bmhl4, [p4], #0x40	// 07b0: 98 46 1e 0c
	vst  bmhh4, [p4], #0x40	// 07b4: 98 66 1e 0c
	nop	// 07b8: 00 00
	add r7, r7, #0x2	// 07ba: 18 0b ce 11
	ltu  r17, r7, r5	// 07be: 98 5c e2 11
	jnz  r17, #0x5f0	// 07c2: 84 01 40 f8 02 88
	nop	// 07c8: 00 00
	nop	// 07ca: 00 00
	nop	// 07cc: 00 00
	nop	// 07ce: 00 00
	add  r6, r6, r4	// 07d0: 98 40 8c 11
	lda  p7, [sp, #-64]; event #1	// 07d4: 2c 00 20 24 73 f8
	lda  p6, [sp, #-60]	// 07da: 18 19 c7 07
	ret lr	// 07de: 18 00 28 10
	nop	// 07e2: 00 00
	nop	// 07e4: 00 00
	nop	// 07e6: 00 00
	paddxm  [sp], #-0x40	// 07e8: c4 01 00 00 f8 ff
	nop	// 07ee: 00 00
	nopa; nopb; nops; movxm ls, #0x870; nopv	// 07f0: e1 00 00 10 38 7c 00 00 00 5b 01 20 00 f0 2c 00
	mova r1, #0x100; nopb; movxm le, #0x880	// 0800: b6 10 40 bc 01 00 00 20 00 00 01 20
	add.nc lc, r1, #0x0	// 080c: 18 80 70 1d
	nopa; nopb; nops; nopxm; nopv	// 0810: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; nopxm; nopv	// 0820: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; nopxm; nopv	// 0830: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; nopxm; nopv	// 0840: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	mova r0, #0x0; nopb; nops; nopxm; nopv	// 0850: e1 00 00 00 00 00 00 00 00 5b 01 20 00 00 00 00
	mova r1, #0x40; nopb; nops; event #0; vbcst.32  x0, r0; nopv	// 0860: e1 00 00 78 39 01 00 80 00 5b 01 20 00 00 01 08
	nopa; nopb; nops; add  r2, r0, r1; mov dj0, r0; nopv	// 0870: e1 00 00 78 10 40 84 20 00 5b 01 20 00 f0 2c 00
	nopa; nopb; vst  x0, [p0, dj0]; nopx; mov r0, r2; nopv	// 0880: e1 00 00 78 90 08 00 00 00 13 00 20 00 f0 2c 00
	ret lr	// 0890: 18 00 28 10
	nop	// 0894: 00 00
	nop	// 0896: 00 00
	nop	// 0898: 00 00
	nop	// 089a: 00 00
	event #1	// 089c: 18 00 10 12
	nopa; nopb; nops; jl #0x20; nopv	// 08a0: e1 00 00 40 00 00 04 00 00 5b 01 20 00 f0 2c 00
	nopa; paddxm  [sp], #0x40	// 08b0: ba 70 00 00 00 02 00 f0 2c 00
	st  p7, [sp, #-64]	// 08ba: 98 9d c3 0f
	st  lr, [sp, #-60]; mov p7, sp	// 08be: 02 70 f0 b2 03 b0 87 f8
	padda  [p7], #-0x40	// 08c6: 98 67 fc 07
	mova p0, #0x0; movx r1, #0x0	// 08ca: 2c 02 04 40 03 00
	nopa; nopb; nops; done; nopm; nopv	// 08d0: e1 00 00 78 a5 01 00 40 00 5b 01 20 00 f0 2c 00
	nopx	// 08e0: 18 00 00 10
	nop	// 08e4: 00 00
	nop	// 08e6: 00 00
	nop	// 08e8: 00 00
	nop	// 08ea: 00 00
	lda  lr, [sp, #-60]	// 08ec: 18 39 c4 07
	nop	// 08f0: 00 00
	nop	// 08f2: 00 00
	nop	// 08f4: 00 00
	nop	// 08f6: 00 00
	nop	// 08f8: 00 00
	lda  p7, [sp, #-64]	// 08fa: 18 99 c3 07
	ret lr	// 08fe: 18 00 28 10
	nop	// 0902: 00 00
	nop	// 0904: 00 00
	nop	// 0906: 00 00
	paddxm  [sp], #-0x40	// 0908: c4 01 00 00 f8 ff
	nop	// 090e: 00 00
