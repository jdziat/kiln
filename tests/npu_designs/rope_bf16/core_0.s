// Core program from rope_128x1024.mlir.prj, listed by amdoss-aie2p-objdump.
// amdoss-aie2p-as reassembles it to the vendor bytes.
.return_align 0
	jl #0x470	// 0000: 04 01 00 38 02 00
	movxm sp, #0x70000	// 0006: 44 00 e0 09 07 00
	nop	// 000c: 00 00
	nop	// 000e: 00 00
	nop	// 0010: 00 00
	nop	// 0012: 00 00
	nopa; nopb; nopm; nopv	// 0014: 26 1c 00 00 e2 4a 03 20 00 f0 2c 00
	paddxm  [sp], #0x40	// 0020: c4 01 00 00 08 00
	st  r8, [sp, #-36]; nopx	// 0026: 5c 00 00 b0 a2 fb
	st  r9, [sp, #-40]	// 002c: 98 35 d9 0f
	st  r11, [sp, #-48]	// 0030: 98 75 d1 0f
	st  r12, [sp, #-52]	// 0034: 98 95 cd 0f
	st  r14, [sp, #-60]	// 0038: 98 d5 c5 0f
	st  lr, [sp, #-32]	// 003c: 98 3d e0 0f
	st  r10, [sp, #-44]	// 0040: 98 55 d5 0f
	mova r2, #0x0; st  r13, [sp, #-56]	// 0044: 0c 6b 93 0f 02 00
	mova r9, #0x1; st  r15, [sp, #-64]; movx r8, #-0x1; mov r3, #0x0	// 004a: 76 58 00 68 e8 87 be f5 c1 07 29 00
	mova r14, #0x1e; movx r12, #0x8; mov r11, #0x0	// 0056: ba 58 00 68 09 c1 00 00 ce 03
	st  r3, [sp, #-24]; nopx	// 0060: 5c 00 00 b0 0e fd
	st  r2, [sp, #-28]	// 0066: 98 55 e4 0f
	mova r27, #0x0; movx r13, #0x0	// 006a: 2c 02 34 00 1b 00
	nopa; nopb; nops; acq #0x31, r8; nopm; nopv	// 0070: e1 00 00 78 a5 01 40 14 31 5b 01 20 00 f0 2c 00
	nop	// 0080: 00 00
	nop	// 0082: 00 00
	nop	// 0084: 00 00
	acq #0x33, r8	// 0086: 18 88 62 16
	movxm p0, #0x72400	// 008a: 44 00 c8 20 07 00
	jl #0x3a0	// 0090: 04 01 00 d0 01 00
	movxm p1, #0x71400	// 0096: 44 00 c8 12 07 00
	acq #0x34, r8	// 009c: 18 88 82 16
	movxm p2, #0x70400	// 00a0: 44 00 c8 04 07 00
	movxm r0, #0x400	// 00a6: 44 00 28 00 00 00
	mov r10, r27	// 00ac: f8 a0 9d 1a
	rel #0x30, r9	// 00b0: 18 98 00 16
	nop	// 00b4: 00 00
	nop	// 00b6: 00 00
	nop	// 00b8: 00 00
	rel #0x32, r9	// 00ba: 18 98 40 16
	nop	// 00be: 00 00
	nop	// 00c0: 00 00
	nop	// 00c2: 00 00
	rel #0x35, r9	// 00c4: 18 98 a0 16
	nop	// 00c8: 00 00
	nop	// 00ca: 00 00
	nop	// 00cc: 00 00
	acq #0x31, r8	// 00ce: 18 88 22 16
	nop	// 00d2: 00 00
	nop	// 00d4: 00 00
	nop	// 00d6: 00 00
	acq #0x33, r8	// 00d8: 18 88 62 16
	nop	// 00dc: 00 00
	jl #0x3a0	// 00de: 04 01 00 d0 01 00
	movxm p0, #0x72c00	// 00e4: 44 00 d8 20 07 00
	acq #0x34, r8	// 00ea: 18 88 82 16
	movxm p1, #0x71c00	// 00ee: 44 00 d8 12 07 00
	movxm p2, #0x70c00	// 00f4: 44 00 d8 04 07 00
	movxm r0, #0x400	// 00fa: 44 00 28 00 00 00
	rel #0x30, r9	// 0100: 18 98 00 16
	nop	// 0104: 00 00
	nop	// 0106: 00 00
	nop	// 0108: 00 00
	rel #0x32, r9	// 010a: 18 98 40 16
	nop	// 010e: 00 00
	nop	// 0110: 00 00
	nop	// 0112: 00 00
	rel #0x35, r9	// 0114: 18 98 a0 16
	nop	// 0118: 00 00
	nop	// 011a: 00 00
	nop	// 011c: 00 00
	acq #0x31, r8	// 011e: 18 88 22 16
	nop	// 0122: 00 00
	nop	// 0124: 00 00
	nop	// 0126: 00 00
	acq #0x33, r8	// 0128: 18 88 62 16
	nop	// 012c: 00 00
	jl #0x3a0	// 012e: 04 01 00 d0 01 00
	movxm p0, #0x72400	// 0134: 44 00 c8 20 07 00
	acq #0x34, r8	// 013a: 18 88 82 16
	movxm p1, #0x71400	// 013e: 44 00 c8 12 07 00
	movxm p2, #0x70400	// 0144: 44 00 c8 04 07 00
	movxm r0, #0x400	// 014a: 44 00 28 00 00 00
	rel #0x30, r9	// 0150: 18 98 00 16
	nop	// 0154: 00 00
	nop	// 0156: 00 00
	nop	// 0158: 00 00
	rel #0x32, r9	// 015a: 18 98 40 16
	nop	// 015e: 00 00
	nop	// 0160: 00 00
	nop	// 0162: 00 00
	rel #0x35, r9	// 0164: 18 98 a0 16
	nop	// 0168: 00 00
	nop	// 016a: 00 00
	nop	// 016c: 00 00
	acq #0x31, r8	// 016e: 18 88 22 16
	nop	// 0172: 00 00
	nop	// 0174: 00 00
	nop	// 0176: 00 00
	acq #0x33, r8	// 0178: 18 88 62 16
	nop	// 017c: 00 00
	jl #0x3a0	// 017e: 04 01 00 d0 01 00
	movxm p0, #0x72c00	// 0184: 44 00 d8 20 07 00
	acq #0x34, r8	// 018a: 18 88 82 16
	movxm p1, #0x71c00	// 018e: 44 00 d8 12 07 00
	movxm p2, #0x70c00	// 0194: 44 00 d8 04 07 00
	movxm r0, #0x400	// 019a: 44 00 28 00 00 00
	rel #0x30, r9	// 01a0: 18 98 00 16
	nop	// 01a4: 00 00
	nop	// 01a6: 00 00
	nop	// 01a8: 00 00
	rel #0x32, r9	// 01aa: 18 98 40 16
	nop	// 01ae: 00 00
	nop	// 01b0: 00 00
	nop	// 01b2: 00 00
	rel #0x35, r9	// 01b4: 18 98 a0 16
	nop	// 01b8: 00 00
	nop	// 01ba: 00 00
	nop	// 01bc: 00 00
	acq #0x31, r8	// 01be: 18 88 22 16
	nop	// 01c2: 00 00
	nop	// 01c4: 00 00
	nop	// 01c6: 00 00
	acq #0x33, r8	// 01c8: 18 88 62 16
	nop	// 01cc: 00 00
	jl #0x3a0	// 01ce: 04 01 00 d0 01 00
	movxm p0, #0x72400	// 01d4: 44 00 c8 20 07 00
	acq #0x34, r8	// 01da: 18 88 82 16
	movxm p1, #0x71400	// 01de: 44 00 c8 12 07 00
	movxm p2, #0x70400	// 01e4: 44 00 c8 04 07 00
	movxm r0, #0x400	// 01ea: 44 00 28 00 00 00
	rel #0x30, r9	// 01f0: 18 98 00 16
	nop	// 01f4: 00 00
	nop	// 01f6: 00 00
	nop	// 01f8: 00 00
	rel #0x32, r9	// 01fa: 18 98 40 16
	nop	// 01fe: 00 00
	nop	// 0200: 00 00
	nop	// 0202: 00 00
	rel #0x35, r9	// 0204: 18 98 a0 16
	nop	// 0208: 00 00
	nop	// 020a: 00 00
	nop	// 020c: 00 00
	acq #0x31, r8	// 020e: 18 88 22 16
	nop	// 0212: 00 00
	nop	// 0214: 00 00
	nop	// 0216: 00 00
	acq #0x33, r8	// 0218: 18 88 62 16
	nop	// 021c: 00 00
	jl #0x3a0	// 021e: 04 01 00 d0 01 00
	movxm p0, #0x72c00	// 0224: 44 00 d8 20 07 00
	acq #0x34, r8	// 022a: 18 88 82 16
	movxm p1, #0x71c00	// 022e: 44 00 d8 12 07 00
	movxm p2, #0x70c00	// 0234: 44 00 d8 04 07 00
	movxm r0, #0x400	// 023a: 44 00 28 00 00 00
	nopa; nopb; rel #0x30, r9; nopm; nops	// 0240: 7e 60 2b 00 af 34 00 98 00 26 00 f0 2c 00
	nop	// 024e: 00 00
	nop	// 0250: 00 00
	nop	// 0252: 00 00
	rel #0x32, r9	// 0254: 18 98 40 16
	nop	// 0258: 00 00
	nop	// 025a: 00 00
	nop	// 025c: 00 00
	rel #0x35, r9	// 025e: 18 98 a0 16
	nop	// 0262: 00 00
	nop	// 0264: 00 00
	nop	// 0266: 00 00
	acq #0x31, r8	// 0268: 18 88 22 16
	nop	// 026c: 00 00
	nop	// 026e: 00 00
	nop	// 0270: 00 00
	acq #0x33, r8	// 0272: 18 88 62 16
	movxm p0, #0x72400	// 0276: 44 00 c8 20 07 00
	jl #0x3a0	// 027c: 04 01 00 d0 01 00
	movxm p1, #0x71400	// 0282: 44 00 c8 12 07 00
	acq #0x34, r8	// 0288: 18 88 82 16
	mova r0, #0x6; movxm p2, #0x70400	// 028c: ba 10 00 32 c1 01 00 00 c0 00
	or  r15, r13, r0	// 0296: 98 05 5e 13
	movxm r0, #0x400	// 029a: 44 00 28 00 00 00
	rel #0x30, r9	// 02a0: 18 98 00 16
	nop	// 02a4: 00 00
	nop	// 02a6: 00 00
	nop	// 02a8: 00 00
	rel #0x32, r9	// 02aa: 18 98 40 16
	nop	// 02ae: 00 00
	nop	// 02b0: 00 00
	nop	// 02b2: 00 00
	rel #0x35, r9	// 02b4: 18 98 a0 16
	nop	// 02b8: 00 00
	nop	// 02ba: 00 00
	nop	// 02bc: 00 00
	acq #0x31, r8	// 02be: 18 88 22 16
	nop	// 02c2: 00 00
	nop	// 02c4: 00 00
	nop	// 02c6: 00 00
	acq #0x33, r8	// 02c8: 18 88 62 16
	nop	// 02cc: 00 00
	jl #0x3a0	// 02ce: 04 01 00 d0 01 00
	movxm p0, #0x72c00	// 02d4: 44 00 d8 20 07 00
	acq #0x34, r8	// 02da: 18 88 82 16
	movxm p1, #0x71c00	// 02de: 44 00 d8 12 07 00
	movxm p2, #0x70c00	// 02e4: 44 00 d8 04 07 00
	movxm r0, #0x400	// 02ea: 44 00 28 00 00 00
	nopa; nopb; nops; rel #0x30, r9; nopm; nopv	// 02f0: e1 00 00 78 a5 01 c0 04 30 5b 01 20 00 f0 2c 00
	nop	// 0300: 00 00
	nop	// 0302: 00 00
	nop	// 0304: 00 00
	rel #0x32, r9	// 0306: 18 98 40 16
	ltu  r1, r15, r14; mov r27, r10	// 030a: e4 41 aa 9d 5d 78
	sel.eqz  r1, r1, r11, r27	// 0310: 18 b2 42 10
	jnz  r1, #0x70	// 0314: 84 01 40 38 00 08
	nop	// 031a: 00 00
	rel #0x35, r9	// 031c: 18 98 a0 16
	add r13, r13, #0x8	// 0320: 18 23 5a 13
	ltu  r0, r13, r12	// 0324: 98 cc 40 13
	add  r27, r10, r0	// 0328: 98 00 b6 12
	lda  r2, [sp, #-28]	// 032c: 18 51 e4 07
	nop	// 0330: 00 00
	lda  r3, [sp, #-24]	// 0332: 18 71 e8 07
	nop	// 0336: 00 00
	nop	// 0338: 00 00
	nop	// 033a: 00 00
	movxm r1, #0x7fffffff	// 033c: 44 fe bf f0 ff 7f
	add r2, r2, #0x1	// 0342: 18 07 84 10
	ltu  r0, r2, r9	// 0346: 98 9c 80 10
	add  r3, r3, r0	// 034a: 98 00 c6 10
	xor  r0, r2, r8	// 034e: 98 86 80 10
	xor  r1, r3, r1	// 0352: 98 16 c2 10
	or  r0, r0, r1	// 0356: 98 15 00 10
	jnz  r0, #0x60	// 035a: 84 01 40 30 00 00
	nop	// 0360: 00 00
	nop	// 0362: 00 00
	nop	// 0364: 00 00
	nop	// 0366: 00 00
	nop	// 0368: 00 00
	lda  r15, [sp, #-64]	// 036a: 18 f1 c1 07
	lda  r14, [sp, #-60]	// 036e: 18 d1 c5 07
	lda  lr, [sp, #-32]	// 0372: 18 39 e0 07
	lda  r13, [sp, #-56]	// 0376: 18 b1 c9 07
	lda  r12, [sp, #-52]	// 037a: 18 91 cd 07
	lda  r11, [sp, #-48]	// 037e: 18 71 d1 07
	lda  r10, [sp, #-44]	// 0382: 18 51 d5 07
	lda  r9, [sp, #-40]	// 0386: 18 31 d9 07
	lda  r8, [sp, #-36]	// 038a: 18 11 dd 07
	ret lr	// 038e: 18 00 28 10
	nop	// 0392: 00 00
	nop	// 0394: 00 00
	nop	// 0396: 00 00
	paddxm  [sp], #-0x40	// 0398: c4 01 00 00 f8 ff
	nop	// 039e: 00 00
	mova r1, #0x0; nopx	// 03a0: 2c 00 00 00 01 00
	ge  r2, r1, r0	// 03a6: 98 09 44 10
	jnz  r2, #0x460	// 03aa: 84 01 40 30 02 10
	nop	// 03b0: 00 00
	nop	// 03b2: 00 00
	nop	// 03b4: 00 00
	nop	// 03b6: 00 00
	event #0	// 03b8: 18 00 10 10
	mova r4, #0x33c; movx r3, #0x3; mov r2, #0x2	// 03bc: ba 58 02 48 68 30 00 00 84 67
	mova r7, #0x1; movx r6, #0x12; mov r5, #0x3c	// 03c6: ba 58 3c a8 48 62 00 00 27 00
	nopa; nopb; lshl  r16, r1, r7; nopm	// 03d0: b6 78 a5 01 ec 03 03 20 00 f0 2c 00
	mov dj0, r16	// 03dc: f8 20 88 18
	vldb  wl4, [p0, dj0]	// 03e0: 18 24 01 38
	vldb  wl2, [p1, dj0]	// 03e4: 18 a4 00 39
	nop	// 03e8: 00 00
	nop	// 03ea: 00 00
	nop	// 03ec: 00 00
	nop	// 03ee: 00 00
	nop	// 03f0: 00 00
	vshuffle x11, x4, x4, r2	// 03f2: 78 08 a2 1d
	vshuffle x5, x2, x2, r3	// 03f6: 78 0c 91 1a
	vshuffle x7, x2, x2, r2	// 03fa: 78 08 91 1b
	vshuffle x9, x4, x4, r3; vmul.f dm2, x11, x5, r4	// 03fe: 62 a1 f6 22 66 0c a2 04
	vmul.f dm4, x11, x7, r4	// 0406: 48 e1 f6 24
	vmul.f dm3, x9, x5, r4	// 040a: 48 a1 f2 23
	vmul.f dm1, x9, x7, r4	// 040e: 48 e1 f2 21
	nop	// 0412: 00 00
	nop	// 0414: 00 00
	vconv.bf16.fp32  wl3, bmll2	// 0416: 18 16 c1 09
	vconv.bf16.fp32  wl10, bmll4	// 041a: 18 16 42 0d
	vconv.bf16.fp32  wl1, bmll3; vconv.fp32.bf16 bmll2, wl3	// 041e: 02 70 99 03 01 c0 32 18
	vconv.bf16.fp32  wh10, bmll1; vconv.fp32.bf16 bmll0, wl10; vsub.f dm3, dm0, dm4, r5	// 0426: 4a 3f 10 2b e4 32 15 c0 12 a0
	vconv.fp32.bf16 bmll4, wl1; vadd.f dm0, dm2, dm1, r5	// 0430: 62 3d 44 28 e6 32 03 04
	vconv.fp32.bf16 bmll1, wh10	// 0438: f8 32 14 19
	nop	// 043c: 00 00
	add r1, r1, #0x10	// 043e: 18 43 42 10
	lt  r16, r1, r0	// 0442: 98 0a 60 10
	vconv.bf16.fp32  wl6, bmll3; jnz  r16, #0x3d0	// 0446: 3a 61 00 10 7a 00 20 c0 32 68
	vconv.bf16.fp32  wl8, bmll0	// 0450: 18 16 40 0c
	nop	// 0454: 00 00
	vshuffle x0, x6, x8, r6	// 0456: 78 18 34 18
	nop	// 045a: 00 00
	vst  wl0, [p2, dj0]	// 045c: 98 2a 00 0a
	ret lr	// 0460: 18 00 28 10
	nop	// 0464: 00 00
	nop	// 0466: 00 00
	nop	// 0468: 00 00
	nop	// 046a: 00 00
	event #1	// 046c: 18 00 10 12
	nopa; nopb; nops; jl #0x20; nopv	// 0470: e1 00 00 40 00 00 04 00 00 5b 01 20 00 f0 2c 00
	nopa; paddxm  [sp], #0x40	// 0480: ba 70 00 00 00 02 00 f0 2c 00
	st  p7, [sp, #-64]	// 048a: 98 9d c3 0f
	st  lr, [sp, #-60]; mov p7, sp	// 048e: 02 70 f0 b2 03 b0 87 f8
	padda  [p7], #-0x40	// 0496: 98 67 fc 07
	mova p0, #0x0; movx r1, #0x0	// 049a: 2c 02 04 40 03 00
	nopa; nopb; nops; done; nopm; nopv	// 04a0: e1 00 00 78 a5 01 00 40 00 5b 01 20 00 f0 2c 00
	nopx	// 04b0: 18 00 00 10
	nop	// 04b4: 00 00
	nop	// 04b6: 00 00
	nop	// 04b8: 00 00
	nop	// 04ba: 00 00
	lda  lr, [sp, #-60]	// 04bc: 18 39 c4 07
	nop	// 04c0: 00 00
	nop	// 04c2: 00 00
	nop	// 04c4: 00 00
	nop	// 04c6: 00 00
	nop	// 04c8: 00 00
	lda  p7, [sp, #-64]	// 04ca: 18 99 c3 07
	ret lr	// 04ce: 18 00 28 10
	nop	// 04d2: 00 00
	nop	// 04d4: 00 00
	nop	// 04d6: 00 00
	paddxm  [sp], #-0x40	// 04d8: c4 01 00 00 f8 ff
	nop	// 04de: 00 00
