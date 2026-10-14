// Core program from aie_amdoss_256_i8.mlir.prj, listed by amdoss-aie2p-objdump.
// amdoss-aie2p-as reassembles it to the vendor bytes.
.return_align 0
	jl #0x930	// 0000: 04 01 00 98 04 00
	movxm sp, #0x70000	// 0006: 44 00 e0 09 07 00
	nop	// 000c: 00 00
	nop	// 000e: 00 00
	nop	// 0010: 00 00
	nop	// 0012: 00 00
	nopa; nopb; nopm; nopv	// 0014: 26 1c 00 00 e2 4a 03 20 00 f0 2c 00
	nopa; nopb; paddxm  [sp], #0x40; nops	// 0020: 7e 60 2b 00 0e 00 00 40 00 20 00 f0 2c 00
	st  r9, [sp, #-48]	// 002e: 98 35 d1 0f
	st  r8, [sp, #-44]; j #0x2c0	// 0032: 3a 21 00 00 58 00 00 b0 a2 fa
	st  r10, [sp, #-52]	// 003c: 98 55 cd 0f
	st  r11, [sp, #-56]	// 0040: 98 75 c9 0f
	st  r12, [sp, #-60]	// 0044: 98 95 c5 0f
	mova r10, #-0x4; st  lr, [sp, #-40]; movx r8, #0x1; mov r9, #-0x1	// 0048: 76 58 ff 2f 29 80 80 3d d8 07 8a ff
	mova r13, #0x0; st  r13, [sp, #-64]; movx r12, #0x4; mov r11, #0x0	// 0054: 76 58 00 68 89 c0 80 b5 c1 07 0d 00
	nopa; nopb; nops; jl #0x880; nopv	// 0060: e1 00 00 40 00 00 10 01 00 5b 01 20 00 f0 2c 00
	nopa; nopx	// 0070: 2c 00 00 f0 2c 00
	acq #0x34, r9	// 0076: 18 98 82 16
	nop	// 007a: 00 00
	nop	// 007c: 00 00
	nop	// 007e: 00 00
	nopa; nopb; nops; acq #0x31, r9; nopm; nopv	// 0080: e1 00 00 78 a5 01 c0 14 31 5b 01 20 00 f0 2c 00
	nop	// 0090: 00 00
	jl #0x670	// 0092: 04 01 00 38 03 00
	nop	// 0098: 00 00
	acq #0x33, r9	// 009a: 18 98 62 16
	movxm p0, #0x76d00	// 009e: 44 00 da 60 07 00
	movxm p1, #0x74d00	// 00a4: 44 00 da 42 07 00
	movxm p2, #0x70d00	// 00aa: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r8; nopm	// 00b0: b6 78 a5 01 40 04 30 20 00 f0 2c 00
	nop	// 00bc: 00 00
	nop	// 00be: 00 00
	nop	// 00c0: 00 00
	rel #0x32, r8	// 00c2: 18 88 40 16
	nop	// 00c6: 00 00
	nop	// 00c8: 00 00
	nop	// 00ca: 00 00
	acq #0x31, r9	// 00cc: 18 98 22 16
	nop	// 00d0: 00 00
	jl #0x670	// 00d2: 04 01 00 38 03 00
	nop	// 00d8: 00 00
	acq #0x33, r9	// 00da: 18 98 62 16
	movxm p0, #0x77d00	// 00de: 44 00 da 70 07 00
	movxm p1, #0x75d00	// 00e4: 44 00 da 52 07 00
	movxm p2, #0x70d00	// 00ea: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r8; nopm	// 00f0: b6 78 a5 01 40 04 30 20 00 f0 2c 00
	nop	// 00fc: 00 00
	nop	// 00fe: 00 00
	nop	// 0100: 00 00
	rel #0x32, r8	// 0102: 18 88 40 16
	nop	// 0106: 00 00
	nop	// 0108: 00 00
	nop	// 010a: 00 00
	acq #0x31, r9	// 010c: 18 98 22 16
	nop	// 0110: 00 00
	jl #0x670	// 0112: 04 01 00 38 03 00
	nop	// 0118: 00 00
	acq #0x33, r9	// 011a: 18 98 62 16
	movxm p0, #0x76d00	// 011e: 44 00 da 60 07 00
	movxm p1, #0x74d00	// 0124: 44 00 da 42 07 00
	movxm p2, #0x70d00	// 012a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r8; nopm	// 0130: b6 78 a5 01 40 04 30 20 00 f0 2c 00
	nop	// 013c: 00 00
	nop	// 013e: 00 00
	nop	// 0140: 00 00
	rel #0x32, r8	// 0142: 18 88 40 16
	nop	// 0146: 00 00
	nop	// 0148: 00 00
	nop	// 014a: 00 00
	acq #0x31, r9	// 014c: 18 98 22 16
	nop	// 0150: 00 00
	jl #0x670	// 0152: 04 01 00 38 03 00
	nop	// 0158: 00 00
	acq #0x33, r9	// 015a: 18 98 62 16
	movxm p0, #0x77d00	// 015e: 44 00 da 70 07 00
	movxm p1, #0x75d00	// 0164: 44 00 da 52 07 00
	movxm p2, #0x70d00	// 016a: 44 00 da 04 07 00
	rel #0x30, r8	// 0170: 18 88 00 16
	nop	// 0174: 00 00
	nop	// 0176: 00 00
	nop	// 0178: 00 00
	rel #0x32, r8	// 017a: 18 88 40 16
	nop	// 017e: 00 00
	nop	// 0180: 00 00
	nop	// 0182: 00 00
	rel #0x35, r8	// 0184: 18 88 a0 16
	nop	// 0188: 00 00
	jl #0x880	// 018a: 04 01 00 40 04 00
	nop	// 0190: 00 00
	acq #0x34, r9	// 0192: 18 98 82 16
	nop	// 0196: 00 00
	nop	// 0198: 00 00
	movxm p0, #0x72d00	// 019a: 44 00 da 20 07 00
	nopa; nopb; nops; acq #0x31, r9; nopm; nopv	// 01a0: e1 00 00 78 a5 01 c0 14 31 5b 01 20 00 f0 2c 00
	nop	// 01b0: 00 00
	jl #0x670	// 01b2: 04 01 00 38 03 00
	nop	// 01b8: 00 00
	acq #0x33, r9	// 01ba: 18 98 62 16
	movxm p0, #0x76d00	// 01be: 44 00 da 60 07 00
	movxm p1, #0x74d00	// 01c4: 44 00 da 42 07 00
	movxm p2, #0x72d00	// 01ca: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r8; nopm	// 01d0: b6 78 a5 01 40 04 30 20 00 f0 2c 00
	nop	// 01dc: 00 00
	nop	// 01de: 00 00
	nop	// 01e0: 00 00
	rel #0x32, r8	// 01e2: 18 88 40 16
	nop	// 01e6: 00 00
	nop	// 01e8: 00 00
	nop	// 01ea: 00 00
	acq #0x31, r9	// 01ec: 18 98 22 16
	nop	// 01f0: 00 00
	jl #0x670	// 01f2: 04 01 00 38 03 00
	nop	// 01f8: 00 00
	acq #0x33, r9	// 01fa: 18 98 62 16
	movxm p0, #0x77d00	// 01fe: 44 00 da 70 07 00
	movxm p1, #0x75d00	// 0204: 44 00 da 52 07 00
	movxm p2, #0x72d00	// 020a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r8; nopm	// 0210: b6 78 a5 01 40 04 30 20 00 f0 2c 00
	nop	// 021c: 00 00
	nop	// 021e: 00 00
	nop	// 0220: 00 00
	rel #0x32, r8	// 0222: 18 88 40 16
	nop	// 0226: 00 00
	nop	// 0228: 00 00
	nop	// 022a: 00 00
	acq #0x31, r9	// 022c: 18 98 22 16
	nop	// 0230: 00 00
	jl #0x670	// 0232: 04 01 00 38 03 00
	nop	// 0238: 00 00
	acq #0x33, r9	// 023a: 18 98 62 16
	movxm p0, #0x76d00	// 023e: 44 00 da 60 07 00
	movxm p1, #0x74d00	// 0244: 44 00 da 42 07 00
	movxm p2, #0x72d00	// 024a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r8; nopm	// 0250: b6 78 a5 01 40 04 30 20 00 f0 2c 00
	nop	// 025c: 00 00
	nop	// 025e: 00 00
	nop	// 0260: 00 00
	rel #0x32, r8	// 0262: 18 88 40 16
	nop	// 0266: 00 00
	nop	// 0268: 00 00
	nop	// 026a: 00 00
	acq #0x31, r9	// 026c: 18 98 22 16
	nop	// 0270: 00 00
	jl #0x670	// 0272: 04 01 00 38 03 00
	nop	// 0278: 00 00
	acq #0x33, r9	// 027a: 18 98 62 16
	movxm p0, #0x77d00	// 027e: 44 00 da 70 07 00
	movxm p1, #0x75d00	// 0284: 44 00 da 52 07 00
	movxm p2, #0x72d00	// 028a: 44 00 da 24 07 00
	nopa; nopb; nops; rel #0x30, r8; nopm; nopv	// 0290: e1 00 00 78 a5 01 40 04 30 5b 01 20 00 f0 2c 00
	nop	// 02a0: 00 00
	nop	// 02a2: 00 00
	nop	// 02a4: 00 00
	rel #0x32, r8	// 02a6: 18 88 40 16
	nop	// 02aa: 00 00
	nop	// 02ac: 00 00
	nop	// 02ae: 00 00
	rel #0x35, r8	// 02b0: 18 88 a0 16
	add r11, r11, #0x4	// 02b4: 18 13 d6 12
	ltu  r0, r11, r12	// 02b8: 98 cc c0 12
	add  r13, r13, r0	// 02bc: 98 00 5a 13
	nopa; nopb; nops; jl #0x880; nopv	// 02c0: e1 00 00 40 00 00 10 01 00 5b 01 20 00 f0 2c 00
	nop	// 02d0: 00 00
	acq #0x34, r9	// 02d2: 18 98 82 16
	nop	// 02d6: 00 00
	nop	// 02d8: 00 00
	movxm p0, #0x70d00	// 02da: 44 00 da 00 07 00
	nopa; nopb; nops; acq #0x31, r9; nopm; nopv	// 02e0: e1 00 00 78 a5 01 c0 14 31 5b 01 20 00 f0 2c 00
	nop	// 02f0: 00 00
	jl #0x670	// 02f2: 04 01 00 38 03 00
	nop	// 02f8: 00 00
	acq #0x33, r9	// 02fa: 18 98 62 16
	movxm p0, #0x76d00	// 02fe: 44 00 da 60 07 00
	movxm p1, #0x74d00	// 0304: 44 00 da 42 07 00
	movxm p2, #0x70d00	// 030a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r8; nopm	// 0310: b6 78 a5 01 40 04 30 20 00 f0 2c 00
	nop	// 031c: 00 00
	nop	// 031e: 00 00
	nop	// 0320: 00 00
	rel #0x32, r8	// 0322: 18 88 40 16
	nop	// 0326: 00 00
	nop	// 0328: 00 00
	nop	// 032a: 00 00
	acq #0x31, r9	// 032c: 18 98 22 16
	nop	// 0330: 00 00
	jl #0x670	// 0332: 04 01 00 38 03 00
	nop	// 0338: 00 00
	acq #0x33, r9	// 033a: 18 98 62 16
	movxm p0, #0x77d00	// 033e: 44 00 da 70 07 00
	movxm p1, #0x75d00	// 0344: 44 00 da 52 07 00
	movxm p2, #0x70d00	// 034a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r8; nopm	// 0350: b6 78 a5 01 40 04 30 20 00 f0 2c 00
	nop	// 035c: 00 00
	nop	// 035e: 00 00
	nop	// 0360: 00 00
	rel #0x32, r8	// 0362: 18 88 40 16
	nop	// 0366: 00 00
	nop	// 0368: 00 00
	nop	// 036a: 00 00
	acq #0x31, r9	// 036c: 18 98 22 16
	nop	// 0370: 00 00
	jl #0x670	// 0372: 04 01 00 38 03 00
	nop	// 0378: 00 00
	acq #0x33, r9	// 037a: 18 98 62 16
	movxm p0, #0x76d00	// 037e: 44 00 da 60 07 00
	movxm p1, #0x74d00	// 0384: 44 00 da 42 07 00
	movxm p2, #0x70d00	// 038a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r8; nopm	// 0390: b6 78 a5 01 40 04 30 20 00 f0 2c 00
	nop	// 039c: 00 00
	nop	// 039e: 00 00
	nop	// 03a0: 00 00
	rel #0x32, r8	// 03a2: 18 88 40 16
	nop	// 03a6: 00 00
	nop	// 03a8: 00 00
	nop	// 03aa: 00 00
	acq #0x31, r9	// 03ac: 18 98 22 16
	nop	// 03b0: 00 00
	jl #0x670	// 03b2: 04 01 00 38 03 00
	nop	// 03b8: 00 00
	acq #0x33, r9	// 03ba: 18 98 62 16
	movxm p0, #0x77d00	// 03be: 44 00 da 70 07 00
	movxm p1, #0x75d00	// 03c4: 44 00 da 52 07 00
	movxm p2, #0x70d00	// 03ca: 44 00 da 04 07 00
	rel #0x30, r8	// 03d0: 18 88 00 16
	nop	// 03d4: 00 00
	nop	// 03d6: 00 00
	nop	// 03d8: 00 00
	rel #0x32, r8	// 03da: 18 88 40 16
	nop	// 03de: 00 00
	nop	// 03e0: 00 00
	nop	// 03e2: 00 00
	rel #0x35, r8	// 03e4: 18 88 a0 16
	nop	// 03e8: 00 00
	jl #0x880	// 03ea: 04 01 00 40 04 00
	nop	// 03f0: 00 00
	acq #0x34, r9	// 03f2: 18 98 82 16
	nop	// 03f6: 00 00
	nop	// 03f8: 00 00
	movxm p0, #0x72d00	// 03fa: 44 00 da 20 07 00
	nopa; nopb; nops; acq #0x31, r9; nopm; nopv	// 0400: e1 00 00 78 a5 01 c0 14 31 5b 01 20 00 f0 2c 00
	nop	// 0410: 00 00
	jl #0x670	// 0412: 04 01 00 38 03 00
	nop	// 0418: 00 00
	acq #0x33, r9	// 041a: 18 98 62 16
	movxm p0, #0x76d00	// 041e: 44 00 da 60 07 00
	movxm p1, #0x74d00	// 0424: 44 00 da 42 07 00
	movxm p2, #0x72d00	// 042a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r8; nopm	// 0430: b6 78 a5 01 40 04 30 20 00 f0 2c 00
	nop	// 043c: 00 00
	nop	// 043e: 00 00
	nop	// 0440: 00 00
	rel #0x32, r8	// 0442: 18 88 40 16
	nop	// 0446: 00 00
	nop	// 0448: 00 00
	nop	// 044a: 00 00
	acq #0x31, r9	// 044c: 18 98 22 16
	nop	// 0450: 00 00
	jl #0x670	// 0452: 04 01 00 38 03 00
	nop	// 0458: 00 00
	acq #0x33, r9	// 045a: 18 98 62 16
	movxm p0, #0x77d00	// 045e: 44 00 da 70 07 00
	movxm p1, #0x75d00	// 0464: 44 00 da 52 07 00
	movxm p2, #0x72d00	// 046a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r8; nopm	// 0470: b6 78 a5 01 40 04 30 20 00 f0 2c 00
	nop	// 047c: 00 00
	nop	// 047e: 00 00
	nop	// 0480: 00 00
	rel #0x32, r8	// 0482: 18 88 40 16
	nop	// 0486: 00 00
	nop	// 0488: 00 00
	nop	// 048a: 00 00
	acq #0x31, r9	// 048c: 18 98 22 16
	nop	// 0490: 00 00
	jl #0x670	// 0492: 04 01 00 38 03 00
	nop	// 0498: 00 00
	acq #0x33, r9	// 049a: 18 98 62 16
	movxm p0, #0x76d00	// 049e: 44 00 da 60 07 00
	movxm p1, #0x74d00	// 04a4: 44 00 da 42 07 00
	movxm p2, #0x72d00	// 04aa: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r8; nopm	// 04b0: b6 78 a5 01 40 04 30 20 00 f0 2c 00
	nop	// 04bc: 00 00
	nop	// 04be: 00 00
	nop	// 04c0: 00 00
	rel #0x32, r8	// 04c2: 18 88 40 16
	nop	// 04c6: 00 00
	nop	// 04c8: 00 00
	nop	// 04ca: 00 00
	acq #0x31, r9	// 04cc: 18 98 22 16
	nop	// 04d0: 00 00
	jl #0x670	// 04d2: 04 01 00 38 03 00
	nop	// 04d8: 00 00
	acq #0x33, r9	// 04da: 18 98 62 16
	movxm p0, #0x77d00	// 04de: 44 00 da 70 07 00
	movxm p1, #0x75d00	// 04e4: 44 00 da 52 07 00
	movxm p2, #0x72d00	// 04ea: 44 00 da 24 07 00
	rel #0x30, r8	// 04f0: 18 88 00 16
	nop	// 04f4: 00 00
	nop	// 04f6: 00 00
	nop	// 04f8: 00 00
	rel #0x32, r8	// 04fa: 18 88 40 16
	geu  r0, r11, r10; mov r27, r13	// 04fe: e4 41 ad 7d 15 58
	sel.eqz  r0, r0, r8, r27	// 0504: 18 82 00 10
	jz  r0, #0x60	// 0508: 84 01 00 30 00 00
	nop	// 050e: 00 00
	nop	// 0510: 00 00
	nop	// 0512: 00 00
	rel #0x35, r8	// 0514: 18 88 a0 16
	movxm p0, #0x70d00	// 0518: 44 00 da 00 07 00
	jl #0x880	// 051e: 04 01 00 40 04 00
	nop	// 0524: 00 00
	acq #0x34, r9	// 0526: 18 98 82 16
	nop	// 052a: 00 00
	nop	// 052c: 00 00
	nop	// 052e: 00 00
	nopa; nopb; nops; acq #0x31, r9; nopm; nopv	// 0530: e1 00 00 78 a5 01 c0 14 31 5b 01 20 00 f0 2c 00
	nop	// 0540: 00 00
	jl #0x670	// 0542: 04 01 00 38 03 00
	nop	// 0548: 00 00
	acq #0x33, r9	// 054a: 18 98 62 16
	movxm p0, #0x76d00	// 054e: 44 00 da 60 07 00
	movxm p1, #0x74d00	// 0554: 44 00 da 42 07 00
	movxm p2, #0x70d00	// 055a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r8; nopm	// 0560: b6 78 a5 01 40 04 30 20 00 f0 2c 00
	nop	// 056c: 00 00
	nop	// 056e: 00 00
	nop	// 0570: 00 00
	rel #0x32, r8	// 0572: 18 88 40 16
	nop	// 0576: 00 00
	nop	// 0578: 00 00
	nop	// 057a: 00 00
	acq #0x31, r9	// 057c: 18 98 22 16
	nop	// 0580: 00 00
	jl #0x670	// 0582: 04 01 00 38 03 00
	nop	// 0588: 00 00
	acq #0x33, r9	// 058a: 18 98 62 16
	movxm p0, #0x77d00	// 058e: 44 00 da 70 07 00
	movxm p1, #0x75d00	// 0594: 44 00 da 52 07 00
	movxm p2, #0x70d00	// 059a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r8; nopm	// 05a0: b6 78 a5 01 40 04 30 20 00 f0 2c 00
	nop	// 05ac: 00 00
	nop	// 05ae: 00 00
	nop	// 05b0: 00 00
	rel #0x32, r8	// 05b2: 18 88 40 16
	nop	// 05b6: 00 00
	nop	// 05b8: 00 00
	nop	// 05ba: 00 00
	acq #0x31, r9	// 05bc: 18 98 22 16
	nop	// 05c0: 00 00
	jl #0x670	// 05c2: 04 01 00 38 03 00
	nop	// 05c8: 00 00
	acq #0x33, r9	// 05ca: 18 98 62 16
	movxm p0, #0x76d00	// 05ce: 44 00 da 60 07 00
	movxm p1, #0x74d00	// 05d4: 44 00 da 42 07 00
	movxm p2, #0x70d00	// 05da: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r8; nopm	// 05e0: b6 78 a5 01 40 04 30 20 00 f0 2c 00
	nop	// 05ec: 00 00
	nop	// 05ee: 00 00
	nop	// 05f0: 00 00
	rel #0x32, r8	// 05f2: 18 88 40 16
	nop	// 05f6: 00 00
	nop	// 05f8: 00 00
	nop	// 05fa: 00 00
	acq #0x31, r9	// 05fc: 18 98 22 16
	nop	// 0600: 00 00
	jl #0x670	// 0602: 04 01 00 38 03 00
	nop	// 0608: 00 00
	acq #0x33, r9	// 060a: 18 98 62 16
	movxm p0, #0x77d00	// 060e: 44 00 da 70 07 00
	movxm p1, #0x75d00	// 0614: 44 00 da 52 07 00
	movxm p2, #0x70d00	// 061a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r8	// 0620: 12 88 00 26 00 f0 2c 00
	nop	// 0628: 00 00
	nop	// 062a: 00 00
	nop	// 062c: 00 00
	rel #0x32, r8	// 062e: 18 88 40 16
	nop	// 0632: 00 00
	nop	// 0634: 00 00
	nop	// 0636: 00 00
	rel #0x35, r8	// 0638: 18 88 a0 16
	nop	// 063c: 00 00
	nop	// 063e: 00 00
	nop	// 0640: 00 00
	lda  lr, [sp, #-40]	// 0642: 18 39 d8 07
	lda  r13, [sp, #-64]	// 0646: 18 b1 c1 07
	lda  r12, [sp, #-60]	// 064a: 18 91 c5 07
	lda  r11, [sp, #-56]	// 064e: 18 71 c9 07
	lda  r10, [sp, #-52]	// 0652: 18 51 cd 07
	lda  r9, [sp, #-48]	// 0656: 18 31 d1 07
	lda  r8, [sp, #-44]	// 065a: 18 11 d5 07
	ret lr	// 065e: 18 00 28 10
	nop	// 0662: 00 00
	nop	// 0664: 00 00
	nop	// 0666: 00 00
	paddxm  [sp], #-0x40	// 0668: c4 01 00 00 f8 ff
	nop	// 066e: 00 00
	mova r0, #-0x200; nopb; nopxm; nops	// 0670: 7e 60 2b 00 00 00 00 00 00 20 00 00 00 c0
	mova r1, #0x8; movxm r4, #0x400	// 067e: ba 10 00 8a 00 00 00 00 01 01
	mova r3, #0x80; movx r2, #0x308; mov crupsmode, #0x0	// 0688: ba 58 00 38 0b 21 18 00 03 10
	mova r6, #0x200; movx r5, #0x6; mov r20, p0	// 0692: ba 78 60 88 ca 50 00 00 06 40
	mova r7, #-0x2; movs p0, p1; paddxm  [sp], #0x40	// 069c: 76 70 00 00 00 02 00 8b 84 00 c7 ff
	mova r17, #0x0; st  p6, [sp, #-60]; movx r16, #0x1; mov crsrsmode, #0x0	// 06a8: 76 58 00 38 2a 00 81 1d c7 07 11 00
	mova m0, #0x200; st  p7, [sp, #-64]; event #0; mov s0, r17	// 06b4: 76 78 50 74 00 80 80 9d c3 87 00 40
	nopa; add  r17, r6, r0; mov p4, p2	// 06c0: ba 78 60 32 06 10 0d f0 2c 00
	movs p3, p2; lshl  r18, r17, r16; mov m1, r17	// 06ca: 3a 79 50 84 6c 28 23 60 11 71
	movs p5, r20; mov m2, r18	// 06d4: 02 70 90 04 01 60 81 b2
	padda  [p5], m1; movs p1, r20; lshl  r19, r6, r16; mov m1, r6	// 06dc: 76 78 90 81 6c 38 0d 0b 94 f1 0c a5
	padda  [p1], m1; paddb  [p3], m2; movx r17, #0x40; mov r21, p5; movs m2, r19	// 06e8: 7e 60 61 4e 0f ac 55 01 62 20 97 f6 0c 25
	padda  [p4], m2; movx r18, #-0x2; mov r22, p1	// 06f6: ba 78 60 c9 ca 27 3f f0 0c 89
	nopa; nopx; mov p1, p3	// 0700: ba 78 60 b3 00 00 00 f0 2c 00
	vldb  x0, [p1], #0x40	// 070a: 18 34 1c 39
	vldb  x2, [p1], #0x40	// 070e: 18 b4 1c 39
	vldb  x4, [p1, #0x0]	// 0712: 18 34 05 39
	vldb  x6, [p1, #0x40]; mov p1, p4	// 0716: f4 81 d1 82 b6 22
	vldb  x8, [p1], #0x40	// 071c: 18 34 1e 39
	vldb  x10, [p1], #0x40	// 0720: 18 b4 1e 39
	vldb  x1, [p1, #0x0]	// 0724: 18 74 04 39
	vldb  x3, [p1, #0x40]	// 0728: 18 f4 14 39
	nop	// 072c: 00 00
	nop	// 072e: 00 00
	add.nc lc, r1, #-0x2	// 0730: 18 ff 70 1d
	movxm ls, #0x7c0	// 0734: 44 80 ef 01 00 00
	add r19, r17, #-0x40; mov p7, p0	// 073a: e4 81 c1 6e e0 8c
	movs m1, r19; vups.2x cml4, x1, s0, upssign1	// 0740: 02 70 1c 01 02 60 61 2e
	padda  [p7], m1; movs m1, r17; vups.2x cmh4, x3, s0, upssign1	// 0748: ba 72 1c 43 02 0b 71 f1 0c e5
	movs p1, p0; vups.2x cmh0, x10, s0, upssign1	// 0752: 02 70 1c 4a 00 60 11 30
	padda  [p1], m1; movs p5, r21; vups.2x cml0, x8, s0, upssign1	// 075a: ba 72 1c 08 00 0b 95 f5 0c 25
	vlda  x3, [p5], #0x40; vldb  x1, [p7], m0; movxm le, #0x7e0	// 0764: b6 10 f0 bb 01 00 00 e8 10 7e 9b a3
	nopa; vldb  x10, [p1], m0; nops; nopx; mov p6, r22; nopv	// 0770: e1 00 00 78 90 35 03 00 00 5b 01 68 15 f2 2c 00
	nopa; vldb  x8, [p6], #0x40; nops; nopx; vups.2x cml2, x0, s0, upssign1; nopv	// 0780: e1 00 00 78 1c 00 01 00 00 5b 01 68 3c fc 2c 00
	nopa; nopb; nops; nopx; vups.2x cmh2, x2, s0, upssign1; nopv	// 0790: e1 00 00 78 1c 42 01 00 00 5b 01 20 00 f0 2c 00
	vlda  x3, [p5], #0x40; vldb  x1, [p7], m0; nops; nopx; vups.2x cml1, x4, s0, upssign1; nopv	// 07a0: e1 00 00 78 1c 84 00 00 00 5b 01 e8 10 7e 9b a3
	vldb  x10, [p1], m0; vups.2x cmh1, x6, s0, upssign1	// 07b0: f4 71 18 83 56 21
	vldb  x8, [p6], #0x40; nopx	// 07b6: 1c 00 00 80 c6 c3
	vmac dm2, dm2, x3, x1,r2	// 07bc: 08 21 46 12
	vlda  x3, [p5], #0x40; vldb  x1, [p7], m0; nops; nopxm; vmac dm1, dm1, x3, x10,r2	// 07c0: 09 3a 89 00 00 00 00 00 00 5b 01 e8 10 7e 9b a3
	vldb  x10, [p1], m0; vmac dm0, dm0, x8, x1,r2	// 07d0: 22 21 10 10 00 b4 0a 01
	vldb  x8, [p6], #0x40; vmac dm4, dm4, x8, x10,r2	// 07d8: 22 41 91 14 00 34 1e 06
	nopa; nopb; nops; nopxm; vmac dm2, dm2, x3, x1,r2	// 07e0: 09 31 92 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; add r18, r18, #0x2; vmac dm1, dm1, x3, x10,r2	// 07f0: 2a 41 27 11 58 20 25 f0 2c 00
	ltu  r19, r18, r5; vmac dm0, dm0, x8, x1,r2	// 07fa: 22 21 10 10 e5 32 25 00
	add  r17, r17, r3; vmac dm4, dm4, x8, x10,r2	// 0802: 22 41 91 14 85 11 23 00
	vmac dm2, dm2, x3, x1,r2	// 080a: 08 21 46 12
	vmac dm1, dm1, x3, x10,r2	// 080e: 08 41 27 11
	vmac dm0, dm0, x8, x1,r2	// 0812: 08 21 10 10
	vmac dm4, dm4, x8, x10,r2	// 0816: 08 41 91 14
	nop	// 081a: 00 00
	nop	// 081c: 00 00
	vst.srs.2x  cml2, s0, srssign1, [p3], #0x40	// 081e: 18 24 1d 0b
	vst.srs.2x  cmh2, s0, srssign1, [p3], #0x40	// 0822: 18 64 1d 0b
	vst.srs.2x  cml1, s0, srssign1, [p3], #0x40	// 0826: 18 a4 1c 0b
	vst.srs.2x  cmh1, s0, srssign1, [p3], #0x40	// 082a: 18 e4 1c 0b
	vst.srs.2x  cml0, s0, srssign1, [p4], #0x40	// 082e: 18 24 1c 0c
	vst.srs.2x  cmh0, s0, srssign1, [p4], #0x40; jnz  r19, #0x700	// 0832: 3a 61 00 10 e0 00 26 80 8c 83
	vst.srs.2x  cml4, s0, srssign1, [p4], #0x40	// 083c: 18 24 1e 0c
	vst.srs.2x  cmh4, s0, srssign1, [p4], #0x40	// 0840: 18 64 1e 0c
	nop	// 0844: 00 00
	nop	// 0846: 00 00
	nop	// 0848: 00 00
	add r7, r7, #0x2	// 084a: 18 0b ce 11
	ltu  r17, r7, r5	// 084e: 98 5c e2 11
	jnz  r17, #0x6c0	// 0852: 84 01 40 60 03 88
	nop	// 0858: 00 00
	nop	// 085a: 00 00
	nop	// 085c: 00 00
	nop	// 085e: 00 00
	add  r6, r6, r4	// 0860: 98 40 8c 11
	lda  p7, [sp, #-64]; event #1	// 0864: 2c 00 20 24 73 f8
	lda  p6, [sp, #-60]	// 086a: 18 19 c7 07
	ret lr	// 086e: 18 00 28 10
	nop	// 0872: 00 00
	nop	// 0874: 00 00
	nop	// 0876: 00 00
	paddxm  [sp], #-0x40	// 0878: c4 01 00 00 f8 ff
	nop	// 087e: 00 00
	nopa; nopb; nops; movxm ls, #0x900; nopv	// 0880: e1 00 00 10 80 7c 00 00 00 5b 01 20 00 f0 2c 00
	mova r1, #0x80; nopb; movxm le, #0x910	// 0890: b6 10 88 bc 01 00 00 20 00 00 01 10
	add.nc lc, r1, #0x0	// 089c: 18 80 70 1d
	nopa; nopb; nops; nopxm; nopv	// 08a0: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; nopxm; nopv	// 08b0: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; nopxm; nopv	// 08c0: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; nopxm; nopv	// 08d0: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	mova r0, #0x0; nopb; nops; nopxm; nopv	// 08e0: e1 00 00 00 00 00 00 00 00 5b 01 20 00 00 00 00
	mova r1, #0x40; nopb; nops; event #0; vbcst.16  x0, r0; nopv	// 08f0: e1 00 00 78 b9 00 00 80 00 5b 01 20 00 00 01 08
	nopa; nopb; nops; add  r2, r0, r1; mov dj0, r0; nopv	// 0900: e1 00 00 78 10 40 84 20 00 5b 01 20 00 f0 2c 00
	nopa; nopb; vst  x0, [p0, dj0]; nopx; mov r0, r2; nopv	// 0910: e1 00 00 78 90 08 00 00 00 13 00 20 00 f0 2c 00
	ret lr	// 0920: 18 00 28 10
	nop	// 0924: 00 00
	nop	// 0926: 00 00
	nop	// 0928: 00 00
	nop	// 092a: 00 00
	event #1	// 092c: 18 00 10 12
	nopa; nopb; nops; jl #0x20; nopv	// 0930: e1 00 00 40 00 00 04 00 00 5b 01 20 00 f0 2c 00
	nopa; paddxm  [sp], #0x40	// 0940: ba 70 00 00 00 02 00 f0 2c 00
	st  p7, [sp, #-64]	// 094a: 98 9d c3 0f
	st  lr, [sp, #-60]; mov p7, sp	// 094e: 02 70 f0 b2 03 b0 87 f8
	padda  [p7], #-0x40	// 0956: 98 67 fc 07
	mova p0, #0x0; movx r1, #0x0	// 095a: 2c 02 04 40 03 00
	nopa; nopb; nops; done; nopm; nopv	// 0960: e1 00 00 78 a5 01 00 40 00 5b 01 20 00 f0 2c 00
	nopx	// 0970: 18 00 00 10
	nop	// 0974: 00 00
	nop	// 0976: 00 00
	nop	// 0978: 00 00
	nop	// 097a: 00 00
	lda  lr, [sp, #-60]	// 097c: 18 39 c4 07
	nop	// 0980: 00 00
	nop	// 0982: 00 00
	nop	// 0984: 00 00
	nop	// 0986: 00 00
	nop	// 0988: 00 00
	lda  p7, [sp, #-64]	// 098a: 18 99 c3 07
	ret lr	// 098e: 18 00 28 10
	nop	// 0992: 00 00
	nop	// 0994: 00 00
	nop	// 0996: 00 00
	paddxm  [sp], #-0x40	// 0998: c4 01 00 00 f8 ff
	nop	// 099e: 00 00
