// Core program from aie_64x64x64_32x32x32.mlir.prj, listed by amdoss-aie2p-objdump.
// amdoss-aie2p-as reassembles it to the vendor bytes.
.return_align 0
	jl #0x610	// 0000: 04 01 00 08 03 00
	movxm sp, #0x70000	// 0006: 44 00 e0 09 07 00
	nop	// 000c: 00 00
	nop	// 000e: 00 00
	nop	// 0010: 00 00
	nop	// 0012: 00 00
	nopa; nopb; nopm; nopv	// 0014: 26 1c 00 00 e2 4a 03 20 00 f0 2c 00
	nopa; nopb; nops; paddxm  [sp], #0x40; nopv	// 0020: e1 00 00 70 00 00 00 02 00 5b 01 20 00 f0 2c 00
	st  r8, [sp, #-44]; nopb; nopx	// 0030: 52 00 00 20 00 b0 a2 fa
	st  r9, [sp, #-48]	// 0038: 98 35 d1 0f
	st  r10, [sp, #-52]	// 003c: 98 55 cd 0f
	st  r11, [sp, #-56]	// 0040: 98 75 c9 0f
	st  r12, [sp, #-60]	// 0044: 98 95 c5 0f
	mova r9, #0x1; st  lr, [sp, #-40]; movx r8, #-0x1; mov r27, #0x0	// 0048: 76 58 00 68 eb 87 be 3d d8 07 29 00
	mova r12, #0x0; st  r13, [sp, #-64]; movx r11, #-0x2; mov r10, #0x0	// 0054: 76 58 00 48 c9 b7 be b5 c1 07 0c 00
	nopa; nopb; jl #0x560; nops	// 0060: 7e 60 2b 00 08 00 80 15 00 20 00 f0 2c 00
	nop	// 006e: 00 00
	acq #0x34, r8	// 0070: 18 88 82 16
	nop	// 0074: 00 00
	movxm p0, #0x70d00	// 0076: 44 00 da 00 07 00
	mov r13, r27	// 007c: f8 a0 5d 1b
	nopa; nopb; nops; acq #0x31, r8; nopm; nopv	// 0080: e1 00 00 78 a5 01 40 14 31 5b 01 20 00 f0 2c 00
	nop	// 0090: 00 00
	jl #0x330	// 0092: 04 01 00 98 01 00
	nop	// 0098: 00 00
	acq #0x33, r8	// 009a: 18 88 62 16
	movxm p0, #0x73d00	// 009e: 44 00 da 30 07 00
	movxm p1, #0x72d00	// 00a4: 44 00 da 22 07 00
	movxm p2, #0x70d00	// 00aa: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 00b0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 00bc: 00 00
	nop	// 00be: 00 00
	nop	// 00c0: 00 00
	rel #0x32, r9	// 00c2: 18 98 40 16
	nop	// 00c6: 00 00
	nop	// 00c8: 00 00
	nop	// 00ca: 00 00
	acq #0x31, r8	// 00cc: 18 88 22 16
	nop	// 00d0: 00 00
	jl #0x330	// 00d2: 04 01 00 98 01 00
	nop	// 00d8: 00 00
	acq #0x33, r8	// 00da: 18 88 62 16
	movxm p0, #0x74500	// 00de: 44 00 ca 40 07 00
	movxm p1, #0x73500	// 00e4: 44 00 ca 32 07 00
	movxm p2, #0x70d00	// 00ea: 44 00 da 04 07 00
	rel #0x30, r9	// 00f0: 18 98 00 16
	nop	// 00f4: 00 00
	nop	// 00f6: 00 00
	nop	// 00f8: 00 00
	rel #0x32, r9	// 00fa: 18 98 40 16
	nop	// 00fe: 00 00
	nop	// 0100: 00 00
	nop	// 0102: 00 00
	rel #0x35, r9	// 0104: 18 98 a0 16
	nop	// 0108: 00 00
	jl #0x560	// 010a: 04 01 00 b0 02 00
	nop	// 0110: 00 00
	acq #0x34, r8	// 0112: 18 88 82 16
	nop	// 0116: 00 00
	nop	// 0118: 00 00
	movxm p0, #0x71d00	// 011a: 44 00 da 10 07 00
	nopa; nopb; nops; acq #0x31, r8; nopm; nopv	// 0120: e1 00 00 78 a5 01 40 14 31 5b 01 20 00 f0 2c 00
	nop	// 0130: 00 00
	jl #0x330	// 0132: 04 01 00 98 01 00
	nop	// 0138: 00 00
	acq #0x33, r8	// 013a: 18 88 62 16
	movxm p0, #0x73d00	// 013e: 44 00 da 30 07 00
	movxm p1, #0x72d00	// 0144: 44 00 da 22 07 00
	movxm p2, #0x71d00	// 014a: 44 00 da 14 07 00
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
	jl #0x330	// 0172: 04 01 00 98 01 00
	nop	// 0178: 00 00
	acq #0x33, r8	// 017a: 18 88 62 16
	movxm p0, #0x74500	// 017e: 44 00 ca 40 07 00
	movxm p1, #0x73500	// 0184: 44 00 ca 32 07 00
	movxm p2, #0x71d00	// 018a: 44 00 da 14 07 00
	rel #0x30, r9	// 0190: 18 98 00 16
	nop	// 0194: 00 00
	nop	// 0196: 00 00
	nop	// 0198: 00 00
	rel #0x32, r9	// 019a: 18 98 40 16
	nop	// 019e: 00 00
	nop	// 01a0: 00 00
	nop	// 01a2: 00 00
	rel #0x35, r9	// 01a4: 18 98 a0 16
	nop	// 01a8: 00 00
	jl #0x560	// 01aa: 04 01 00 b0 02 00
	nop	// 01b0: 00 00
	acq #0x34, r8	// 01b2: 18 88 82 16
	nop	// 01b6: 00 00
	nop	// 01b8: 00 00
	movxm p0, #0x70d00	// 01ba: 44 00 da 00 07 00
	nopa; nopb; nops; acq #0x31, r8; nopm; nopv	// 01c0: e1 00 00 78 a5 01 40 14 31 5b 01 20 00 f0 2c 00
	nop	// 01d0: 00 00
	jl #0x330	// 01d2: 04 01 00 98 01 00
	nop	// 01d8: 00 00
	acq #0x33, r8	// 01da: 18 88 62 16
	movxm p0, #0x73d00	// 01de: 44 00 da 30 07 00
	movxm p1, #0x72d00	// 01e4: 44 00 da 22 07 00
	movxm p2, #0x70d00	// 01ea: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 01f0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 01fc: 00 00
	nop	// 01fe: 00 00
	nop	// 0200: 00 00
	rel #0x32, r9	// 0202: 18 98 40 16
	nop	// 0206: 00 00
	nop	// 0208: 00 00
	nop	// 020a: 00 00
	acq #0x31, r8	// 020c: 18 88 22 16
	nop	// 0210: 00 00
	jl #0x330	// 0212: 04 01 00 98 01 00
	nop	// 0218: 00 00
	acq #0x33, r8	// 021a: 18 88 62 16
	movxm p0, #0x74500	// 021e: 44 00 ca 40 07 00
	movxm p1, #0x73500	// 0224: 44 00 ca 32 07 00
	movxm p2, #0x70d00	// 022a: 44 00 da 04 07 00
	rel #0x30, r9	// 0230: 18 98 00 16
	nop	// 0234: 00 00
	nop	// 0236: 00 00
	nop	// 0238: 00 00
	rel #0x32, r9	// 023a: 18 98 40 16
	nop	// 023e: 00 00
	nop	// 0240: 00 00
	nop	// 0242: 00 00
	rel #0x35, r9	// 0244: 18 98 a0 16
	nop	// 0248: 00 00
	jl #0x560	// 024a: 04 01 00 b0 02 00
	nop	// 0250: 00 00
	acq #0x34, r8	// 0252: 18 88 82 16
	nop	// 0256: 00 00
	nop	// 0258: 00 00
	movxm p0, #0x71d00	// 025a: 44 00 da 10 07 00
	nopa; nopb; nops; acq #0x31, r8; nopm; nopv	// 0260: e1 00 00 78 a5 01 40 14 31 5b 01 20 00 f0 2c 00
	nop	// 0270: 00 00
	jl #0x330	// 0272: 04 01 00 98 01 00
	nop	// 0278: 00 00
	acq #0x33, r8	// 027a: 18 88 62 16
	movxm p0, #0x73d00	// 027e: 44 00 da 30 07 00
	movxm p1, #0x72d00	// 0284: 44 00 da 22 07 00
	movxm p2, #0x71d00	// 028a: 44 00 da 14 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0290: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 029c: 00 00
	nop	// 029e: 00 00
	nop	// 02a0: 00 00
	rel #0x32, r9	// 02a2: 18 98 40 16
	nop	// 02a6: 00 00
	nop	// 02a8: 00 00
	nop	// 02aa: 00 00
	acq #0x31, r8	// 02ac: 18 88 22 16
	nop	// 02b0: 00 00
	jl #0x330	// 02b2: 04 01 00 98 01 00
	nop	// 02b8: 00 00
	acq #0x33, r8	// 02ba: 18 88 62 16
	movxm p0, #0x74500	// 02be: 44 00 ca 40 07 00
	movxm p1, #0x73500	// 02c4: 44 00 ca 32 07 00
	movxm p2, #0x71d00	// 02ca: 44 00 da 14 07 00
	nopa; rel #0x30, r9	// 02d0: 2c 30 01 fc 2c 00
	nop	// 02d6: 00 00
	nop	// 02d8: 00 00
	ltu  r0, r12, r11	// 02da: 98 bc 00 13
	rel #0x32, r9; mov r27, r13	// 02de: e4 41 ad 0d 13 c8
	sel.eqz  r0, r0, r10, r27	// 02e4: 18 a2 00 10
	jnz  r0, #0x60	// 02e8: 84 01 40 30 00 00
	nop	// 02ee: 00 00
	add r12, r12, #0x1	// 02f0: 18 07 18 13
	rel #0x35, r9	// 02f4: 18 98 a0 16
	ltu  r1, r12, r9	// 02f8: 98 9c 02 13
	add  r27, r13, r1	// 02fc: 98 10 76 13
	nop	// 0300: 00 00
	lda  lr, [sp, #-40]	// 0302: 18 39 d8 07
	lda  r13, [sp, #-64]	// 0306: 18 b1 c1 07
	lda  r12, [sp, #-60]	// 030a: 18 91 c5 07
	lda  r11, [sp, #-56]	// 030e: 18 71 c9 07
	lda  r10, [sp, #-52]	// 0312: 18 51 cd 07
	lda  r9, [sp, #-48]	// 0316: 18 31 d1 07
	lda  r8, [sp, #-44]	// 031a: 18 11 d5 07
	ret lr	// 031e: 18 00 28 10
	nop	// 0322: 00 00
	nop	// 0324: 00 00
	nop	// 0326: 00 00
	paddxm  [sp], #-0x40	// 0328: c4 01 00 00 f8 ff
	nop	// 032e: 00 00
	mova r2, #0x31a; nopb; nops; movx r1, #0x8; mov r0, #-0x80; nopv	// 0330: e1 00 00 58 80 0f 08 11 00 5b 01 20 00 00 42 63
	mova r4, #0x6; nopb; nops; movx r3, #0x100; mov crupsmode, #0x1; nopv	// 0340: e1 00 00 58 01 38 0b 30 08 5b 01 20 00 00 c4 00
	mova r6, #-0x2; nopb; movx r5, #0x80; mov r21, p0	// 0350: b6 78 60 a8 0a 50 04 20 00 00 c6 ff
	mova r7, #0x1; movs p0, p1; paddxm  [sp], #0x40	// 035c: 76 70 00 00 00 02 00 8b 84 00 27 00
	mova r18, #0x0; st  p6, [sp, #-60]; movx r16, #0x40; mov crsrsmode, #0x1	// 0368: 76 58 01 38 0a 00 83 1d c7 07 12 00
	mova r17, #0x2; st  p7, [sp, #-64]; event #0; mov s0, r18	// 0374: 76 78 90 74 00 80 80 9d c3 07 51 00
	nopa; nopb; nops; add  r18, r5, r0; nopm; nopv	// 0380: e1 00 00 78 a5 01 04 20 0b 5b 01 20 00 f0 2c 00
	lshl  r19, r18, r17	// 0390: 98 1d a7 14
	movs p3, p2; lshl  r20, r5, r17; mov m0, r19	// 0394: 3a 79 d0 04 ec 48 0b 60 11 71
	padda  [p3], m0; movs p4, p2; lshl  r18, r18, r7; mov m0, r20	// 039e: 76 78 10 05 ec 23 25 8b 88 f4 0c 61
	padda  [p4], m0; movs p5, r21; lshl  r19, r5, r7; mov m0, r18	// 03aa: 76 78 90 04 ec 33 0b 0b 95 f5 0c 81
	padda  [p5], m0; movs p1, r21; mov m0, r19	// 03b6: ba 72 d0 04 00 0b 95 f1 0c a1
	padda  [p1], m0; mov r22, p5	// 03c0: d4 81 35 fb 0c 21
	mova r19, #0x1; movx r20, #0x0; mov r23, p1	// 03c6: ba 78 60 e9 0a 40 01 00 33 00
	nopx; mov p1, p3	// 03d0: e4 81 cd 02 00 00
	vldb  x0, [p1], #0x40	// 03d6: 18 34 1c 39
	vldb  x2, [p1], #0x40	// 03da: 18 b4 1c 39
	vldb  x4, [p1, #0x0]	// 03de: 18 34 05 39
	vldb  x6, [p1, #0x40]; mov p1, p4	// 03e2: f4 81 d1 82 b6 22
	vldb  x8, [p1], #0x40	// 03e8: 18 34 1e 39
	vldb  x10, [p1], #0x40	// 03ec: 18 b4 1e 39
	vldb  x1, [p1, #0x0]	// 03f0: 18 74 04 39
	vldb  x3, [p1, #0x40]	// 03f4: 18 f4 14 39
	nop	// 03f8: 00 00
	nop	// 03fa: 00 00
	movxm ls, #0x4a0	// 03fc: 44 40 e9 01 00 00
	lshl  r18, r20, r7; add.nc lc, r1, #-0x2	// 0402: 24 fe e1 ba 8f a4
	lshl  r20, r20, r7; mov p7, p0	// 0408: e4 81 c1 be 0f a5
	movs m0, r18; or  r20, r20, r16; vups.2x cml4, x1, s0, upssign1	// 040e: 3a 79 1c 01 2e 48 29 60 41 0e
	padda  [p7], m0; movs m0, r20; vups.2x cmh4, x3, s0, upssign1	// 0418: ba 72 1c 43 02 0b 74 f0 0c e1
	movs p1, p0; vups.2x cmh0, x10, s0, upssign1	// 0422: 02 70 1c 4a 00 60 11 30
	padda  [p1], m0; movs p5, r22; vups.2x cml0, x8, s0, upssign1	// 042a: ba 72 1c 08 00 0b 96 f5 0c 21
	vlda  wl3, [p5], #0x20; vldb  x1, [p7], #0x100; movxm le, #0x4c0	// 0434: b6 10 60 ba 01 00 00 e8 98 3e 9f a3
	nopa; vldb  x10, [p1], #0x100; nops; nopx; mov p6, r23; nopv	// 0440: e1 00 00 78 d0 35 03 00 00 5b 01 68 9d f2 2c 00
	nopa; vldb  wl8, [p6], #0x20; nops; nopx; vups.2x cml2, x0, s0, upssign1; nopv	// 0450: e1 00 00 78 1c 00 01 00 00 5b 01 48 3c fc 2c 00
	nopa; nopb; nops; nopx; vups.2x cmh2, x2, s0, upssign1; nopv	// 0460: e1 00 00 78 1c 42 01 00 00 5b 01 20 00 f0 2c 00
	vlda  wl3, [p5], #0x20; vldb  x1, [p7], #0x100; nops; nopx; vups.2x cml1, x4, s0, upssign1; nopv	// 0470: e1 00 00 78 1c 84 00 00 00 5b 01 e8 98 3e 9f a3
	nopa; vldb  x10, [p1], #0x100; nops; nopx; vups.2x cmh1, x6, s0, upssign1; nopv	// 0480: e1 00 00 78 1c c6 00 00 00 5b 01 68 9d f2 2c 00
	nopa; vldb  wl8, [p6], #0x20; nopx	// 0490: 12 00 00 48 3c fc 2c 00
	mov r18, r19; vmac dm2, dm2, x3, x1,r2	// 0498: 22 21 46 12 e6 a0 99 04
	vlda  wl3, [p5], #0x20; vldb  x1, [p7], #0x100; nops; nopxm; vmac dm1, dm1, x3, x10,r2	// 04a0: 09 3a 89 00 00 00 00 00 00 5b 01 e8 98 3e 9f a3
	vldb  x10, [p1], #0x100; vmac dm0, dm0, x8, x1,r2	// 04b0: 22 21 10 10 00 b4 4e 01
	vldb  wl8, [p6], #0x20; vmac dm4, dm4, x8, x10,r2	// 04b8: 22 41 91 14 00 24 1e 06
	nopa; nopb; nops; nopxm; vmac dm2, dm2, x3, x1,r2	// 04c0: 09 31 92 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	mova r19, #0x0; nopb; nops; movx r20, #0x40; nopm; vmac dm1, dm1, x3, x10,r2	// 04d0: 09 3a 89 78 a5 01 08 40 03 5b 01 20 00 00 13 00
	vmac dm0, dm0, x8, x1,r2	// 04e0: 08 21 10 10
	vmac dm4, dm4, x8, x10,r2	// 04e4: 08 41 91 14
	vmac dm2, dm2, x3, x1,r2	// 04e8: 08 21 46 12
	vmac dm1, dm1, x3, x10,r2	// 04ec: 08 41 27 11
	vmac dm0, dm0, x8, x1,r2	// 04f0: 08 21 10 10
	vmac dm4, dm4, x8, x10,r2	// 04f4: 08 41 91 14
	nopx	// 04f8: 18 00 00 10
	nop	// 04fc: 00 00
	vst.srs.2x  cml2, s0, srssign1, [p3], #0x40	// 04fe: 18 24 1d 0b
	vst.srs.2x  cmh2, s0, srssign1, [p3], #0x40	// 0502: 18 64 1d 0b
	vst.srs.2x  cml1, s0, srssign1, [p3], #0x40	// 0506: 18 a4 1c 0b
	vst.srs.2x  cmh1, s0, srssign1, [p3], #0x40	// 050a: 18 e4 1c 0b
	vst.srs.2x  cml0, s0, srssign1, [p4], #0x40	// 050e: 18 24 1c 0c
	vst.srs.2x  cmh0, s0, srssign1, [p4], #0x40; jnz  r18, #0x3d0	// 0512: 3a 61 00 10 7a 00 24 80 8c 83
	vst.srs.2x  cml4, s0, srssign1, [p4], #0x40	// 051c: 18 24 1e 0c
	vst.srs.2x  cmh4, s0, srssign1, [p4], #0x40	// 0520: 18 64 1e 0c
	nop	// 0524: 00 00
	nop	// 0526: 00 00
	nop	// 0528: 00 00
	add r6, r6, #0x2	// 052a: 18 0b 8c 11
	ltu  r18, r6, r4	// 052e: 98 4c a4 11
	jnz  r18, #0x380	// 0532: 84 01 40 c0 01 90
	nop	// 0538: 00 00
	nop	// 053a: 00 00
	nop	// 053c: 00 00
	nop	// 053e: 00 00
	add  r5, r5, r3	// 0540: 98 30 4a 11
	lda  p7, [sp, #-64]; event #1	// 0544: 2c 00 20 24 73 f8
	lda  p6, [sp, #-60]	// 054a: 18 19 c7 07
	ret lr	// 054e: 18 00 28 10
	nop	// 0552: 00 00
	nop	// 0554: 00 00
	nop	// 0556: 00 00
	paddxm  [sp], #-0x40	// 0558: c4 01 00 00 f8 ff
	nop	// 055e: 00 00
	nopa; nopb; nops; movxm ls, #0x5e0; nopv	// 0560: e1 00 00 10 f0 7a 00 00 00 5b 01 20 00 f0 2c 00
	mova r0, #0x40; nopb; movxm le, #0x5f0	// 0570: b6 10 f8 ba 01 00 00 20 00 00 00 08
	add.nc lc, r0, #0x0	// 057c: 18 00 70 1d
	nopa; nopb; nops; nopxm; nopv	// 0580: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; nopxm; nopv	// 0590: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; nopxm; nopv	// 05a0: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; nopxm; nopv	// 05b0: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	mova r1, #0x0; nopb; nops; nopxm; nopv	// 05c0: e1 00 00 00 00 00 00 00 00 5b 01 20 00 00 01 00
	nopa; nopb; nops; event #0; vbcst.32  x0, r1; nopv	// 05d0: e1 00 00 78 39 03 00 80 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; add  r2, r1, r0; mov dj0, r1; nopv	// 05e0: e1 00 00 78 50 40 04 20 02 5b 01 20 00 f0 2c 00
	nopa; nopb; vst  x0, [p0, dj0]; nopx; mov r1, r2; nopv	// 05f0: e1 00 00 78 90 28 00 00 00 13 00 20 00 f0 2c 00
	ret lr	// 0600: 18 00 28 10
	nop	// 0604: 00 00
	nop	// 0606: 00 00
	nop	// 0608: 00 00
	nop	// 060a: 00 00
	event #1	// 060c: 18 00 10 12
	nopa; nopb; nops; jl #0x20; nopv	// 0610: e1 00 00 40 00 00 04 00 00 5b 01 20 00 f0 2c 00
	nopa; paddxm  [sp], #0x40	// 0620: ba 70 00 00 00 02 00 f0 2c 00
	st  p7, [sp, #-64]	// 062a: 98 9d c3 0f
	st  lr, [sp, #-60]; mov p7, sp	// 062e: 02 70 f0 b2 03 b0 87 f8
	padda  [p7], #-0x40	// 0636: 98 67 fc 07
	mova p0, #0x0; movx r1, #0x0	// 063a: 2c 02 04 40 03 00
	nopa; nopb; nops; done; nopm; nopv	// 0640: e1 00 00 78 a5 01 00 40 00 5b 01 20 00 f0 2c 00
	nopx	// 0650: 18 00 00 10
	nop	// 0654: 00 00
	nop	// 0656: 00 00
	nop	// 0658: 00 00
	nop	// 065a: 00 00
	lda  lr, [sp, #-60]	// 065c: 18 39 c4 07
	nop	// 0660: 00 00
	nop	// 0662: 00 00
	nop	// 0664: 00 00
	nop	// 0666: 00 00
	nop	// 0668: 00 00
	lda  p7, [sp, #-64]	// 066a: 18 99 c3 07
	ret lr	// 066e: 18 00 28 10
	nop	// 0672: 00 00
	nop	// 0674: 00 00
	nop	// 0676: 00 00
	paddxm  [sp], #-0x40	// 0678: c4 01 00 00 f8 ff
	nop	// 067e: 00 00
