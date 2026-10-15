// Core program from swiglu_11264.mlir.prj, listed by amdoss-aie2p-objdump.
// amdoss-aie2p-as reassembles it to the vendor bytes.
.return_align 0
	jl #0x4c0	// 0000: 04 01 00 60 02 00
	movxm sp, #0x70000	// 0006: 44 00 e0 09 07 00
	nop	// 000c: 00 00
	nop	// 000e: 00 00
	nop	// 0010: 00 00
	nop	// 0012: 00 00
	nopa; nopb; nopm; nopv	// 0014: 26 1c 00 00 e2 4a 03 20 00 f0 2c 00
	nopa; nopb; nops; paddxm  [sp], #0x40; nopv	// 0020: e1 00 00 70 00 00 00 02 00 5b 01 20 00 f0 2c 00
	st  r11, [sp, #-48]; nopx	// 0030: 5c 00 00 b0 2e fa
	st  r9, [sp, #-40]	// 0036: 98 35 d9 0f
	st  r10, [sp, #-44]	// 003a: 98 55 d5 0f
	st  r8, [sp, #-36]	// 003e: 98 15 dd 0f
	st  r12, [sp, #-52]	// 0042: 98 95 cd 0f
	st  r13, [sp, #-56]	// 0046: 98 b5 c9 0f
	st  r14, [sp, #-60]	// 004a: 98 d5 c5 0f
	mova r10, #0x2; st  r15, [sp, #-64]; movx r9, #-0x2; mov r11, #-0x1	// 004e: 76 58 ff 6f c9 97 be f5 c1 07 4a 00
	mova r13, #0x0; st  lr, [sp, #-32]; movx r12, #0x6; mov r8, #0x1	// 005a: 76 58 01 08 c9 c0 80 3d e0 07 0d 00
	mova r15, #0x0; movxm r14, #0x7fffffff	// 0066: ba 90 ff cf fd ff 1f 00 0f 00
	nopa; nopb; nops; acq #0x32, r11; nopm; nopv	// 0070: e1 00 00 78 a5 01 c0 15 32 5b 01 20 00 f0 2c 00
	nopx	// 0080: 18 00 00 10
	nop	// 0084: 00 00
	nop	// 0086: 00 00
	acq #0x31, r11	// 0088: 18 b8 22 16
	nop	// 008c: 00 00
	jl #0x310	// 008e: 04 01 00 88 01 00
	movxm p0, #0x72c00	// 0094: 44 00 d8 20 07 00
	acq #0x35, r9	// 009a: 18 98 a2 16
	movxm p1, #0x70400	// 009e: 44 00 c8 02 07 00
	movxm p2, #0x70c00	// 00a4: 44 00 d8 04 07 00
	movxm p3, #0x71c00	// 00aa: 44 00 d8 16 07 00
	rel #0x34, r10	// 00b0: 18 a8 80 16
	nop	// 00b4: 00 00
	nop	// 00b6: 00 00
	nop	// 00b8: 00 00
	rel #0x30, r8	// 00ba: 18 88 00 16
	nop	// 00be: 00 00
	nop	// 00c0: 00 00
	nop	// 00c2: 00 00
	rel #0x33, r8	// 00c4: 18 88 60 16
	nop	// 00c8: 00 00
	nop	// 00ca: 00 00
	nop	// 00cc: 00 00
	acq #0x32, r11	// 00ce: 18 b8 42 16
	nop	// 00d2: 00 00
	nop	// 00d4: 00 00
	nop	// 00d6: 00 00
	acq #0x31, r11	// 00d8: 18 b8 22 16
	nop	// 00dc: 00 00
	jl #0x310	// 00de: 04 01 00 88 01 00
	movxm p0, #0x73400	// 00e4: 44 00 c8 30 07 00
	acq #0x35, r9	// 00ea: 18 98 a2 16
	movxm p1, #0x71400	// 00ee: 44 00 c8 12 07 00
	movxm p2, #0x70400	// 00f4: 44 00 c8 04 07 00
	movxm p3, #0x72400	// 00fa: 44 00 c8 26 07 00
	rel #0x34, r10	// 0100: 18 a8 80 16
	nop	// 0104: 00 00
	nop	// 0106: 00 00
	nop	// 0108: 00 00
	rel #0x30, r8	// 010a: 18 88 00 16
	nop	// 010e: 00 00
	nop	// 0110: 00 00
	nop	// 0112: 00 00
	rel #0x33, r8	// 0114: 18 88 60 16
	nop	// 0118: 00 00
	nop	// 011a: 00 00
	nop	// 011c: 00 00
	acq #0x32, r11	// 011e: 18 b8 42 16
	nop	// 0122: 00 00
	nop	// 0124: 00 00
	nop	// 0126: 00 00
	acq #0x31, r11	// 0128: 18 b8 22 16
	nop	// 012c: 00 00
	jl #0x310	// 012e: 04 01 00 88 01 00
	movxm p0, #0x72c00	// 0134: 44 00 d8 20 07 00
	acq #0x35, r9	// 013a: 18 98 a2 16
	movxm p1, #0x70c00	// 013e: 44 00 d8 02 07 00
	movxm p2, #0x71400	// 0144: 44 00 c8 14 07 00
	movxm p3, #0x71c00	// 014a: 44 00 d8 16 07 00
	rel #0x34, r10	// 0150: 18 a8 80 16
	nop	// 0154: 00 00
	nop	// 0156: 00 00
	nop	// 0158: 00 00
	rel #0x30, r8	// 015a: 18 88 00 16
	nop	// 015e: 00 00
	nop	// 0160: 00 00
	nop	// 0162: 00 00
	rel #0x33, r8	// 0164: 18 88 60 16
	nop	// 0168: 00 00
	nop	// 016a: 00 00
	nop	// 016c: 00 00
	acq #0x32, r11	// 016e: 18 b8 42 16
	nop	// 0172: 00 00
	nop	// 0174: 00 00
	nop	// 0176: 00 00
	acq #0x31, r11	// 0178: 18 b8 22 16
	nop	// 017c: 00 00
	jl #0x310	// 017e: 04 01 00 88 01 00
	movxm p0, #0x73400	// 0184: 44 00 c8 30 07 00
	acq #0x35, r9	// 018a: 18 98 a2 16
	movxm p1, #0x70400	// 018e: 44 00 c8 02 07 00
	movxm p2, #0x70c00	// 0194: 44 00 d8 04 07 00
	movxm p3, #0x72400	// 019a: 44 00 c8 26 07 00
	rel #0x34, r10	// 01a0: 18 a8 80 16
	nop	// 01a4: 00 00
	nop	// 01a6: 00 00
	nop	// 01a8: 00 00
	rel #0x30, r8	// 01aa: 18 88 00 16
	nop	// 01ae: 00 00
	nop	// 01b0: 00 00
	nop	// 01b2: 00 00
	rel #0x33, r8	// 01b4: 18 88 60 16
	nop	// 01b8: 00 00
	nop	// 01ba: 00 00
	nop	// 01bc: 00 00
	acq #0x32, r11	// 01be: 18 b8 42 16
	nop	// 01c2: 00 00
	nop	// 01c4: 00 00
	nop	// 01c6: 00 00
	acq #0x31, r11	// 01c8: 18 b8 22 16
	nop	// 01cc: 00 00
	jl #0x310	// 01ce: 04 01 00 88 01 00
	movxm p0, #0x72c00	// 01d4: 44 00 d8 20 07 00
	acq #0x35, r9	// 01da: 18 98 a2 16
	movxm p1, #0x71400	// 01de: 44 00 c8 12 07 00
	movxm p2, #0x70400	// 01e4: 44 00 c8 04 07 00
	movxm p3, #0x71c00	// 01ea: 44 00 d8 16 07 00
	rel #0x34, r10	// 01f0: 18 a8 80 16
	nop	// 01f4: 00 00
	nop	// 01f6: 00 00
	nop	// 01f8: 00 00
	rel #0x30, r8	// 01fa: 18 88 00 16
	nop	// 01fe: 00 00
	nop	// 0200: 00 00
	nop	// 0202: 00 00
	rel #0x33, r8	// 0204: 18 88 60 16
	nop	// 0208: 00 00
	nop	// 020a: 00 00
	nop	// 020c: 00 00
	acq #0x32, r11	// 020e: 18 b8 42 16
	nop	// 0212: 00 00
	nop	// 0214: 00 00
	nop	// 0216: 00 00
	acq #0x31, r11	// 0218: 18 b8 22 16
	nop	// 021c: 00 00
	jl #0x310	// 021e: 04 01 00 88 01 00
	movxm p0, #0x73400	// 0224: 44 00 c8 30 07 00
	acq #0x35, r9	// 022a: 18 98 a2 16
	movxm p1, #0x70c00	// 022e: 44 00 d8 02 07 00
	movxm p2, #0x71400	// 0234: 44 00 c8 14 07 00
	movxm p3, #0x72400	// 023a: 44 00 c8 26 07 00
	nopa; rel #0x34, r10; nopm	// 0240: ba 78 a5 01 40 05 34 f0 2c 00
	nop	// 024a: 00 00
	nop	// 024c: 00 00
	nop	// 024e: 00 00
	rel #0x30, r8	// 0250: 18 88 00 16
	add r13, r13, #0x6	// 0254: 18 1b 5a 13
	ltu  r0, r13, r12	// 0258: 98 cc 40 13
	add  r15, r15, r0	// 025c: 98 00 de 13
	xor  r0, r13, r9	// 0260: 98 96 40 13
	xor  r1, r15, r14	// 0264: 98 e6 c2 13
	or  r0, r0, r1	// 0268: 98 15 00 10
	jnz  r0, #0x70	// 026c: 84 01 40 38 00 00
	nop	// 0272: 00 00
	rel #0x33, r8	// 0274: 18 88 60 16
	nop	// 0278: 00 00
	nop	// 027a: 00 00
	nop	// 027c: 00 00
	acq #0x32, r11	// 027e: 18 b8 42 16
	nop	// 0282: 00 00
	nop	// 0284: 00 00
	nop	// 0286: 00 00
	acq #0x31, r11	// 0288: 18 b8 22 16
	nop	// 028c: 00 00
	jl #0x310	// 028e: 04 01 00 88 01 00
	movxm p0, #0x72c00	// 0294: 44 00 d8 20 07 00
	acq #0x35, r9	// 029a: 18 98 a2 16
	movxm p1, #0x70400	// 029e: 44 00 c8 02 07 00
	movxm p2, #0x70c00	// 02a4: 44 00 d8 04 07 00
	movxm p3, #0x71c00	// 02aa: 44 00 d8 16 07 00
	nopa; nopb; nops; rel #0x34, r10; nopm; nopv	// 02b0: e1 00 00 78 a5 01 40 05 34 5b 01 20 00 f0 2c 00
	nop	// 02c0: 00 00
	nop	// 02c2: 00 00
	nop	// 02c4: 00 00
	rel #0x30, r8	// 02c6: 18 88 00 16
	nop	// 02ca: 00 00
	nop	// 02cc: 00 00
	nop	// 02ce: 00 00
	rel #0x33, r8	// 02d0: 18 88 60 16
	nop	// 02d4: 00 00
	nop	// 02d6: 00 00
	nop	// 02d8: 00 00
	lda  r15, [sp, #-64]	// 02da: 18 f1 c1 07
	lda  r14, [sp, #-60]	// 02de: 18 d1 c5 07
	lda  lr, [sp, #-32]	// 02e2: 18 39 e0 07
	lda  r13, [sp, #-56]	// 02e6: 18 b1 c9 07
	lda  r12, [sp, #-52]	// 02ea: 18 91 cd 07
	lda  r11, [sp, #-48]	// 02ee: 18 71 d1 07
	lda  r10, [sp, #-44]	// 02f2: 18 51 d5 07
	lda  r9, [sp, #-40]	// 02f6: 18 31 d9 07
	lda  r8, [sp, #-36]	// 02fa: 18 11 dd 07
	ret lr	// 02fe: 18 00 28 10
	nop	// 0302: 00 00
	nop	// 0304: 00 00
	nop	// 0306: 00 00
	paddxm  [sp], #-0x40	// 0308: c4 01 00 00 f8 ff
	nop	// 030e: 00 00
	nopa; nopb; nops; event #0; nopm; nopv	// 0310: e1 00 00 78 a5 01 00 80 00 5b 01 20 00 f0 2c 00
	vlda  wl2, [p0], #0x20; vldb  wl9, [p2], #0x20	// 0320: 3c c8 3c 34 97 03
	vldb  wl11, [p1], #0x20	// 0326: 18 e4 1e 39
	nop	// 032a: 00 00
	nop	// 032c: 00 00
	nop	// 032e: 00 00
	movxm r0, #0x3f80	// 0330: 44 00 3f 30 00 00
	mova r0, #0x33c; vbcst.16  x0, r0	// 0336: d4 e5 02 00 80 67
	vmul.f dm1, x2, x9, r0	// 033c: 48 21 e5 01
	nop	// 0340: 00 00
	nop	// 0342: 00 00
	nop	// 0344: 00 00
	movxm r1, #0x3f00	// 0346: 44 00 be 30 00 00
	vconv.fp32.bf16 bmll0, wl0	// 034c: f8 32 01 18
	vconv.bf16.fp32  wl1, bmll1; vbcst.16  x0, r1	// 0350: 02 70 b9 02 00 c0 12 18
	nop	// 0358: 00 00
	vmul.f dm3, x1, x0, r0	// 035a: 48 01 e2 03
	nop	// 035e: 00 00
	nop	// 0360: 00 00
	nop	// 0362: 00 00
	nop	// 0364: 00 00
	mova r1, #0x3c	// 0366: 18 08 3c 00
	vtanh  wl6, bmll3; vadd.f dm4, dm1, dm0, r1	// 036a: 62 3d 20 0c e6 f2 59 03
	vconv.fp32.bf16 bmll1, wl6	// 0372: f8 32 0d 19
	nop	// 0376: 00 00
	nop	// 0378: 00 00
	vlda  wl2, [p0], #0x20; vldb  wl9, [p2], #0x20	// 037a: 3c c8 3c 34 97 03
	vldb  wl11, [p1], #0x20	// 0380: 18 e4 1e 39
	vconv.bf16.fp32  wl4, bmll4	// 0384: 18 16 42 0a
	nop	// 0388: 00 00
	vmul.f dm2, x4, x0, r0	// 038a: 48 01 e8 02
	vmul.f dm2, x2, x11, r0	// 038e: 48 61 e5 02
	nop	// 0392: 00 00
	vmul.f dm1, x2, x9, r0	// 0394: 48 21 e5 01
	nop	// 0398: 00 00
	nop	// 039a: 00 00
	vconv.bf16.fp32  wl8, bmll2	// 039c: 18 16 41 0c
	vconv.bf16.fp32  wl3, bmll2	// 03a0: 18 16 c1 09
	vmul.f dm3, x1, x8, r0	// 03a4: 48 01 e3 03
	vconv.bf16.fp32  wl1, bmll1	// 03a8: 18 96 c0 08
	nop	// 03ac: 00 00
	vmul.f dm3, x1, x0, r0	// 03ae: 48 01 e2 03
	nop	// 03b2: 00 00
	nop	// 03b4: 00 00
	vconv.bf16.fp32  wl10, bmll3	// 03b6: 18 96 41 0d
	nop	// 03ba: 00 00
	movxm ls, #0x3e0; vmul.f dm4, x3, x10, r0	// 03bc: 5a 41 e7 04 02 3e 0f 00 00 00
	vtanh  wl6, bmll3; vadd.f dm4, dm1, dm0, r1	// 03c6: 62 3d 20 0c e6 f2 59 03
	vconv.fp32.bf16 bmll1, wl6	// 03ce: f8 32 0d 19
	mova r2, #0x40; movxm le, #0x450	// 03d2: ba 10 28 ba 01 00 00 00 02 08
	add.nc lc, r2, #-0x2	// 03dc: 18 7f 71 1d
	vlda  wl2, [p0], #0x20; vldb  wl9, [p2], #0x20; nops; nopxm; nopv	// 03e0: e1 00 00 00 00 00 00 00 00 5b 01 c8 3c 34 97 03
	nopa; vldb  wl11, [p1], #0x20; vst.conv.bf16.fp32  bmll4, [p3], #0x20; nopxm; nopv	// 03f0: e1 00 00 00 00 00 00 00 80 12 1e cb 3d f2 2c 00
	nopa; vconv.bf16.fp32  wl4, bmll4; nopx	// 0400: 7a 00 00 00 00 16 42 f2 2c 00
	nop	// 040a: 00 00
	vmul.f dm2, x4, x0, r0	// 040c: 48 01 e8 02
	vmul.f dm2, x2, x11, r0	// 0410: 48 61 e5 02
	nop	// 0414: 00 00
	vmul.f dm1, x2, x9, r0	// 0416: 48 21 e5 01
	nop	// 041a: 00 00
	nop	// 041c: 00 00
	vconv.bf16.fp32  wl8, bmll2	// 041e: 18 16 41 0c
	vconv.bf16.fp32  wl3, bmll2	// 0422: 18 16 c1 09
	vmul.f dm3, x1, x8, r0	// 0426: 48 01 e3 03
	vconv.bf16.fp32  wl1, bmll1	// 042a: 18 96 c0 08
	nop	// 042e: 00 00
	vmul.f dm3, x1, x0, r0	// 0430: 48 01 e2 03
	nop	// 0434: 00 00
	nop	// 0436: 00 00
	vconv.bf16.fp32  wl10, bmll3	// 0438: 18 96 41 0d
	nop	// 043c: 00 00
	vmul.f dm4, x3, x10, r0	// 043e: 48 41 e7 04
	vtanh  wl6, bmll3; vadd.f dm4, dm1, dm0, r1	// 0442: 62 3d 20 0c e6 f2 59 03
	vconv.fp32.bf16 bmll1, wl6	// 044a: f8 32 0d 19
	nop	// 044e: 00 00
	nopa; nopb; nops; nopxm; nopv	// 0450: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopx	// 0460: 2c 00 00 f0 2c 00
	vst.conv.bf16.fp32  bmll4, [p3], #0x20	// 0466: 98 12 1e 0b
	vconv.bf16.fp32  wl4, bmll4	// 046a: 18 16 42 0a
	nop	// 046e: 00 00
	vmul.f dm2, x4, x0, r0	// 0470: 48 01 e8 02
	vmul.f dm2, x2, x11, r0	// 0474: 48 61 e5 02
	nop	// 0478: 00 00
	nop	// 047a: 00 00
	nop	// 047c: 00 00
	nop	// 047e: 00 00
	vconv.bf16.fp32  wl8, bmll2	// 0480: 18 16 41 0c
	vconv.bf16.fp32  wl3, bmll2	// 0484: 18 16 c1 09
	vmul.f dm3, x1, x8, r0	// 0488: 48 01 e3 03
	nop	// 048c: 00 00
	nop	// 048e: 00 00
	nop	// 0490: 00 00
	nop	// 0492: 00 00
	nop	// 0494: 00 00
	vconv.bf16.fp32  wl10, bmll3	// 0496: 18 96 41 0d
	nop	// 049a: 00 00
	vmul.f dm4, x3, x10, r0	// 049c: 48 41 e7 04
	nop	// 04a0: 00 00
	nop	// 04a2: 00 00
	nop	// 04a4: 00 00
	nop	// 04a6: 00 00
	nop	// 04a8: 00 00
	vst.conv.bf16.fp32  bmll4, [p3], #0x20	// 04aa: 98 12 1e 0b
	event #1	// 04ae: 18 00 10 12
	ret lr	// 04b2: 18 00 28 10
	nop	// 04b6: 00 00
	nop	// 04b8: 00 00
	nop	// 04ba: 00 00
	nop	// 04bc: 00 00
	nop	// 04be: 00 00
	nopa; nopb; nops; jl #0x20; nopv	// 04c0: e1 00 00 40 00 00 04 00 00 5b 01 20 00 f0 2c 00
	nopa; paddxm  [sp], #0x40	// 04d0: ba 70 00 00 00 02 00 f0 2c 00
	st  p7, [sp, #-64]	// 04da: 98 9d c3 0f
	st  lr, [sp, #-60]; mov p7, sp	// 04de: 02 70 f0 b2 03 b0 87 f8
	padda  [p7], #-0x40	// 04e6: 98 67 fc 07
	mova p0, #0x0; movx r1, #0x0	// 04ea: 2c 02 04 40 03 00
	nopa; nopb; nops; done; nopm; nopv	// 04f0: e1 00 00 78 a5 01 00 40 00 5b 01 20 00 f0 2c 00
	nopx	// 0500: 18 00 00 10
	nop	// 0504: 00 00
	nop	// 0506: 00 00
	nop	// 0508: 00 00
	nop	// 050a: 00 00
	lda  lr, [sp, #-60]	// 050c: 18 39 c4 07
	nop	// 0510: 00 00
	nop	// 0512: 00 00
	nop	// 0514: 00 00
	nop	// 0516: 00 00
	nop	// 0518: 00 00
	lda  p7, [sp, #-64]	// 051a: 18 99 c3 07
	ret lr	// 051e: 18 00 28 10
	nop	// 0522: 00 00
	nop	// 0524: 00 00
	nop	// 0526: 00 00
	paddxm  [sp], #-0x40	// 0528: c4 01 00 00 f8 ff
	nop	// 052e: 00 00
