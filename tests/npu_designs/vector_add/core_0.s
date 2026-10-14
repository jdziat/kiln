// Core program from aie.mlir.prj, listed by amdoss-aie2p-objdump.
// amdoss-aie2p-as reassembles it to the vendor bytes.
.return_align 0
	jl #0x4c0	// 0000: 04 01 00 60 02 00
	movxm sp, #0x70000	// 0006: 44 00 e0 09 07 00
	nop	// 000c: 00 00
	nop	// 000e: 00 00
	nop	// 0010: 00 00
	nop	// 0012: 00 00
	nopa; nopb; nopm; nopv	// 0014: 26 1c 00 00 e2 4a 03 20 00 f0 2c 00
	mova r1, #-0x1; nopb; nops; movxm p1, #0x78000; nopv	// 0020: e1 00 00 10 00 b0 e0 01 00 5b 01 20 00 00 e1 ff
	mova r0, #0x1; nopb; movxm p0, #0x70400	// 0030: b6 10 00 32 c0 01 00 20 00 00 20 00
	mova r4, #-0x2; movx r3, #0x0; mov r2, #0x2	// 003c: ba 58 02 48 08 30 00 00 c4 ff
	mova r6, #0x0; movxm r5, #0x7fffffff	// 0046: ba 90 ff af fc ff 1f 00 06 00
	acq #0x31, r1	// 0050: 18 18 22 16
	nop	// 0054: 00 00
	nop	// 0056: 00 00
	nop	// 0058: 00 00
	acq #0x32, r1	// 005a: 18 18 42 16
	nop	// 005e: 00 00
	nop	// 0060: 00 00
	movxm p2, #0x78000	// 0062: 44 00 c0 84 07 00
	lda  r7, [p2], #4	// 0068: 98 f6 1c 02
	lda  r16, [p2], #4	// 006c: 98 16 1e 02
	lda  r17, [p2], #4	// 0070: 98 36 1e 02
	lda  r18, [p2], #4	// 0074: 98 56 1e 02
	lda  r19, [p2], #4	// 0078: 98 76 1e 02
	lda  r20, [p2], #4	// 007c: 98 96 1e 02
	lda  r21, [p2], #4; movxm p3, #0x70400	// 0080: ba 10 00 b2 c1 01 00 d0 d6 43
	lda  r22, [p2], #4; add r7, r7, #0x1	// 008a: 2c 0e 9c d3 da 43
	lda  r7, [p2], #4; st  r7, [p3], #4; add r16, r16, #0x1	// 0090: 7a 07 20 04 80 f1 1c d3 9e 43
	lda  r16, [p2], #4; st  r16, [p3], #4; add r17, r17, #0x1	// 009a: 7a 07 62 04 80 11 1e d3 c2 43
	lda  r17, [p2], #4; st  r17, [p3], #4; add r18, r18, #0x1	// 00a4: 7a 07 a4 04 80 31 1e d3 c6 43
	lda  r18, [p2], #4; st  r18, [p3], #4; add r19, r19, #0x1	// 00ae: 7a 07 e6 04 80 51 1e d3 ca 43
	lda  r19, [p2], #4; st  r19, [p3], #4; add r20, r20, #0x1	// 00b8: 7a 07 28 05 80 71 1e d3 ce 43
	lda  r20, [p2], #4; st  r20, [p3], #4; add r21, r21, #0x1	// 00c2: 7a 07 6a 05 80 91 1e d3 d2 43
	lda  r21, [p2], #4; st  r21, [p3], #4; add r22, r22, #0x1	// 00cc: 7a 07 ac 05 80 b1 1e d3 d6 43
	lda  r22, [p2], #4; st  r22, [p3], #4; add r7, r7, #0x1	// 00d6: 7a 07 ce 01 80 d1 1e d3 da 43
	lda  r7, [p2], #4; st  r7, [p3], #4; add r16, r16, #0x1	// 00e0: 7a 07 20 04 80 f1 1c d3 9e 43
	lda  r16, [p2], #4; st  r16, [p3], #4; add r17, r17, #0x1	// 00ea: 7a 07 62 04 80 11 1e d3 c2 43
	lda  r17, [p2], #4; st  r17, [p3], #4; add r18, r18, #0x1	// 00f4: 7a 07 a4 04 80 31 1e d3 c6 43
	lda  r18, [p2], #4; st  r18, [p3], #4; add r19, r19, #0x1	// 00fe: 7a 07 e6 04 80 51 1e d3 ca 43
	lda  r19, [p2], #4; st  r19, [p3], #4; add r20, r20, #0x1	// 0108: 7a 07 28 05 80 71 1e d3 ce 43
	lda  r20, [p2], #4; st  r20, [p3], #4; add r21, r21, #0x1	// 0112: 7a 07 6a 05 80 91 1e d3 d2 43
	lda  r21, [p2], #4; st  r21, [p3], #4; add r22, r22, #0x1	// 011c: 7a 07 ac 05 80 b1 1e d3 d6 43
	lda  r22, [p2], #4; st  r22, [p3], #4; add r7, r7, #0x1	// 0126: 7a 07 ce 01 80 d1 1e d3 da 43
	lda  r7, [p2], #4; st  r7, [p3], #4; add r16, r16, #0x1	// 0130: 7a 07 20 04 80 f1 1c d3 9e 43
	lda  r16, [p2], #4; st  r16, [p3], #4; add r17, r17, #0x1	// 013a: 7a 07 62 04 80 11 1e d3 c2 43
	lda  r17, [p2], #4; st  r17, [p3], #4; add r18, r18, #0x1	// 0144: 7a 07 a4 04 80 31 1e d3 c6 43
	lda  r18, [p2], #4; st  r18, [p3], #4; add r19, r19, #0x1	// 014e: 7a 07 e6 04 80 51 1e d3 ca 43
	lda  r19, [p2], #4; st  r19, [p3], #4; add r20, r20, #0x1	// 0158: 7a 07 28 05 80 71 1e d3 ce 43
	lda  r20, [p2], #4; st  r20, [p3], #4; add r21, r21, #0x1	// 0162: 7a 07 6a 05 80 91 1e d3 d2 43
	lda  r22, [p2, #0]; st  r21, [p3], #4; add r21, r22, #0x1	// 016c: 7a 07 aa 05 80 b1 1e d3 da 40
	lda  r21, [p2, #4]; st  r21, [p3], #4; add r7, r7, #0x1	// 0176: 7a 07 ce 01 80 b1 1e d3 d6 42
	st  r7, [p3], #4; add r7, r16, #0x1	// 0180: 5c 0e 1c 38 9e 63
	st  r7, [p3], #4; add r7, r17, #0x1	// 0186: 5c 0e 9c 38 9e 63
	st  r7, [p3], #4; add r7, r18, #0x1	// 018c: 5c 0e 1c 39 9e 63
	st  r7, [p3], #4; add r7, r19, #0x1	// 0192: 5c 0e 9c 39 9e 63
	st  r7, [p3], #4; add r7, r20, #0x1	// 0198: 5c 0e 1c 3a 9e 63
	st  r7, [p3], #4; add r7, r22, #0x1	// 019e: 5c 0e 1c 3b 9e 63
	st  r7, [p3, #0]; add r7, r21, #0x1	// 01a4: 5c 0e 9c 3a 9e 60
	st  r7, [p3, #4]	// 01aa: 98 f1 14 0b
	nop	// 01ae: 00 00
	nop	// 01b0: 00 00
	nop	// 01b2: 00 00
	rel #0x30, r0	// 01b4: 18 08 00 16
	nop	// 01b8: 00 00
	nop	// 01ba: 00 00
	nop	// 01bc: 00 00
	rel #0x33, r0	// 01be: 18 08 60 16
	nop	// 01c2: 00 00
	nop	// 01c4: 00 00
	nop	// 01c6: 00 00
	acq #0x31, r1	// 01c8: 18 18 22 16
	nop	// 01cc: 00 00
	nop	// 01ce: 00 00
	nop	// 01d0: 00 00
	acq #0x32, r1	// 01d2: 18 18 42 16
	nop	// 01d6: 00 00
	nop	// 01d8: 00 00
	movxm p2, #0x7c000	// 01da: 44 00 c0 c4 07 00
	lda  r7, [p2], #4	// 01e0: 98 f6 1c 02
	lda  r16, [p2], #4	// 01e4: 98 16 1e 02
	lda  r17, [p2], #4	// 01e8: 98 36 1e 02
	lda  r18, [p2], #4	// 01ec: 98 56 1e 02
	lda  r19, [p2], #4	// 01f0: 98 76 1e 02
	lda  r20, [p2], #4; add r3, r3, #0x2	// 01f4: 2c 16 8c d1 d2 43
	lda  r21, [p2], #4; movxm p3, #0x74000	// 01fa: ba 10 00 b0 d1 01 00 d0 d6 43
	lda  r22, [p2], #4; add r7, r7, #0x1	// 0204: 2c 0e 9c d3 da 43
	lda  r7, [p2], #4; st  r7, [p3], #4; add r16, r16, #0x1	// 020a: 7a 07 20 04 80 f1 1c d3 9e 43
	lda  r16, [p2], #4; st  r16, [p3], #4; add r17, r17, #0x1	// 0214: 7a 07 62 04 80 11 1e d3 c2 43
	lda  r17, [p2], #4; st  r17, [p3], #4; add r18, r18, #0x1	// 021e: 7a 07 a4 04 80 31 1e d3 c6 43
	lda  r18, [p2], #4; st  r18, [p3], #4; add r19, r19, #0x1	// 0228: 7a 07 e6 04 80 51 1e d3 ca 43
	lda  r19, [p2], #4; st  r19, [p3], #4; add r20, r20, #0x1	// 0232: 7a 07 28 05 80 71 1e d3 ce 43
	lda  r20, [p2], #4; st  r20, [p3], #4; add r21, r21, #0x1	// 023c: 7a 07 6a 05 80 91 1e d3 d2 43
	lda  r21, [p2], #4; st  r21, [p3], #4; add r22, r22, #0x1	// 0246: 7a 07 ac 05 80 b1 1e d3 d6 43
	lda  r22, [p2], #4; st  r22, [p3], #4; add r7, r7, #0x1	// 0250: 7a 07 ce 01 80 d1 1e d3 da 43
	lda  r7, [p2], #4; st  r7, [p3], #4; add r16, r16, #0x1	// 025a: 7a 07 20 04 80 f1 1c d3 9e 43
	lda  r16, [p2], #4; st  r16, [p3], #4; add r17, r17, #0x1	// 0264: 7a 07 62 04 80 11 1e d3 c2 43
	lda  r17, [p2], #4; st  r17, [p3], #4; add r18, r18, #0x1	// 026e: 7a 07 a4 04 80 31 1e d3 c6 43
	lda  r18, [p2], #4; st  r18, [p3], #4; add r19, r19, #0x1	// 0278: 7a 07 e6 04 80 51 1e d3 ca 43
	lda  r19, [p2], #4; st  r19, [p3], #4; add r20, r20, #0x1	// 0282: 7a 07 28 05 80 71 1e d3 ce 43
	lda  r20, [p2], #4; st  r20, [p3], #4; add r21, r21, #0x1	// 028c: 7a 07 6a 05 80 91 1e d3 d2 43
	lda  r21, [p2], #4; st  r21, [p3], #4; add r22, r22, #0x1	// 0296: 7a 07 ac 05 80 b1 1e d3 d6 43
	lda  r22, [p2], #4; st  r22, [p3], #4; add r7, r7, #0x1	// 02a0: 7a 07 ce 01 80 d1 1e d3 da 43
	lda  r7, [p2], #4; st  r7, [p3], #4; add r16, r16, #0x1	// 02aa: 7a 07 20 04 80 f1 1c d3 9e 43
	lda  r16, [p2], #4; st  r16, [p3], #4; add r17, r17, #0x1	// 02b4: 7a 07 62 04 80 11 1e d3 c2 43
	lda  r17, [p2], #4; st  r17, [p3], #4; add r18, r18, #0x1	// 02be: 7a 07 a4 04 80 31 1e d3 c6 43
	lda  r18, [p2], #4; st  r18, [p3], #4; add r19, r19, #0x1	// 02c8: 7a 07 e6 04 80 51 1e d3 ca 43
	lda  r19, [p2], #4; st  r19, [p3], #4; add r20, r20, #0x1	// 02d2: 7a 07 28 05 80 71 1e d3 ce 43
	lda  r20, [p2], #4; st  r20, [p3], #4; add r21, r21, #0x1	// 02dc: 7a 07 6a 05 80 91 1e d3 d2 43
	lda  r22, [p2, #0]; st  r21, [p3], #4; add r21, r22, #0x1	// 02e6: 7a 07 aa 05 80 b1 1e d3 da 40
	lda  r21, [p2, #4]; st  r21, [p3], #4; add r7, r7, #0x1	// 02f0: 7a 07 ce 01 80 b1 1e d3 d6 42
	st  r7, [p3], #4; add r7, r16, #0x1	// 02fa: 5c 0e 1c 38 9e 63
	st  r7, [p3], #4; add r7, r17, #0x1	// 0300: 5c 0e 9c 38 9e 63
	st  r7, [p3], #4; add r7, r18, #0x1	// 0306: 5c 0e 1c 39 9e 63
	st  r7, [p3], #4; add r7, r19, #0x1	// 030c: 5c 0e 9c 39 9e 63
	st  r7, [p3], #4; add r7, r20, #0x1	// 0312: 5c 0e 1c 3a 9e 63
	st  r7, [p3], #4; add r7, r22, #0x1	// 0318: 5c 0e 1c 3b 9e 63
	st  r7, [p3, #0]; add r7, r21, #0x1	// 031e: 5c 0e 9c 3a 9e 60
	st  r7, [p3, #4]; ltu  r7, r3, r2	// 0324: 5c 59 9c 31 9e 62
	add  r6, r6, r7	// 032a: 98 70 8c 11
	xor  r7, r3, r4	// 032e: 98 46 ce 10
	xor  r16, r6, r5	// 0332: 98 56 a0 11
	rel #0x30, r0	// 0336: 18 08 00 16
	or  r7, r7, r16	// 033a: 98 05 cf 11
	jnz  r7, #0x50	// 033e: 84 01 40 28 00 38
	nop	// 0344: 00 00
	rel #0x33, r0	// 0346: 18 08 60 16
	nop	// 034a: 00 00
	nop	// 034c: 00 00
	nop	// 034e: 00 00
	acq #0x31, r1	// 0350: 18 18 22 16
	nop	// 0354: 00 00
	nop	// 0356: 00 00
	nop	// 0358: 00 00
	acq #0x32, r1	// 035a: 18 18 42 16
	nop	// 035e: 00 00
	nop	// 0360: 00 00
	nop	// 0362: 00 00
	lda  r1, [p1], #4	// 0364: 98 36 1c 01
	lda  r2, [p1], #4	// 0368: 98 56 1c 01
	lda  r3, [p1], #4	// 036c: 98 76 1c 01
	lda  r4, [p1], #4	// 0370: 98 96 1c 01
	lda  r5, [p1], #4	// 0374: 98 b6 1c 01
	lda  r6, [p1], #4	// 0378: 98 d6 1c 01
	lda  r7, [p1], #4	// 037c: 98 f6 1c 01
	lda  r16, [p1], #4; add r1, r1, #0x1	// 0380: 2c 0e 84 d0 c2 23
	lda  r1, [p1], #4; st  r1, [p0], #4; add r2, r2, #0x1	// 0386: 7a 07 84 00 80 31 1c d0 86 23
	lda  r2, [p1], #4; st  r2, [p0], #4; add r3, r3, #0x1	// 0390: 7a 07 c6 00 80 51 1c d0 8a 23
	lda  r3, [p1], #4; st  r3, [p0], #4; add r4, r4, #0x1	// 039a: 7a 07 08 01 80 71 1c d0 8e 23
	lda  r4, [p1], #4; st  r4, [p0], #4; add r5, r5, #0x1	// 03a4: 7a 07 4a 01 80 91 1c d0 92 23
	lda  r5, [p1], #4; st  r5, [p0], #4; add r6, r6, #0x1	// 03ae: 7a 07 8c 01 80 b1 1c d0 96 23
	lda  r6, [p1], #4; st  r6, [p0], #4; add r7, r7, #0x1	// 03b8: 7a 07 ce 01 80 d1 1c d0 9a 23
	lda  r7, [p1], #4; st  r7, [p0], #4; add r16, r16, #0x1	// 03c2: 7a 07 20 04 80 f1 1c d0 9e 23
	lda  r16, [p1], #4; st  r16, [p0], #4; add r1, r1, #0x1	// 03cc: 7a 07 42 00 80 11 1e d0 c2 23
	lda  r1, [p1], #4; st  r1, [p0], #4; add r2, r2, #0x1	// 03d6: 7a 07 84 00 80 31 1c d0 86 23
	lda  r2, [p1], #4; st  r2, [p0], #4; add r3, r3, #0x1	// 03e0: 7a 07 c6 00 80 51 1c d0 8a 23
	lda  r3, [p1], #4; st  r3, [p0], #4; add r4, r4, #0x1	// 03ea: 7a 07 08 01 80 71 1c d0 8e 23
	lda  r4, [p1], #4; st  r4, [p0], #4; add r5, r5, #0x1	// 03f4: 7a 07 4a 01 80 91 1c d0 92 23
	lda  r5, [p1], #4; st  r5, [p0], #4; add r6, r6, #0x1	// 03fe: 7a 07 8c 01 80 b1 1c d0 96 23
	lda  r6, [p1], #4; st  r6, [p0], #4; add r7, r7, #0x1	// 0408: 7a 07 ce 01 80 d1 1c d0 9a 23
	lda  r7, [p1], #4; st  r7, [p0], #4; add r16, r16, #0x1	// 0412: 7a 07 20 04 80 f1 1c d0 9e 23
	lda  r16, [p1], #4; st  r16, [p0], #4; add r1, r1, #0x1	// 041c: 7a 07 42 00 80 11 1e d0 c2 23
	lda  r1, [p1], #4; st  r1, [p0], #4; add r2, r2, #0x1	// 0426: 7a 07 84 00 80 31 1c d0 86 23
	lda  r2, [p1], #4; st  r2, [p0], #4; add r3, r3, #0x1	// 0430: 7a 07 c6 00 80 51 1c d0 8a 23
	lda  r3, [p1], #4; st  r3, [p0], #4; add r4, r4, #0x1	// 043a: 7a 07 08 01 80 71 1c d0 8e 23
	lda  r4, [p1], #4; st  r4, [p0], #4; add r5, r5, #0x1	// 0444: 7a 07 4a 01 80 91 1c d0 92 23
	lda  r5, [p1], #4; st  r5, [p0], #4; add r6, r6, #0x1	// 044e: 7a 07 8c 01 80 b1 1c d0 96 23
	lda  r6, [p1], #4; st  r6, [p0], #4; add r7, r7, #0x1	// 0458: 7a 07 ce 01 80 d1 1c d0 9a 23
	lda  r16, [p1, #0]; st  r7, [p0], #4; add r7, r16, #0x1	// 0462: 7a 07 0e 04 80 f1 1c d0 c2 20
	lda  r7, [p1, #4]; st  r7, [p0], #4; add r1, r1, #0x1	// 046c: 7a 07 42 00 80 f1 1c d0 9e 22
	st  r1, [p0], #4; add r1, r2, #0x1	// 0476: 5c 0e 04 31 86 03
	st  r1, [p0], #4; add r1, r3, #0x1	// 047c: 5c 0e 84 31 86 03
	st  r1, [p0], #4; add r1, r4, #0x1	// 0482: 5c 0e 04 32 86 03
	st  r1, [p0], #4; add r1, r5, #0x1	// 0488: 5c 0e 84 32 86 03
	st  r1, [p0], #4; add r1, r6, #0x1	// 048e: 5c 0e 04 33 86 03
	st  r1, [p0], #4; add r1, r16, #0x1	// 0494: 5c 0e 04 38 86 03
	st  r1, [p0, #0]; add r1, r7, #0x1	// 049a: 5c 0e 84 33 86 00
	st  r1, [p0, #4]	// 04a0: 98 31 14 08
	nop	// 04a4: 00 00
	nop	// 04a6: 00 00
	nop	// 04a8: 00 00
	rel #0x30, r0	// 04aa: 18 08 00 16
	nop	// 04ae: 00 00
	ret lr	// 04b0: 18 00 28 10
	nop	// 04b4: 00 00
	rel #0x33, r0	// 04b6: 18 08 60 16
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
