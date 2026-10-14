// Core program from aie_amdoss_256_bf16.mlir.prj, listed by amdoss-aie2p-objdump.
// amdoss-aie2p-as reassembles it to the vendor bytes.
.return_align 0
	jl #0xab0	// 0000: 04 01 00 58 05 00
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
	nopa; nopb; nops; jl #0xa00; nopv	// 0060: e1 00 00 40 00 00 40 01 00 5b 01 20 00 f0 2c 00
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
	movxm p0, #0x78d00	// 009e: 44 00 da 80 07 00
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
	movxm p0, #0x7ad00	// 00de: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 00e4: 44 00 da 62 07 00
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
	movxm p0, #0x78d00	// 011e: 44 00 da 80 07 00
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
	movxm p0, #0x7ad00	// 015e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0164: 44 00 da 62 07 00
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
	jl #0xa00	// 018a: 04 01 00 00 05 00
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
	movxm p0, #0x78d00	// 01be: 44 00 da 80 07 00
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
	movxm p0, #0x7ad00	// 01fe: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0204: 44 00 da 62 07 00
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
	movxm p0, #0x78d00	// 023e: 44 00 da 80 07 00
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
	movxm p0, #0x7ad00	// 027e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0284: 44 00 da 62 07 00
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
	nopa; nopb; nops; jl #0xa00; nopv	// 02c0: e1 00 00 40 00 00 40 01 00 5b 01 20 00 f0 2c 00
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
	movxm p0, #0x78d00	// 02fe: 44 00 da 80 07 00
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
	movxm p0, #0x7ad00	// 033e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0344: 44 00 da 62 07 00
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
	movxm p0, #0x78d00	// 037e: 44 00 da 80 07 00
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
	movxm p0, #0x7ad00	// 03be: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 03c4: 44 00 da 62 07 00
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
	jl #0xa00	// 03ea: 04 01 00 00 05 00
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
	movxm p0, #0x78d00	// 041e: 44 00 da 80 07 00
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
	movxm p0, #0x7ad00	// 045e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0464: 44 00 da 62 07 00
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
	movxm p0, #0x78d00	// 049e: 44 00 da 80 07 00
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
	movxm p0, #0x7ad00	// 04de: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 04e4: 44 00 da 62 07 00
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
	jl #0xa00	// 051e: 04 01 00 00 05 00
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
	movxm p0, #0x78d00	// 054e: 44 00 da 80 07 00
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
	movxm p0, #0x7ad00	// 058e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0594: 44 00 da 62 07 00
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
	movxm p0, #0x78d00	// 05ce: 44 00 da 80 07 00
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
	movxm p0, #0x7ad00	// 060e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0614: 44 00 da 62 07 00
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
	mova r0, #0x8; nopb; nopx	// 0670: 12 00 00 20 00 00 00 01
	mova r3, #0x80; movx r2, #0x3c; mov r1, #0x1d	// 0678: ba 58 1d 28 88 27 00 00 03 10
	mova r6, #0xe; movx r5, #0x200; mov r4, #0x6	// 0682: ba 58 06 88 08 50 10 00 c6 01
	mova r17, #0x1; movx r16, #-0x2; mov r7, #0x100	// 068c: ba 58 00 e9 c8 07 3f 00 31 00
	mova r18, #-0x200; paddxm  [sp], #0x40	// 0696: ba 70 00 00 00 02 00 00 12 c0
	mova m0, #0x3c0; st  r8, [sp, #-52]; movx r19, #-0x80; mov r31, p0	// 06a0: 76 78 60 e8 0b 30 bd 15 cd 87 00 78
	mova r21, #0x2; st  r9, [sp, #-56]; movx r20, #0x0; mov p0, p1	// 06ac: 76 78 60 31 08 40 81 35 c9 07 55 00
	mova r24, #0x5; st  p6, [sp, #-60]; movx r23, #0x4; mov r22, #0x3	// 06b8: 76 58 03 c8 8a 70 81 1d c7 07 b8 00
	mova r29, #0x1c; st  p7, [sp, #-64]; event #0; mov r25, #0x7	// 06c4: 76 58 07 28 03 80 80 9d c3 07 9d 03
	nopa; nopb; nops; lshl  r26, r7, r17; mov p4, p2; nopv	// 06d0: e1 00 00 78 60 32 ee a8 0f 5b 01 20 00 f0 2c 00
	nopa; nopb; add  r27, r26, r18; mov m2, r26; movs p1, r31	// 06e0: 7e 60 e1 33 0f d2 a0 20 b7 26 00 f0 2c 00
	padda  [p1], m2; movs p5, r31; mov m1, r27	// 06ee: ba 72 d0 86 00 0b 9f f5 0c 29
	padda  [p5], m1; movs p3, p2; movx r26, #0x40; mov r9, p1	// 06f8: 76 78 60 29 09 a0 03 8b 88 f3 0c a5
	padda  [p3], m1; paddb  [p4], m2; movx r27, #-0x2; mov r8, p5	// 0704: b6 78 60 0d c9 b7 3f 20 97 f8 0c 65
	nopa; nopb; nops; lshl  r28, r26, r17; nopm; nopv	// 0710: e1 00 00 78 a5 01 ec c8 35 5b 01 20 00 f0 2c 00
	movs p1, p0; add  r30, r28, r19; mov p7, p0	// 0720: 3a 79 60 b0 87 e9 39 60 11 30
	movs p5, r8; mov m1, r30	// 072a: 02 70 90 87 00 60 01 b1
	padda  [p7], m1; vldb  x8, [p5], #0x40; movs p6, r9; mov m1, r28	// 0732: f6 70 10 87 00 0b 89 6e 3c fa 0c e5
	padda  [p1], m1; vldb  x1, [p6], #0x40	// 073e: 3c e8 38 fc 0c 25
	vldb  x5, [p7], #0x40	// 0744: 18 74 1d 3f
	vldb  x7, [p1], #0x40	// 0748: 18 f4 1d 39
	add.nc lc, r0, #-0x1	// 074c: 98 7f 70 1d
	vlda.conv.fp32.bf16  cml2, [p3, #0x0]; movxm ls, #0x840	// 0750: ba 10 20 7c 00 00 00 70 a5 60
	vlda.conv.fp32.bf16  cml1, [p3, #0x40]; movxm le, #0x950	// 075a: ba 10 a8 bc 01 00 00 70 95 62
	vlda.conv.fp32.bf16  cml4, [p4, #0x0]; vshuffle x10, x8, x8, r1	// 0764: d4 08 88 7a c5 80
	vlda.conv.fp32.bf16  cml0, [p4, #0x40]; vshuffle x3, x1, x1, r1	// 076a: d4 08 11 73 85 82
	vextbcstshfl.64  x9, x10, r20, r29	// 0770: 78 33 d5 1c
	vextbcst.128  x11, x5, #0x0	// 0774: 58 03 ac 1d
	vextbcst.128  x0, x7, #0x0	// 0778: 58 03 3c 18
	vextbcstshfl.64  x2, x3, r20, r29; vmac.f dm2, dm2, x9, x11, r2	// 077c: 62 61 53 12 66 33 1d 01
	vldb  x8, [p7], m0; vextbcstshfl.64  x4, x10, r17, r29; vmac.f dm3, dm1, x9, x0, r2	// 0784: 4a 01 32 13 66 73 54 6a 14 0e
	vldb  x1, [p1], m0; vextbcst.128  x6, x5, #0x1; vmac.f dm4, dm4, x2, x11, r2	// 078e: 4a 61 85 14 46 07 2c eb 10 02
	vextbcst.128  x8, x7, #0x1; vmac.f dm0, dm0, x2, x0, r2	// 0798: 62 01 04 10 46 07 3c 04
	vextbcstshfl.64  x1, x3, r17, r29; vmac.f dm1, dm2, x4, x6, r2	// 07a0: 62 c1 48 11 66 73 9c 00
	vextbcstshfl.64  x9, x10, r21, r29; vmac.f dm3, dm3, x4, x8, r2	// 07a8: 62 01 69 13 66 73 d5 04
	vextbcst.128  x11, x5, #0x2; vmac.f dm4, dm4, x1, x6, r2	// 07b0: 62 c1 82 14 46 0b ac 05
	vextbcst.128  x0, x7, #0x2; vmac.f dm0, dm0, x1, x8, r2	// 07b8: 62 01 03 10 46 0b 3c 00
	vextbcstshfl.64  x4, x3, r21, r29; vmac.f dm1, dm1, x9, x11, r2	// 07c0: 62 61 33 11 66 73 1d 02
	vextbcst.128  x5, x5, #0x3; vmac.f dm3, dm3, x9, x0, r2	// 07c8: 62 01 72 13 46 0f ac 02
	vextbcstshfl.64  x2, x10, r22, r29; vmac.f dm4, dm4, x4, x11, r2	// 07d0: 62 61 89 14 66 b3 55 01
	vextbcst.128  x7, x7, #0x3; vmac.f dm0, dm0, x4, x0, r2	// 07d8: 62 01 08 10 46 0f bc 03
	vextbcstshfl.64  x6, x3, r22, r29; vmac.f dm1, dm1, x2, x5, r2	// 07e0: 62 a1 24 11 66 b3 1d 03
	vextbcstshfl.64  x9, x10, r23, r29; vmac.f dm3, dm3, x2, x7, r2	// 07e8: 62 e1 64 13 66 f3 d5 04
	vextbcst.128  x11, x8, #0x0; vmac.f dm4, dm4, x6, x5, r2	// 07f0: 62 a1 8c 14 46 03 c4 05
	vextbcst.128  x0, x1, #0x0; vmac.f dm0, dm0, x6, x7, r2	// 07f8: 62 e1 0c 10 46 03 0c 00
	vextbcstshfl.64  x5, x3, r23, r29; vmac.f dm1, dm1, x9, x11, r2	// 0800: 62 61 33 11 66 f3 9d 02
	vextbcstshfl.64  x2, x10, r24, r29; vmac.f dm3, dm3, x9, x0, r2	// 0808: 62 01 72 13 66 33 56 01
	vextbcst.128  x7, x8, #0x1; vmac.f dm4, dm4, x5, x11, r2	// 0810: 62 61 8b 14 46 07 c4 03
	vextbcst.128  x4, x1, #0x1; vmac.f dm0, dm0, x5, x0, r2	// 0818: 62 01 0a 10 46 07 0c 02
	vextbcstshfl.64  x6, x3, r24, r29; vmac.f dm1, dm1, x2, x7, r2	// 0820: 62 e1 24 11 66 33 1e 03
	vextbcstshfl.64  x9, x10, r4, r29; vmac.f dm3, dm3, x2, x4, r2	// 0828: 62 81 64 13 66 33 d1 04
	vextbcst.128  x11, x8, #0x2; vmac.f dm4, dm4, x6, x7, r2	// 0830: 62 e1 8c 14 46 0b c4 05
	vextbcst.128  x0, x1, #0x2; vmac.f dm0, dm0, x6, x4, r2	// 0838: 62 81 0c 10 46 0b 0c 00
	nopa; vldb  x8, [p5], #0x40; nopx; vextbcstshfl.64  x5, x3, r4, r29; vmac.f dm1, dm1, x9, x11, r2	// 0840: 4e 61 33 11 37 93 29 00 00 68 3c fa 2c 00
	vldb  x1, [p6], #0x40; vextbcstshfl.64  x10, x10, r25, r29; vmac.f dm3, dm3, x9, x0, r2	// 084e: 4a 01 72 13 66 73 56 ed 38 0c
	vldb  x5, [p7], #0x40; vextbcst.128  x8, x8, #0x3; vmac.f dm4, dm4, x5, x11, r2	// 0858: 4a 61 8b 14 46 0f 44 ec 3a 0e
	vldb  x7, [p1], #0x40; vextbcst.128  x1, x1, #0x3; vmac.f dm0, dm0, x5, x0, r2	// 0862: 4a 01 0a 10 46 0f 8c e8 3b 02
	vextbcstshfl.64  x3, x3, r25, r29; vmac.f dm2, dm1, x10, x8, r2	// 086c: 62 01 35 12 66 73 9e 01
	vmac.f dm1, dm3, x10, x1, r2	// 0874: 48 21 74 11
	vmac.f dm4, dm4, x3, x8, r2	// 0878: 48 01 87 14
	vshuffle x10, x8, x8, r1; vmac.f dm0, dm0, x3, x1, r2	// 087c: 62 21 06 10 66 04 44 05
	vshuffle x3, x1, x1, r1	// 0884: 78 84 88 19
	vextbcstshfl.64  x9, x10, r20, r29	// 0888: 78 33 d5 1c
	vextbcst.128  x11, x5, #0x0	// 088c: 58 03 ac 1d
	vextbcst.128  x0, x7, #0x0	// 0890: 58 03 3c 18
	vextbcstshfl.64  x2, x3, r20, r29; vmac.f dm2, dm2, x9, x11, r2	// 0894: 62 61 53 12 66 33 1d 01
	vldb  x8, [p7], m0; vextbcstshfl.64  x4, x10, r17, r29; vmac.f dm3, dm1, x9, x0, r2	// 089c: 4a 01 32 13 66 73 54 6a 14 0e
	vldb  x1, [p1], m0; vextbcst.128  x6, x5, #0x1; vmac.f dm4, dm4, x2, x11, r2	// 08a6: 4a 61 85 14 46 07 2c eb 10 02
	vextbcst.128  x8, x7, #0x1; vmac.f dm0, dm0, x2, x0, r2	// 08b0: 62 01 04 10 46 07 3c 04
	vextbcstshfl.64  x1, x3, r17, r29; vmac.f dm1, dm2, x4, x6, r2	// 08b8: 62 c1 48 11 66 73 9c 00
	vextbcstshfl.64  x9, x10, r21, r29; vmac.f dm3, dm3, x4, x8, r2	// 08c0: 62 01 69 13 66 73 d5 04
	vextbcst.128  x11, x5, #0x2; vmac.f dm4, dm4, x1, x6, r2	// 08c8: 62 c1 82 14 46 0b ac 05
	vextbcst.128  x0, x7, #0x2; vmac.f dm0, dm0, x1, x8, r2	// 08d0: 62 01 03 10 46 0b 3c 00
	vextbcstshfl.64  x4, x3, r21, r29; vmac.f dm1, dm1, x9, x11, r2	// 08d8: 62 61 33 11 66 73 1d 02
	vextbcst.128  x5, x5, #0x3; vmac.f dm3, dm3, x9, x0, r2	// 08e0: 62 01 72 13 46 0f ac 02
	vextbcstshfl.64  x2, x10, r22, r29; vmac.f dm4, dm4, x4, x11, r2	// 08e8: 62 61 89 14 66 b3 55 01
	vextbcst.128  x7, x7, #0x3; vmac.f dm0, dm0, x4, x0, r2	// 08f0: 62 01 08 10 46 0f bc 03
	vextbcstshfl.64  x6, x3, r22, r29; vmac.f dm1, dm1, x2, x5, r2	// 08f8: 62 a1 24 11 66 b3 1d 03
	vextbcstshfl.64  x9, x10, r23, r29; vmac.f dm3, dm3, x2, x7, r2	// 0900: 62 e1 64 13 66 f3 d5 04
	vextbcst.128  x11, x8, #0x0; vmac.f dm4, dm4, x6, x5, r2	// 0908: 62 a1 8c 14 46 03 c4 05
	vextbcst.128  x0, x1, #0x0; vmac.f dm0, dm0, x6, x7, r2	// 0910: 62 e1 0c 10 46 03 0c 00
	vextbcstshfl.64  x5, x3, r23, r29; vmac.f dm1, dm1, x9, x11, r2	// 0918: 62 61 33 11 66 f3 9d 02
	vextbcstshfl.64  x2, x10, r24, r29; vmac.f dm3, dm3, x9, x0, r2	// 0920: 62 01 72 13 66 33 56 01
	vextbcst.128  x7, x8, #0x1; vmac.f dm4, dm4, x5, x11, r2	// 0928: 62 61 8b 14 46 07 c4 03
	vextbcst.128  x4, x1, #0x1; vmac.f dm0, dm0, x5, x0, r2	// 0930: 62 01 0a 10 46 07 0c 02
	vextbcstshfl.64  x6, x3, r24, r29; vmac.f dm1, dm1, x2, x7, r2	// 0938: 62 e1 24 11 66 33 1e 03
	vextbcstshfl.64  x9, x10, r4, r29; vmac.f dm3, dm3, x2, x4, r2	// 0940: 62 81 64 13 66 33 d1 04
	vextbcst.128  x11, x8, #0x2; vmac.f dm4, dm4, x6, x7, r2	// 0948: 62 e1 8c 14 46 0b c4 05
	nopa; nopb; nops; nopx; vextbcst.128  x0, x1, #0x2; vmac.f dm0, dm0, x6, x4, r2	// 0950: 0b 64 80 a8 05 06 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; add r27, r27, #0x2; vextbcstshfl.64  x5, x3, r4, r29; vmac.f dm1, dm1, x9, x11, r2	// 0960: 0b 9b 89 b8 99 4c 59 b0 37 5b 01 20 00 f0 2c 00
	nopa; nopb; ltu  r28, r27, r4; vextbcstshfl.64  x10, x10, r25, r29; vmac.f dm3, dm3, x9, x0, r2	// 0970: 4e 01 72 13 37 67 d5 4c f8 26 00 f0 2c 00
	add  r26, r26, r3; vextbcst.128  x8, x8, #0x3; vmac.f dm4, dm4, x5, x11, r2	// 097e: 5a 61 8b 14 f5 40 c4 30 b4 06
	vextbcst.128  x1, x1, #0x3; vmac.f dm0, dm0, x5, x0, r2	// 0988: 62 01 0a 10 46 0f 8c 00
	vextbcstshfl.64  x3, x3, r25, r29; vmac.f dm2, dm1, x10, x8, r2	// 0990: 62 01 35 12 66 73 9e 01
	vmac.f dm1, dm3, x10, x1, r2	// 0998: 48 21 74 11
	vmac.f dm4, dm4, x3, x8, r2	// 099c: 48 01 87 14
	vmac.f dm0, dm0, x3, x1, r2	// 09a0: 48 21 06 10
	nop	// 09a4: 00 00
	nop	// 09a6: 00 00
	vst.conv.bf16.fp32  cml2, [p3], #0x40	// 09a8: 18 23 1d 0b
	jnz  r28, #0x710	// 09ac: 84 01 40 88 03 e0
	nop	// 09b2: 00 00
	vst.conv.bf16.fp32  cml1, [p3], #0x40	// 09b4: 18 a3 1c 0b
	vst.conv.bf16.fp32  cml4, [p4], #0x40	// 09b8: 18 23 1e 0c
	vst.conv.bf16.fp32  cml0, [p4], #0x40	// 09bc: 18 23 1c 0c
	nop	// 09c0: 00 00
	add r16, r16, #0x2	// 09c2: 18 0b 20 14
	ltu  r26, r16, r6	// 09c6: 98 6c 34 14
	jnz  r26, #0x6d0	// 09ca: 84 01 40 68 03 d0
	nop	// 09d0: 00 00
	nop	// 09d2: 00 00
	nop	// 09d4: 00 00
	nop	// 09d6: 00 00
	add  r7, r7, r5	// 09d8: 98 50 ce 11
	lda  p7, [sp, #-64]; event #1	// 09dc: 2c 00 20 24 73 f8
	lda  p6, [sp, #-60]	// 09e2: 18 19 c7 07
	lda  r9, [sp, #-56]	// 09e6: 18 31 c9 07
	lda  r8, [sp, #-52]	// 09ea: 18 11 cd 07
	ret lr	// 09ee: 18 00 28 10
	nop	// 09f2: 00 00
	nop	// 09f4: 00 00
	nop	// 09f6: 00 00
	paddxm  [sp], #-0x40	// 09f8: c4 01 00 00 f8 ff
	nop	// 09fe: 00 00
	nopa; nopb; nops; movxm ls, #0xa80; nopv	// 0a00: e1 00 00 10 40 7d 00 00 00 5b 01 20 00 f0 2c 00
	mova r1, #0x80; nopb; movxm le, #0xa90	// 0a10: b6 10 48 bd 01 00 00 20 00 00 01 10
	add.nc lc, r1, #0x0	// 0a1c: 18 80 70 1d
	nopa; nopb; nops; nopxm; nopv	// 0a20: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; nopxm; nopv	// 0a30: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; nopxm; nopv	// 0a40: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; nopxm; nopv	// 0a50: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	mova r0, #0x0; nopb; nops; nopxm; nopv	// 0a60: e1 00 00 00 00 00 00 00 00 5b 01 20 00 00 00 00
	mova r1, #0x40; nopb; nops; event #0; vbcst.16  x0, r0; nopv	// 0a70: e1 00 00 78 b9 00 00 80 00 5b 01 20 00 00 01 08
	nopa; nopb; nops; add  r2, r0, r1; mov dj0, r0; nopv	// 0a80: e1 00 00 78 10 40 84 20 00 5b 01 20 00 f0 2c 00
	nopa; nopb; vst  x0, [p0, dj0]; nopx; mov r0, r2; nopv	// 0a90: e1 00 00 78 90 08 00 00 00 13 00 20 00 f0 2c 00
	ret lr	// 0aa0: 18 00 28 10
	nop	// 0aa4: 00 00
	nop	// 0aa6: 00 00
	nop	// 0aa8: 00 00
	nop	// 0aaa: 00 00
	event #1	// 0aac: 18 00 10 12
	nopa; nopb; nops; jl #0x20; nopv	// 0ab0: e1 00 00 40 00 00 04 00 00 5b 01 20 00 f0 2c 00
	nopa; paddxm  [sp], #0x40	// 0ac0: ba 70 00 00 00 02 00 f0 2c 00
	st  p7, [sp, #-64]	// 0aca: 98 9d c3 0f
	st  lr, [sp, #-60]; mov p7, sp	// 0ace: 02 70 f0 b2 03 b0 87 f8
	padda  [p7], #-0x40	// 0ad6: 98 67 fc 07
	mova p0, #0x0; movx r1, #0x0	// 0ada: 2c 02 04 40 03 00
	nopa; nopb; nops; done; nopm; nopv	// 0ae0: e1 00 00 78 a5 01 00 40 00 5b 01 20 00 f0 2c 00
	nopx	// 0af0: 18 00 00 10
	nop	// 0af4: 00 00
	nop	// 0af6: 00 00
	nop	// 0af8: 00 00
	nop	// 0afa: 00 00
	lda  lr, [sp, #-60]	// 0afc: 18 39 c4 07
	nop	// 0b00: 00 00
	nop	// 0b02: 00 00
	nop	// 0b04: 00 00
	nop	// 0b06: 00 00
	nop	// 0b08: 00 00
	lda  p7, [sp, #-64]	// 0b0a: 18 99 c3 07
	ret lr	// 0b0e: 18 00 28 10
	nop	// 0b12: 00 00
	nop	// 0b14: 00 00
	nop	// 0b16: 00 00
	paddxm  [sp], #-0x40	// 0b18: c4 01 00 00 f8 ff
	nop	// 0b1e: 00 00
