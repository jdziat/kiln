// Core program from aie_bf16_512x2048x1024_64x64x64_8c.mlir.prj, listed by amdoss-aie2p-objdump.
// amdoss-aie2p-as reassembles it to the vendor bytes.
.return_align 0
	jl #0x1490	// 0000: 04 01 00 48 0a 00
	movxm sp, #0x70000	// 0006: 44 00 e0 09 07 00
	nop	// 000c: 00 00
	nop	// 000e: 00 00
	nop	// 0010: 00 00
	nop	// 0012: 00 00
	nopa; nopb; nopm; nopv	// 0014: 26 1c 00 00 e2 4a 03 20 00 f0 2c 00
	nopa; nopb; nops; paddxm  [sp], #0x40; nopv	// 0020: e1 00 00 70 00 00 00 02 00 5b 01 20 00 f0 2c 00
	st  r8, [sp, #-40]	// 0030: 98 15 d9 0f
	st  r9, [sp, #-44]	// 0034: 98 35 d5 0f
	st  r10, [sp, #-48]	// 0038: 98 55 d1 0f
	st  r11, [sp, #-52]	// 003c: 98 75 cd 0f
	st  r12, [sp, #-56]	// 0040: 98 95 c9 0f
	st  lr, [sp, #-36]	// 0044: 98 3d dc 0f
	mova r9, #0x1; st  r14, [sp, #-64]; movx r8, #-0x1; mov r27, #0x0	// 0048: 76 58 00 68 eb 87 be d5 c1 07 29 00
	mova r12, #0x0; st  r13, [sp, #-60]; movx r11, #-0x2; mov r10, #0x0	// 0054: 76 58 00 48 c9 b7 be b5 c5 07 0c 00
	mova r0, #0x1; nopb; nops; nopx; mov r14, r27; nopv	// 0060: e1 00 00 78 d0 ce 01 00 00 5b 01 20 00 00 20 00
	nopa; nopb; jl #0x13e0; nops	// 0070: 7e 60 2b 00 08 00 80 4f 00 20 00 f0 2c 00
	nop	// 007e: 00 00
	acq #0x34, r8	// 0080: 18 88 82 16
	nop	// 0084: 00 00
	movxm p0, #0x70d00	// 0086: 44 00 da 00 07 00
	mov r13, r0	// 008c: f8 20 50 1b
	nopa; nopb; nops; acq #0x31, r8; nopm; nopv	// 0090: e1 00 00 78 a5 01 40 14 31 5b 01 20 00 f0 2c 00
	nop	// 00a0: 00 00
	jl #0x1120	// 00a2: 04 01 00 90 08 00
	nop	// 00a8: 00 00
	acq #0x33, r8	// 00aa: 18 88 62 16
	movxm p0, #0x78d00	// 00ae: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 00b4: 44 00 da 42 07 00
	movxm p2, #0x70d00	// 00ba: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 00c0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 00cc: 00 00
	nop	// 00ce: 00 00
	nop	// 00d0: 00 00
	rel #0x32, r9	// 00d2: 18 98 40 16
	nop	// 00d6: 00 00
	nop	// 00d8: 00 00
	nop	// 00da: 00 00
	acq #0x31, r8	// 00dc: 18 88 22 16
	nop	// 00e0: 00 00
	jl #0x1120	// 00e2: 04 01 00 90 08 00
	nop	// 00e8: 00 00
	acq #0x33, r8	// 00ea: 18 88 62 16
	movxm p0, #0x7ad00	// 00ee: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 00f4: 44 00 da 62 07 00
	movxm p2, #0x70d00	// 00fa: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0100: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 010c: 00 00
	nop	// 010e: 00 00
	nop	// 0110: 00 00
	rel #0x32, r9	// 0112: 18 98 40 16
	nop	// 0116: 00 00
	nop	// 0118: 00 00
	nop	// 011a: 00 00
	acq #0x31, r8	// 011c: 18 88 22 16
	nop	// 0120: 00 00
	jl #0x1120	// 0122: 04 01 00 90 08 00
	nop	// 0128: 00 00
	acq #0x33, r8	// 012a: 18 88 62 16
	movxm p0, #0x78d00	// 012e: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 0134: 44 00 da 42 07 00
	movxm p2, #0x70d00	// 013a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0140: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 014c: 00 00
	nop	// 014e: 00 00
	nop	// 0150: 00 00
	rel #0x32, r9	// 0152: 18 98 40 16
	nop	// 0156: 00 00
	nop	// 0158: 00 00
	nop	// 015a: 00 00
	acq #0x31, r8	// 015c: 18 88 22 16
	nop	// 0160: 00 00
	jl #0x1120	// 0162: 04 01 00 90 08 00
	nop	// 0168: 00 00
	acq #0x33, r8	// 016a: 18 88 62 16
	movxm p0, #0x7ad00	// 016e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0174: 44 00 da 62 07 00
	movxm p2, #0x70d00	// 017a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0180: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 018c: 00 00
	nop	// 018e: 00 00
	nop	// 0190: 00 00
	rel #0x32, r9	// 0192: 18 98 40 16
	nop	// 0196: 00 00
	nop	// 0198: 00 00
	nop	// 019a: 00 00
	acq #0x31, r8	// 019c: 18 88 22 16
	nop	// 01a0: 00 00
	jl #0x1120	// 01a2: 04 01 00 90 08 00
	nop	// 01a8: 00 00
	acq #0x33, r8	// 01aa: 18 88 62 16
	movxm p0, #0x78d00	// 01ae: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 01b4: 44 00 da 42 07 00
	movxm p2, #0x70d00	// 01ba: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 01c0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 01cc: 00 00
	nop	// 01ce: 00 00
	nop	// 01d0: 00 00
	rel #0x32, r9	// 01d2: 18 98 40 16
	nop	// 01d6: 00 00
	nop	// 01d8: 00 00
	nop	// 01da: 00 00
	acq #0x31, r8	// 01dc: 18 88 22 16
	nop	// 01e0: 00 00
	jl #0x1120	// 01e2: 04 01 00 90 08 00
	nop	// 01e8: 00 00
	acq #0x33, r8	// 01ea: 18 88 62 16
	movxm p0, #0x7ad00	// 01ee: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 01f4: 44 00 da 62 07 00
	movxm p2, #0x70d00	// 01fa: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0200: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 020c: 00 00
	nop	// 020e: 00 00
	nop	// 0210: 00 00
	rel #0x32, r9	// 0212: 18 98 40 16
	nop	// 0216: 00 00
	nop	// 0218: 00 00
	nop	// 021a: 00 00
	acq #0x31, r8	// 021c: 18 88 22 16
	nop	// 0220: 00 00
	jl #0x1120	// 0222: 04 01 00 90 08 00
	nop	// 0228: 00 00
	acq #0x33, r8	// 022a: 18 88 62 16
	movxm p0, #0x78d00	// 022e: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 0234: 44 00 da 42 07 00
	movxm p2, #0x70d00	// 023a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0240: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 024c: 00 00
	nop	// 024e: 00 00
	nop	// 0250: 00 00
	rel #0x32, r9	// 0252: 18 98 40 16
	nop	// 0256: 00 00
	nop	// 0258: 00 00
	nop	// 025a: 00 00
	acq #0x31, r8	// 025c: 18 88 22 16
	nop	// 0260: 00 00
	jl #0x1120	// 0262: 04 01 00 90 08 00
	nop	// 0268: 00 00
	acq #0x33, r8	// 026a: 18 88 62 16
	movxm p0, #0x7ad00	// 026e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0274: 44 00 da 62 07 00
	movxm p2, #0x70d00	// 027a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0280: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 028c: 00 00
	nop	// 028e: 00 00
	nop	// 0290: 00 00
	rel #0x32, r9	// 0292: 18 98 40 16
	nop	// 0296: 00 00
	nop	// 0298: 00 00
	nop	// 029a: 00 00
	acq #0x31, r8	// 029c: 18 88 22 16
	nop	// 02a0: 00 00
	jl #0x1120	// 02a2: 04 01 00 90 08 00
	nop	// 02a8: 00 00
	acq #0x33, r8	// 02aa: 18 88 62 16
	movxm p0, #0x78d00	// 02ae: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 02b4: 44 00 da 42 07 00
	movxm p2, #0x70d00	// 02ba: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 02c0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 02cc: 00 00
	nop	// 02ce: 00 00
	nop	// 02d0: 00 00
	rel #0x32, r9	// 02d2: 18 98 40 16
	nop	// 02d6: 00 00
	nop	// 02d8: 00 00
	nop	// 02da: 00 00
	acq #0x31, r8	// 02dc: 18 88 22 16
	nop	// 02e0: 00 00
	jl #0x1120	// 02e2: 04 01 00 90 08 00
	nop	// 02e8: 00 00
	acq #0x33, r8	// 02ea: 18 88 62 16
	movxm p0, #0x7ad00	// 02ee: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 02f4: 44 00 da 62 07 00
	movxm p2, #0x70d00	// 02fa: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0300: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 030c: 00 00
	nop	// 030e: 00 00
	nop	// 0310: 00 00
	rel #0x32, r9	// 0312: 18 98 40 16
	nop	// 0316: 00 00
	nop	// 0318: 00 00
	nop	// 031a: 00 00
	acq #0x31, r8	// 031c: 18 88 22 16
	nop	// 0320: 00 00
	jl #0x1120	// 0322: 04 01 00 90 08 00
	nop	// 0328: 00 00
	acq #0x33, r8	// 032a: 18 88 62 16
	movxm p0, #0x78d00	// 032e: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 0334: 44 00 da 42 07 00
	movxm p2, #0x70d00	// 033a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0340: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 034c: 00 00
	nop	// 034e: 00 00
	nop	// 0350: 00 00
	rel #0x32, r9	// 0352: 18 98 40 16
	nop	// 0356: 00 00
	nop	// 0358: 00 00
	nop	// 035a: 00 00
	acq #0x31, r8	// 035c: 18 88 22 16
	nop	// 0360: 00 00
	jl #0x1120	// 0362: 04 01 00 90 08 00
	nop	// 0368: 00 00
	acq #0x33, r8	// 036a: 18 88 62 16
	movxm p0, #0x7ad00	// 036e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0374: 44 00 da 62 07 00
	movxm p2, #0x70d00	// 037a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0380: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 038c: 00 00
	nop	// 038e: 00 00
	nop	// 0390: 00 00
	rel #0x32, r9	// 0392: 18 98 40 16
	nop	// 0396: 00 00
	nop	// 0398: 00 00
	nop	// 039a: 00 00
	acq #0x31, r8	// 039c: 18 88 22 16
	nop	// 03a0: 00 00
	jl #0x1120	// 03a2: 04 01 00 90 08 00
	nop	// 03a8: 00 00
	acq #0x33, r8	// 03aa: 18 88 62 16
	movxm p0, #0x78d00	// 03ae: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 03b4: 44 00 da 42 07 00
	movxm p2, #0x70d00	// 03ba: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 03c0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 03cc: 00 00
	nop	// 03ce: 00 00
	nop	// 03d0: 00 00
	rel #0x32, r9	// 03d2: 18 98 40 16
	nop	// 03d6: 00 00
	nop	// 03d8: 00 00
	nop	// 03da: 00 00
	acq #0x31, r8	// 03dc: 18 88 22 16
	nop	// 03e0: 00 00
	jl #0x1120	// 03e2: 04 01 00 90 08 00
	nop	// 03e8: 00 00
	acq #0x33, r8	// 03ea: 18 88 62 16
	movxm p0, #0x7ad00	// 03ee: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 03f4: 44 00 da 62 07 00
	movxm p2, #0x70d00	// 03fa: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0400: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 040c: 00 00
	nop	// 040e: 00 00
	nop	// 0410: 00 00
	rel #0x32, r9	// 0412: 18 98 40 16
	nop	// 0416: 00 00
	nop	// 0418: 00 00
	nop	// 041a: 00 00
	acq #0x31, r8	// 041c: 18 88 22 16
	nop	// 0420: 00 00
	jl #0x1120	// 0422: 04 01 00 90 08 00
	nop	// 0428: 00 00
	acq #0x33, r8	// 042a: 18 88 62 16
	movxm p0, #0x78d00	// 042e: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 0434: 44 00 da 42 07 00
	movxm p2, #0x70d00	// 043a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0440: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 044c: 00 00
	nop	// 044e: 00 00
	nop	// 0450: 00 00
	rel #0x32, r9	// 0452: 18 98 40 16
	nop	// 0456: 00 00
	nop	// 0458: 00 00
	nop	// 045a: 00 00
	acq #0x31, r8	// 045c: 18 88 22 16
	nop	// 0460: 00 00
	jl #0x1120	// 0462: 04 01 00 90 08 00
	nop	// 0468: 00 00
	acq #0x33, r8	// 046a: 18 88 62 16
	movxm p0, #0x7ad00	// 046e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0474: 44 00 da 62 07 00
	movxm p2, #0x70d00	// 047a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0480: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 048c: 00 00
	nop	// 048e: 00 00
	nop	// 0490: 00 00
	rel #0x32, r9	// 0492: 18 98 40 16
	nop	// 0496: 00 00
	nop	// 0498: 00 00
	nop	// 049a: 00 00
	acq #0x31, r8	// 049c: 18 88 22 16
	nop	// 04a0: 00 00
	jl #0x1120	// 04a2: 04 01 00 90 08 00
	nop	// 04a8: 00 00
	acq #0x33, r8	// 04aa: 18 88 62 16
	movxm p0, #0x78d00	// 04ae: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 04b4: 44 00 da 42 07 00
	movxm p2, #0x70d00	// 04ba: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 04c0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 04cc: 00 00
	nop	// 04ce: 00 00
	nop	// 04d0: 00 00
	rel #0x32, r9	// 04d2: 18 98 40 16
	nop	// 04d6: 00 00
	nop	// 04d8: 00 00
	nop	// 04da: 00 00
	acq #0x31, r8	// 04dc: 18 88 22 16
	nop	// 04e0: 00 00
	jl #0x1120	// 04e2: 04 01 00 90 08 00
	nop	// 04e8: 00 00
	acq #0x33, r8	// 04ea: 18 88 62 16
	movxm p0, #0x7ad00	// 04ee: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 04f4: 44 00 da 62 07 00
	movxm p2, #0x70d00	// 04fa: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0500: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 050c: 00 00
	nop	// 050e: 00 00
	nop	// 0510: 00 00
	rel #0x32, r9	// 0512: 18 98 40 16
	nop	// 0516: 00 00
	nop	// 0518: 00 00
	nop	// 051a: 00 00
	acq #0x31, r8	// 051c: 18 88 22 16
	nop	// 0520: 00 00
	jl #0x1120	// 0522: 04 01 00 90 08 00
	nop	// 0528: 00 00
	acq #0x33, r8	// 052a: 18 88 62 16
	movxm p0, #0x78d00	// 052e: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 0534: 44 00 da 42 07 00
	movxm p2, #0x70d00	// 053a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0540: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 054c: 00 00
	nop	// 054e: 00 00
	nop	// 0550: 00 00
	rel #0x32, r9	// 0552: 18 98 40 16
	nop	// 0556: 00 00
	nop	// 0558: 00 00
	nop	// 055a: 00 00
	acq #0x31, r8	// 055c: 18 88 22 16
	nop	// 0560: 00 00
	jl #0x1120	// 0562: 04 01 00 90 08 00
	nop	// 0568: 00 00
	acq #0x33, r8	// 056a: 18 88 62 16
	movxm p0, #0x7ad00	// 056e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0574: 44 00 da 62 07 00
	movxm p2, #0x70d00	// 057a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0580: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 058c: 00 00
	nop	// 058e: 00 00
	nop	// 0590: 00 00
	rel #0x32, r9	// 0592: 18 98 40 16
	nop	// 0596: 00 00
	nop	// 0598: 00 00
	nop	// 059a: 00 00
	acq #0x31, r8	// 059c: 18 88 22 16
	nop	// 05a0: 00 00
	jl #0x1120	// 05a2: 04 01 00 90 08 00
	nop	// 05a8: 00 00
	acq #0x33, r8	// 05aa: 18 88 62 16
	movxm p0, #0x78d00	// 05ae: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 05b4: 44 00 da 42 07 00
	movxm p2, #0x70d00	// 05ba: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 05c0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 05cc: 00 00
	nop	// 05ce: 00 00
	nop	// 05d0: 00 00
	rel #0x32, r9	// 05d2: 18 98 40 16
	nop	// 05d6: 00 00
	nop	// 05d8: 00 00
	nop	// 05da: 00 00
	acq #0x31, r8	// 05dc: 18 88 22 16
	nop	// 05e0: 00 00
	jl #0x1120	// 05e2: 04 01 00 90 08 00
	nop	// 05e8: 00 00
	acq #0x33, r8	// 05ea: 18 88 62 16
	movxm p0, #0x7ad00	// 05ee: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 05f4: 44 00 da 62 07 00
	movxm p2, #0x70d00	// 05fa: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0600: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 060c: 00 00
	nop	// 060e: 00 00
	nop	// 0610: 00 00
	rel #0x32, r9	// 0612: 18 98 40 16
	nop	// 0616: 00 00
	nop	// 0618: 00 00
	nop	// 061a: 00 00
	acq #0x31, r8	// 061c: 18 88 22 16
	nop	// 0620: 00 00
	jl #0x1120	// 0622: 04 01 00 90 08 00
	nop	// 0628: 00 00
	acq #0x33, r8	// 062a: 18 88 62 16
	movxm p0, #0x78d00	// 062e: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 0634: 44 00 da 42 07 00
	movxm p2, #0x70d00	// 063a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0640: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 064c: 00 00
	nop	// 064e: 00 00
	nop	// 0650: 00 00
	rel #0x32, r9	// 0652: 18 98 40 16
	nop	// 0656: 00 00
	nop	// 0658: 00 00
	nop	// 065a: 00 00
	acq #0x31, r8	// 065c: 18 88 22 16
	nop	// 0660: 00 00
	jl #0x1120	// 0662: 04 01 00 90 08 00
	nop	// 0668: 00 00
	acq #0x33, r8	// 066a: 18 88 62 16
	movxm p0, #0x7ad00	// 066e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0674: 44 00 da 62 07 00
	movxm p2, #0x70d00	// 067a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0680: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 068c: 00 00
	nop	// 068e: 00 00
	nop	// 0690: 00 00
	rel #0x32, r9	// 0692: 18 98 40 16
	nop	// 0696: 00 00
	nop	// 0698: 00 00
	nop	// 069a: 00 00
	acq #0x31, r8	// 069c: 18 88 22 16
	nop	// 06a0: 00 00
	jl #0x1120	// 06a2: 04 01 00 90 08 00
	nop	// 06a8: 00 00
	acq #0x33, r8	// 06aa: 18 88 62 16
	movxm p0, #0x78d00	// 06ae: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 06b4: 44 00 da 42 07 00
	movxm p2, #0x70d00	// 06ba: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 06c0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 06cc: 00 00
	nop	// 06ce: 00 00
	nop	// 06d0: 00 00
	rel #0x32, r9	// 06d2: 18 98 40 16
	nop	// 06d6: 00 00
	nop	// 06d8: 00 00
	nop	// 06da: 00 00
	acq #0x31, r8	// 06dc: 18 88 22 16
	nop	// 06e0: 00 00
	jl #0x1120	// 06e2: 04 01 00 90 08 00
	nop	// 06e8: 00 00
	acq #0x33, r8	// 06ea: 18 88 62 16
	movxm p0, #0x7ad00	// 06ee: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 06f4: 44 00 da 62 07 00
	movxm p2, #0x70d00	// 06fa: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0700: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 070c: 00 00
	nop	// 070e: 00 00
	nop	// 0710: 00 00
	rel #0x32, r9	// 0712: 18 98 40 16
	nop	// 0716: 00 00
	nop	// 0718: 00 00
	nop	// 071a: 00 00
	acq #0x31, r8	// 071c: 18 88 22 16
	nop	// 0720: 00 00
	jl #0x1120	// 0722: 04 01 00 90 08 00
	nop	// 0728: 00 00
	acq #0x33, r8	// 072a: 18 88 62 16
	movxm p0, #0x78d00	// 072e: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 0734: 44 00 da 42 07 00
	movxm p2, #0x70d00	// 073a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0740: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 074c: 00 00
	nop	// 074e: 00 00
	nop	// 0750: 00 00
	rel #0x32, r9	// 0752: 18 98 40 16
	nop	// 0756: 00 00
	nop	// 0758: 00 00
	nop	// 075a: 00 00
	acq #0x31, r8	// 075c: 18 88 22 16
	nop	// 0760: 00 00
	jl #0x1120	// 0762: 04 01 00 90 08 00
	nop	// 0768: 00 00
	acq #0x33, r8	// 076a: 18 88 62 16
	movxm p0, #0x7ad00	// 076e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0774: 44 00 da 62 07 00
	movxm p2, #0x70d00	// 077a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0780: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 078c: 00 00
	nop	// 078e: 00 00
	nop	// 0790: 00 00
	rel #0x32, r9	// 0792: 18 98 40 16
	nop	// 0796: 00 00
	nop	// 0798: 00 00
	nop	// 079a: 00 00
	acq #0x31, r8	// 079c: 18 88 22 16
	nop	// 07a0: 00 00
	jl #0x1120	// 07a2: 04 01 00 90 08 00
	nop	// 07a8: 00 00
	acq #0x33, r8	// 07aa: 18 88 62 16
	movxm p0, #0x78d00	// 07ae: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 07b4: 44 00 da 42 07 00
	movxm p2, #0x70d00	// 07ba: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 07c0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 07cc: 00 00
	nop	// 07ce: 00 00
	nop	// 07d0: 00 00
	rel #0x32, r9	// 07d2: 18 98 40 16
	nop	// 07d6: 00 00
	nop	// 07d8: 00 00
	nop	// 07da: 00 00
	acq #0x31, r8	// 07dc: 18 88 22 16
	nop	// 07e0: 00 00
	jl #0x1120	// 07e2: 04 01 00 90 08 00
	nop	// 07e8: 00 00
	acq #0x33, r8	// 07ea: 18 88 62 16
	movxm p0, #0x7ad00	// 07ee: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 07f4: 44 00 da 62 07 00
	movxm p2, #0x70d00	// 07fa: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0800: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 080c: 00 00
	nop	// 080e: 00 00
	nop	// 0810: 00 00
	rel #0x32, r9	// 0812: 18 98 40 16
	nop	// 0816: 00 00
	nop	// 0818: 00 00
	nop	// 081a: 00 00
	acq #0x31, r8	// 081c: 18 88 22 16
	nop	// 0820: 00 00
	jl #0x1120	// 0822: 04 01 00 90 08 00
	nop	// 0828: 00 00
	acq #0x33, r8	// 082a: 18 88 62 16
	movxm p0, #0x78d00	// 082e: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 0834: 44 00 da 42 07 00
	movxm p2, #0x70d00	// 083a: 44 00 da 04 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0840: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 084c: 00 00
	nop	// 084e: 00 00
	nop	// 0850: 00 00
	rel #0x32, r9	// 0852: 18 98 40 16
	nop	// 0856: 00 00
	nop	// 0858: 00 00
	nop	// 085a: 00 00
	acq #0x31, r8	// 085c: 18 88 22 16
	nop	// 0860: 00 00
	jl #0x1120	// 0862: 04 01 00 90 08 00
	nop	// 0868: 00 00
	acq #0x33, r8	// 086a: 18 88 62 16
	movxm p0, #0x7ad00	// 086e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0874: 44 00 da 62 07 00
	movxm p2, #0x70d00	// 087a: 44 00 da 04 07 00
	rel #0x30, r9	// 0880: 18 98 00 16
	nop	// 0884: 00 00
	nop	// 0886: 00 00
	nop	// 0888: 00 00
	rel #0x32, r9	// 088a: 18 98 40 16
	nop	// 088e: 00 00
	nop	// 0890: 00 00
	nop	// 0892: 00 00
	rel #0x35, r9	// 0894: 18 98 a0 16
	nop	// 0898: 00 00
	jl #0x13e0	// 089a: 04 01 00 f0 09 00
	nop	// 08a0: 00 00
	acq #0x34, r8	// 08a2: 18 88 82 16
	nop	// 08a6: 00 00
	nop	// 08a8: 00 00
	movxm p0, #0x72d00	// 08aa: 44 00 da 20 07 00
	nopa; nopb; nops; acq #0x31, r8; nopm; nopv	// 08b0: e1 00 00 78 a5 01 40 14 31 5b 01 20 00 f0 2c 00
	nop	// 08c0: 00 00
	jl #0x1120	// 08c2: 04 01 00 90 08 00
	nop	// 08c8: 00 00
	acq #0x33, r8	// 08ca: 18 88 62 16
	movxm p0, #0x78d00	// 08ce: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 08d4: 44 00 da 42 07 00
	movxm p2, #0x72d00	// 08da: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 08e0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 08ec: 00 00
	nop	// 08ee: 00 00
	nop	// 08f0: 00 00
	rel #0x32, r9	// 08f2: 18 98 40 16
	nop	// 08f6: 00 00
	nop	// 08f8: 00 00
	nop	// 08fa: 00 00
	acq #0x31, r8	// 08fc: 18 88 22 16
	nop	// 0900: 00 00
	jl #0x1120	// 0902: 04 01 00 90 08 00
	nop	// 0908: 00 00
	acq #0x33, r8	// 090a: 18 88 62 16
	movxm p0, #0x7ad00	// 090e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0914: 44 00 da 62 07 00
	movxm p2, #0x72d00	// 091a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0920: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 092c: 00 00
	nop	// 092e: 00 00
	nop	// 0930: 00 00
	rel #0x32, r9	// 0932: 18 98 40 16
	nop	// 0936: 00 00
	nop	// 0938: 00 00
	nop	// 093a: 00 00
	acq #0x31, r8	// 093c: 18 88 22 16
	nop	// 0940: 00 00
	jl #0x1120	// 0942: 04 01 00 90 08 00
	nop	// 0948: 00 00
	acq #0x33, r8	// 094a: 18 88 62 16
	movxm p0, #0x78d00	// 094e: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 0954: 44 00 da 42 07 00
	movxm p2, #0x72d00	// 095a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0960: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 096c: 00 00
	nop	// 096e: 00 00
	nop	// 0970: 00 00
	rel #0x32, r9	// 0972: 18 98 40 16
	nop	// 0976: 00 00
	nop	// 0978: 00 00
	nop	// 097a: 00 00
	acq #0x31, r8	// 097c: 18 88 22 16
	nop	// 0980: 00 00
	jl #0x1120	// 0982: 04 01 00 90 08 00
	nop	// 0988: 00 00
	acq #0x33, r8	// 098a: 18 88 62 16
	movxm p0, #0x7ad00	// 098e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0994: 44 00 da 62 07 00
	movxm p2, #0x72d00	// 099a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 09a0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 09ac: 00 00
	nop	// 09ae: 00 00
	nop	// 09b0: 00 00
	rel #0x32, r9	// 09b2: 18 98 40 16
	nop	// 09b6: 00 00
	nop	// 09b8: 00 00
	nop	// 09ba: 00 00
	acq #0x31, r8	// 09bc: 18 88 22 16
	nop	// 09c0: 00 00
	jl #0x1120	// 09c2: 04 01 00 90 08 00
	nop	// 09c8: 00 00
	acq #0x33, r8	// 09ca: 18 88 62 16
	movxm p0, #0x78d00	// 09ce: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 09d4: 44 00 da 42 07 00
	movxm p2, #0x72d00	// 09da: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 09e0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 09ec: 00 00
	nop	// 09ee: 00 00
	nop	// 09f0: 00 00
	rel #0x32, r9	// 09f2: 18 98 40 16
	nop	// 09f6: 00 00
	nop	// 09f8: 00 00
	nop	// 09fa: 00 00
	acq #0x31, r8	// 09fc: 18 88 22 16
	nop	// 0a00: 00 00
	jl #0x1120	// 0a02: 04 01 00 90 08 00
	nop	// 0a08: 00 00
	acq #0x33, r8	// 0a0a: 18 88 62 16
	movxm p0, #0x7ad00	// 0a0e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0a14: 44 00 da 62 07 00
	movxm p2, #0x72d00	// 0a1a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0a20: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0a2c: 00 00
	nop	// 0a2e: 00 00
	nop	// 0a30: 00 00
	rel #0x32, r9	// 0a32: 18 98 40 16
	nop	// 0a36: 00 00
	nop	// 0a38: 00 00
	nop	// 0a3a: 00 00
	acq #0x31, r8	// 0a3c: 18 88 22 16
	nop	// 0a40: 00 00
	jl #0x1120	// 0a42: 04 01 00 90 08 00
	nop	// 0a48: 00 00
	acq #0x33, r8	// 0a4a: 18 88 62 16
	movxm p0, #0x78d00	// 0a4e: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 0a54: 44 00 da 42 07 00
	movxm p2, #0x72d00	// 0a5a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0a60: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0a6c: 00 00
	nop	// 0a6e: 00 00
	nop	// 0a70: 00 00
	rel #0x32, r9	// 0a72: 18 98 40 16
	nop	// 0a76: 00 00
	nop	// 0a78: 00 00
	nop	// 0a7a: 00 00
	acq #0x31, r8	// 0a7c: 18 88 22 16
	nop	// 0a80: 00 00
	jl #0x1120	// 0a82: 04 01 00 90 08 00
	nop	// 0a88: 00 00
	acq #0x33, r8	// 0a8a: 18 88 62 16
	movxm p0, #0x7ad00	// 0a8e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0a94: 44 00 da 62 07 00
	movxm p2, #0x72d00	// 0a9a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0aa0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0aac: 00 00
	nop	// 0aae: 00 00
	nop	// 0ab0: 00 00
	rel #0x32, r9	// 0ab2: 18 98 40 16
	nop	// 0ab6: 00 00
	nop	// 0ab8: 00 00
	nop	// 0aba: 00 00
	acq #0x31, r8	// 0abc: 18 88 22 16
	nop	// 0ac0: 00 00
	jl #0x1120	// 0ac2: 04 01 00 90 08 00
	nop	// 0ac8: 00 00
	acq #0x33, r8	// 0aca: 18 88 62 16
	movxm p0, #0x78d00	// 0ace: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 0ad4: 44 00 da 42 07 00
	movxm p2, #0x72d00	// 0ada: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0ae0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0aec: 00 00
	nop	// 0aee: 00 00
	nop	// 0af0: 00 00
	rel #0x32, r9	// 0af2: 18 98 40 16
	nop	// 0af6: 00 00
	nop	// 0af8: 00 00
	nop	// 0afa: 00 00
	acq #0x31, r8	// 0afc: 18 88 22 16
	nop	// 0b00: 00 00
	jl #0x1120	// 0b02: 04 01 00 90 08 00
	nop	// 0b08: 00 00
	acq #0x33, r8	// 0b0a: 18 88 62 16
	movxm p0, #0x7ad00	// 0b0e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0b14: 44 00 da 62 07 00
	movxm p2, #0x72d00	// 0b1a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0b20: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0b2c: 00 00
	nop	// 0b2e: 00 00
	nop	// 0b30: 00 00
	rel #0x32, r9	// 0b32: 18 98 40 16
	nop	// 0b36: 00 00
	nop	// 0b38: 00 00
	nop	// 0b3a: 00 00
	acq #0x31, r8	// 0b3c: 18 88 22 16
	nop	// 0b40: 00 00
	jl #0x1120	// 0b42: 04 01 00 90 08 00
	nop	// 0b48: 00 00
	acq #0x33, r8	// 0b4a: 18 88 62 16
	movxm p0, #0x78d00	// 0b4e: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 0b54: 44 00 da 42 07 00
	movxm p2, #0x72d00	// 0b5a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0b60: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0b6c: 00 00
	nop	// 0b6e: 00 00
	nop	// 0b70: 00 00
	rel #0x32, r9	// 0b72: 18 98 40 16
	nop	// 0b76: 00 00
	nop	// 0b78: 00 00
	nop	// 0b7a: 00 00
	acq #0x31, r8	// 0b7c: 18 88 22 16
	nop	// 0b80: 00 00
	jl #0x1120	// 0b82: 04 01 00 90 08 00
	nop	// 0b88: 00 00
	acq #0x33, r8	// 0b8a: 18 88 62 16
	movxm p0, #0x7ad00	// 0b8e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0b94: 44 00 da 62 07 00
	movxm p2, #0x72d00	// 0b9a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0ba0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0bac: 00 00
	nop	// 0bae: 00 00
	nop	// 0bb0: 00 00
	rel #0x32, r9	// 0bb2: 18 98 40 16
	nop	// 0bb6: 00 00
	nop	// 0bb8: 00 00
	nop	// 0bba: 00 00
	acq #0x31, r8	// 0bbc: 18 88 22 16
	nop	// 0bc0: 00 00
	jl #0x1120	// 0bc2: 04 01 00 90 08 00
	nop	// 0bc8: 00 00
	acq #0x33, r8	// 0bca: 18 88 62 16
	movxm p0, #0x78d00	// 0bce: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 0bd4: 44 00 da 42 07 00
	movxm p2, #0x72d00	// 0bda: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0be0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0bec: 00 00
	nop	// 0bee: 00 00
	nop	// 0bf0: 00 00
	rel #0x32, r9	// 0bf2: 18 98 40 16
	nop	// 0bf6: 00 00
	nop	// 0bf8: 00 00
	nop	// 0bfa: 00 00
	acq #0x31, r8	// 0bfc: 18 88 22 16
	nop	// 0c00: 00 00
	jl #0x1120	// 0c02: 04 01 00 90 08 00
	nop	// 0c08: 00 00
	acq #0x33, r8	// 0c0a: 18 88 62 16
	movxm p0, #0x7ad00	// 0c0e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0c14: 44 00 da 62 07 00
	movxm p2, #0x72d00	// 0c1a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0c20: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0c2c: 00 00
	nop	// 0c2e: 00 00
	nop	// 0c30: 00 00
	rel #0x32, r9	// 0c32: 18 98 40 16
	nop	// 0c36: 00 00
	nop	// 0c38: 00 00
	nop	// 0c3a: 00 00
	acq #0x31, r8	// 0c3c: 18 88 22 16
	nop	// 0c40: 00 00
	jl #0x1120	// 0c42: 04 01 00 90 08 00
	nop	// 0c48: 00 00
	acq #0x33, r8	// 0c4a: 18 88 62 16
	movxm p0, #0x78d00	// 0c4e: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 0c54: 44 00 da 42 07 00
	movxm p2, #0x72d00	// 0c5a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0c60: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0c6c: 00 00
	nop	// 0c6e: 00 00
	nop	// 0c70: 00 00
	rel #0x32, r9	// 0c72: 18 98 40 16
	nop	// 0c76: 00 00
	nop	// 0c78: 00 00
	nop	// 0c7a: 00 00
	acq #0x31, r8	// 0c7c: 18 88 22 16
	nop	// 0c80: 00 00
	jl #0x1120	// 0c82: 04 01 00 90 08 00
	nop	// 0c88: 00 00
	acq #0x33, r8	// 0c8a: 18 88 62 16
	movxm p0, #0x7ad00	// 0c8e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0c94: 44 00 da 62 07 00
	movxm p2, #0x72d00	// 0c9a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0ca0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0cac: 00 00
	nop	// 0cae: 00 00
	nop	// 0cb0: 00 00
	rel #0x32, r9	// 0cb2: 18 98 40 16
	nop	// 0cb6: 00 00
	nop	// 0cb8: 00 00
	nop	// 0cba: 00 00
	acq #0x31, r8	// 0cbc: 18 88 22 16
	nop	// 0cc0: 00 00
	jl #0x1120	// 0cc2: 04 01 00 90 08 00
	nop	// 0cc8: 00 00
	acq #0x33, r8	// 0cca: 18 88 62 16
	movxm p0, #0x78d00	// 0cce: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 0cd4: 44 00 da 42 07 00
	movxm p2, #0x72d00	// 0cda: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0ce0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0cec: 00 00
	nop	// 0cee: 00 00
	nop	// 0cf0: 00 00
	rel #0x32, r9	// 0cf2: 18 98 40 16
	nop	// 0cf6: 00 00
	nop	// 0cf8: 00 00
	nop	// 0cfa: 00 00
	acq #0x31, r8	// 0cfc: 18 88 22 16
	nop	// 0d00: 00 00
	jl #0x1120	// 0d02: 04 01 00 90 08 00
	nop	// 0d08: 00 00
	acq #0x33, r8	// 0d0a: 18 88 62 16
	movxm p0, #0x7ad00	// 0d0e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0d14: 44 00 da 62 07 00
	movxm p2, #0x72d00	// 0d1a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0d20: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0d2c: 00 00
	nop	// 0d2e: 00 00
	nop	// 0d30: 00 00
	rel #0x32, r9	// 0d32: 18 98 40 16
	nop	// 0d36: 00 00
	nop	// 0d38: 00 00
	nop	// 0d3a: 00 00
	acq #0x31, r8	// 0d3c: 18 88 22 16
	nop	// 0d40: 00 00
	jl #0x1120	// 0d42: 04 01 00 90 08 00
	nop	// 0d48: 00 00
	acq #0x33, r8	// 0d4a: 18 88 62 16
	movxm p0, #0x78d00	// 0d4e: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 0d54: 44 00 da 42 07 00
	movxm p2, #0x72d00	// 0d5a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0d60: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0d6c: 00 00
	nop	// 0d6e: 00 00
	nop	// 0d70: 00 00
	rel #0x32, r9	// 0d72: 18 98 40 16
	nop	// 0d76: 00 00
	nop	// 0d78: 00 00
	nop	// 0d7a: 00 00
	acq #0x31, r8	// 0d7c: 18 88 22 16
	nop	// 0d80: 00 00
	jl #0x1120	// 0d82: 04 01 00 90 08 00
	nop	// 0d88: 00 00
	acq #0x33, r8	// 0d8a: 18 88 62 16
	movxm p0, #0x7ad00	// 0d8e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0d94: 44 00 da 62 07 00
	movxm p2, #0x72d00	// 0d9a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0da0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0dac: 00 00
	nop	// 0dae: 00 00
	nop	// 0db0: 00 00
	rel #0x32, r9	// 0db2: 18 98 40 16
	nop	// 0db6: 00 00
	nop	// 0db8: 00 00
	nop	// 0dba: 00 00
	acq #0x31, r8	// 0dbc: 18 88 22 16
	nop	// 0dc0: 00 00
	jl #0x1120	// 0dc2: 04 01 00 90 08 00
	nop	// 0dc8: 00 00
	acq #0x33, r8	// 0dca: 18 88 62 16
	movxm p0, #0x78d00	// 0dce: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 0dd4: 44 00 da 42 07 00
	movxm p2, #0x72d00	// 0dda: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0de0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0dec: 00 00
	nop	// 0dee: 00 00
	nop	// 0df0: 00 00
	rel #0x32, r9	// 0df2: 18 98 40 16
	nop	// 0df6: 00 00
	nop	// 0df8: 00 00
	nop	// 0dfa: 00 00
	acq #0x31, r8	// 0dfc: 18 88 22 16
	nop	// 0e00: 00 00
	jl #0x1120	// 0e02: 04 01 00 90 08 00
	nop	// 0e08: 00 00
	acq #0x33, r8	// 0e0a: 18 88 62 16
	movxm p0, #0x7ad00	// 0e0e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0e14: 44 00 da 62 07 00
	movxm p2, #0x72d00	// 0e1a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0e20: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0e2c: 00 00
	nop	// 0e2e: 00 00
	nop	// 0e30: 00 00
	rel #0x32, r9	// 0e32: 18 98 40 16
	nop	// 0e36: 00 00
	nop	// 0e38: 00 00
	nop	// 0e3a: 00 00
	acq #0x31, r8	// 0e3c: 18 88 22 16
	nop	// 0e40: 00 00
	jl #0x1120	// 0e42: 04 01 00 90 08 00
	nop	// 0e48: 00 00
	acq #0x33, r8	// 0e4a: 18 88 62 16
	movxm p0, #0x78d00	// 0e4e: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 0e54: 44 00 da 42 07 00
	movxm p2, #0x72d00	// 0e5a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0e60: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0e6c: 00 00
	nop	// 0e6e: 00 00
	nop	// 0e70: 00 00
	rel #0x32, r9	// 0e72: 18 98 40 16
	nop	// 0e76: 00 00
	nop	// 0e78: 00 00
	nop	// 0e7a: 00 00
	acq #0x31, r8	// 0e7c: 18 88 22 16
	nop	// 0e80: 00 00
	jl #0x1120	// 0e82: 04 01 00 90 08 00
	nop	// 0e88: 00 00
	acq #0x33, r8	// 0e8a: 18 88 62 16
	movxm p0, #0x7ad00	// 0e8e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0e94: 44 00 da 62 07 00
	movxm p2, #0x72d00	// 0e9a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0ea0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0eac: 00 00
	nop	// 0eae: 00 00
	nop	// 0eb0: 00 00
	rel #0x32, r9	// 0eb2: 18 98 40 16
	nop	// 0eb6: 00 00
	nop	// 0eb8: 00 00
	nop	// 0eba: 00 00
	acq #0x31, r8	// 0ebc: 18 88 22 16
	nop	// 0ec0: 00 00
	jl #0x1120	// 0ec2: 04 01 00 90 08 00
	nop	// 0ec8: 00 00
	acq #0x33, r8	// 0eca: 18 88 62 16
	movxm p0, #0x78d00	// 0ece: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 0ed4: 44 00 da 42 07 00
	movxm p2, #0x72d00	// 0eda: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0ee0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0eec: 00 00
	nop	// 0eee: 00 00
	nop	// 0ef0: 00 00
	rel #0x32, r9	// 0ef2: 18 98 40 16
	nop	// 0ef6: 00 00
	nop	// 0ef8: 00 00
	nop	// 0efa: 00 00
	acq #0x31, r8	// 0efc: 18 88 22 16
	nop	// 0f00: 00 00
	jl #0x1120	// 0f02: 04 01 00 90 08 00
	nop	// 0f08: 00 00
	acq #0x33, r8	// 0f0a: 18 88 62 16
	movxm p0, #0x7ad00	// 0f0e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0f14: 44 00 da 62 07 00
	movxm p2, #0x72d00	// 0f1a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0f20: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0f2c: 00 00
	nop	// 0f2e: 00 00
	nop	// 0f30: 00 00
	rel #0x32, r9	// 0f32: 18 98 40 16
	nop	// 0f36: 00 00
	nop	// 0f38: 00 00
	nop	// 0f3a: 00 00
	acq #0x31, r8	// 0f3c: 18 88 22 16
	nop	// 0f40: 00 00
	jl #0x1120	// 0f42: 04 01 00 90 08 00
	nop	// 0f48: 00 00
	acq #0x33, r8	// 0f4a: 18 88 62 16
	movxm p0, #0x78d00	// 0f4e: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 0f54: 44 00 da 42 07 00
	movxm p2, #0x72d00	// 0f5a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0f60: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0f6c: 00 00
	nop	// 0f6e: 00 00
	nop	// 0f70: 00 00
	rel #0x32, r9	// 0f72: 18 98 40 16
	nop	// 0f76: 00 00
	nop	// 0f78: 00 00
	nop	// 0f7a: 00 00
	acq #0x31, r8	// 0f7c: 18 88 22 16
	nop	// 0f80: 00 00
	jl #0x1120	// 0f82: 04 01 00 90 08 00
	nop	// 0f88: 00 00
	acq #0x33, r8	// 0f8a: 18 88 62 16
	movxm p0, #0x7ad00	// 0f8e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 0f94: 44 00 da 62 07 00
	movxm p2, #0x72d00	// 0f9a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0fa0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0fac: 00 00
	nop	// 0fae: 00 00
	nop	// 0fb0: 00 00
	rel #0x32, r9	// 0fb2: 18 98 40 16
	nop	// 0fb6: 00 00
	nop	// 0fb8: 00 00
	nop	// 0fba: 00 00
	acq #0x31, r8	// 0fbc: 18 88 22 16
	nop	// 0fc0: 00 00
	jl #0x1120	// 0fc2: 04 01 00 90 08 00
	nop	// 0fc8: 00 00
	acq #0x33, r8	// 0fca: 18 88 62 16
	movxm p0, #0x78d00	// 0fce: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 0fd4: 44 00 da 42 07 00
	movxm p2, #0x72d00	// 0fda: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 0fe0: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 0fec: 00 00
	nop	// 0fee: 00 00
	nop	// 0ff0: 00 00
	rel #0x32, r9	// 0ff2: 18 98 40 16
	nop	// 0ff6: 00 00
	nop	// 0ff8: 00 00
	nop	// 0ffa: 00 00
	acq #0x31, r8	// 0ffc: 18 88 22 16
	nop	// 1000: 00 00
	jl #0x1120	// 1002: 04 01 00 90 08 00
	nop	// 1008: 00 00
	acq #0x33, r8	// 100a: 18 88 62 16
	movxm p0, #0x7ad00	// 100e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 1014: 44 00 da 62 07 00
	movxm p2, #0x72d00	// 101a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 1020: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 102c: 00 00
	nop	// 102e: 00 00
	nop	// 1030: 00 00
	rel #0x32, r9	// 1032: 18 98 40 16
	nop	// 1036: 00 00
	nop	// 1038: 00 00
	nop	// 103a: 00 00
	acq #0x31, r8	// 103c: 18 88 22 16
	nop	// 1040: 00 00
	jl #0x1120	// 1042: 04 01 00 90 08 00
	nop	// 1048: 00 00
	acq #0x33, r8	// 104a: 18 88 62 16
	movxm p0, #0x78d00	// 104e: 44 00 da 80 07 00
	movxm p1, #0x74d00	// 1054: 44 00 da 42 07 00
	movxm p2, #0x72d00	// 105a: 44 00 da 24 07 00
	nopa; nopb; rel #0x30, r9; nopm	// 1060: b6 78 a5 01 c0 04 30 20 00 f0 2c 00
	nop	// 106c: 00 00
	nop	// 106e: 00 00
	nop	// 1070: 00 00
	rel #0x32, r9	// 1072: 18 98 40 16
	nop	// 1076: 00 00
	nop	// 1078: 00 00
	nop	// 107a: 00 00
	acq #0x31, r8	// 107c: 18 88 22 16
	nop	// 1080: 00 00
	jl #0x1120	// 1082: 04 01 00 90 08 00
	nop	// 1088: 00 00
	acq #0x33, r8	// 108a: 18 88 62 16
	movxm p0, #0x7ad00	// 108e: 44 00 da a0 07 00
	movxm p1, #0x76d00	// 1094: 44 00 da 62 07 00
	movxm p2, #0x72d00	// 109a: 44 00 da 24 07 00
	nopa; nopb; nops; rel #0x30, r9; nopm; nopv	// 10a0: e1 00 00 78 a5 01 c0 04 30 5b 01 20 00 f0 2c 00
	nop	// 10b0: 00 00
	nop	// 10b2: 00 00
	nop	// 10b4: 00 00
	rel #0x32, r9	// 10b6: 18 98 40 16
	jnz  r13, #0x70	// 10ba: 84 01 40 38 00 68
	nop	// 10c0: 00 00
	nop	// 10c2: 00 00
	nop	// 10c4: 00 00
	rel #0x35, r9	// 10c6: 18 98 a0 16
	mova r0, #0x0	// 10ca: 18 00 00 00
	ltu  r0, r12, r11; mov r27, r14	// 10ce: e4 41 ae 9d 17 60
	sel.eqz  r0, r0, r10, r27	// 10d4: 18 a2 00 10
	jnz  r0, #0x60	// 10d8: 84 01 40 30 00 00
	nop	// 10de: 00 00
	nop	// 10e0: 00 00
	add r12, r12, #0x1	// 10e2: 18 07 18 13
	ltu  r1, r12, r9	// 10e6: 98 9c 02 13
	add  r27, r14, r1	// 10ea: 98 10 b6 13
	lda  r14, [sp, #-64]	// 10ee: 18 d1 c1 07
	lda  lr, [sp, #-36]	// 10f2: 18 39 dc 07
	lda  r13, [sp, #-60]	// 10f6: 18 b1 c5 07
	lda  r12, [sp, #-56]	// 10fa: 18 91 c9 07
	lda  r11, [sp, #-52]	// 10fe: 18 71 cd 07
	lda  r10, [sp, #-48]	// 1102: 18 51 d1 07
	lda  r9, [sp, #-44]	// 1106: 18 31 d5 07
	lda  r8, [sp, #-40]	// 110a: 18 11 d9 07
	ret lr	// 110e: 18 00 28 10
	nop	// 1112: 00 00
	nop	// 1114: 00 00
	nop	// 1116: 00 00
	paddxm  [sp], #-0x40	// 1118: c4 01 00 00 f8 ff
	nop	// 111e: 00 00
	mova r1, #0x34; nopb; nops; movx r0, #0x8; nopm; nopv	// 1120: e1 00 00 78 a5 01 08 01 00 5b 01 20 00 00 81 06
	mova r5, #0x80; nopb; movx r4, #0x30c; mov r2, #0x35; nops	// 1130: 7e 60 2b 00 ab 06 09 31 08 23 00 00 05 10
	mova r16, #0x200; movx r6, #0x6; mov r25, p0	// 113e: ba 78 60 28 cb 60 00 00 10 40
	mova r17, #-0x2; movxm r3, #0x3f80	// 1148: ba 10 c0 6f 0c 00 00 00 d1 ff
	mova r18, #0x1; movxm r7, #0x400	// 1152: ba 10 00 ea 00 00 00 00 32 00
	mova r19, #-0x400; movs p0, p1; paddxm  [sp], #0x40	// 115c: 76 70 00 00 00 02 00 8b 84 00 13 80
	mova m0, #0x3c0; st  p6, [sp, #-60]; movx r20, #-0x80; vbcst.16  x0, r3	// 1168: 76 78 b9 06 08 40 bd 1d c7 87 00 78
	mova r3, #0x3c; st  p7, [sp, #-64]; event #0; vmov x1, x0	// 1174: 76 78 49 50 00 80 80 9d c3 07 83 07
	nopa; nopb; nops; lshl  r21, r16, r18; mov p4, p2; nopv	// 1180: e1 00 00 78 60 32 6e 59 21 5b 01 20 00 f0 2c 00
	nopa; nopb; add  r22, r21, r19; mov m2, r21; movs p1, r25	// 1190: 7e 60 21 33 0f aa a0 30 6d 25 00 f0 2c 00
	padda  [p1], m2; movs p5, r25; mov m1, r22	// 119e: ba 72 90 85 00 0b 99 f5 0c 29
	padda  [p5], m1; movs p3, p2; movx r21, #0x40; mov r27, p1	// 11a8: 76 78 60 69 0b 50 03 8b 88 f3 0c a5
	padda  [p3], m1; paddb  [p4], m2; movx r22, #-0x2; mov r26, p5	// 11b4: b6 78 60 4d cb 67 3f 20 97 f8 0c 65
	nopx; mov p1, p3	// 11c0: e4 81 cd 02 00 00
	vlda.conv.fp32.bf16  cml1, [p1], #0x40	// 11c6: 98 ab 1c 01
	vlda.conv.fp32.bf16  cmh1, [p1], #0x40	// 11ca: 98 eb 1c 01
	vlda.conv.fp32.bf16  cml0, [p1, #0x0]	// 11ce: 98 2b 04 01
	vlda.conv.fp32.bf16  cmh0, [p1, #0x40]; mov p1, p4	// 11d2: d4 81 d1 72 8d 22
	vlda.conv.fp32.bf16  cml4, [p1], #0x40	// 11d8: 98 2b 1e 01
	vlda.conv.fp32.bf16  cmh4, [p1], #0x40	// 11dc: 98 6b 1e 01
	vlda.conv.fp32.bf16  cml3, [p1, #0x0]	// 11e0: 98 ab 05 01
	vlda.conv.fp32.bf16  cmh3, [p1, #0x40]; lshl  r23, r21, r18	// 11e4: 2c 5b de 7a bd 22
	add  r24, r23, r20	// 11ea: 98 40 f1 15
	movs p7, p0; mov m1, r24	// 11ee: 02 70 10 86 00 60 11 f0
	padda  [p7], m1	// 11f6: 98 67 28 07
	movs m1, r23; mov p1, p0	// 11fa: 02 70 60 b0 00 60 e1 2e
	padda  [p1], m1; vldb  x9, [p7], #0x40	// 1202: 3c e8 3c fe 0c 25
	vldb  x8, [p7], m0	// 1208: 18 34 0a 3f
	vldb  x7, [p1], #0x40	// 120c: 18 f4 1d 39
	vldb  x5, [p1], m0	// 1210: 18 74 09 39
	nop	// 1214: 00 00
	nop	// 1216: 00 00
	nop	// 1218: 00 00
	mov p5, r26	// 121a: f8 20 6d 1d
	vlda.conv.fp32.bf16  cml2, [p5], #0x40; vldb  x9, [p7], #0x40; vshuffle x10, x9, x8, r1	// 121e: ba 3e 02 a6 02 74 1e 77 a5 a3
	vlda.conv.fp32.bf16  cmh2, [p5], #0x40; vldb  x8, [p7], m0; vshuffle x11, x9, x8, r2	// 1228: ba 3e 04 e6 02 34 0a 77 ad a3
	vldb  x7, [p1], #0x40; vshuffle x10, x7, x5, r1	// 1232: f4 08 75 8a be 23
	vldb  x5, [p1], m0; vshuffle x11, x7, x5, r2; vmul.f dm2, y5, y0, r3	// 1238: 4a 11 f4 1a 66 88 ba ed 12 02
	mov p6, r27	// 1242: f8 a0 6d 1e
	vlda.conv.fp32.bf16  cml2, [p6], #0x40; add.nc lc, r0, #-0x3; vmul.f dm2, y5, y0, r3	// 1246: 4a 11 f4 1a 82 7e 70 75 a5 c3
	vlda.conv.fp32.bf16  cmh2, [p6], #0x40; movxm ls, #0x1290	// 1250: ba 10 48 79 04 00 00 70 ad c3
	movxm le, #0x12d0	// 125a: 44 a0 e5 16 00 00
	vlda.conv.fp32.bf16  cml2, [p5], #0x40; vldb  x9, [p7], #0x40; vconv.bfp16ebs8.fp32  ex3, dm2; nopx; vshuffle x10, x9, x8, r1; nopv	// 1260: e1 00 00 38 02 a6 02 00 00 36 89 e9 3c 7e a5 a3
	vlda.conv.fp32.bf16  cmh2, [p5], #0x40; vldb  x8, [p7], m0; nops; nopx; vshuffle x11, x9, x8, r2; nopv	// 1270: e1 00 00 38 04 e6 02 00 00 5b 01 68 14 7e ad a3
	nopa; vldb  x7, [p1], #0x40; vconv.bfp16ebs8.fp32  ex6, dm2; nopx; vshuffle x10, x7, x5, r1; nopv	// 1280: e1 00 00 38 42 9d 02 00 00 36 09 eb 3b f2 2c 00
	nopa; vldb  x5, [p1], m0; vconv.bfp16ebs8.fp32  ex4, dm2; nopx; vshuffle x11, x7, x5, r2; vmul.f dm2, y5, y0, r3	// 1290: 8b a0 d7 38 44 dd 02 00 00 36 09 ea 12 f2 2c 00
	nop	// 12a0: 00 00
	vlda.conv.fp32.bf16  cml2, [p6], #0x40; vconv.bfp16ebs8.fp32  ex2, dm2; vmul.f dm2, y5, y0, r3	// 12a2: 4a 11 f4 1a 09 36 09 71 a5 c3
	vlda.conv.fp32.bf16  cmh2, [p6], #0x40	// 12ac: 98 6b 1d 06
	vmac.f dm1, dm1, ex3, ex6, r4	// 12b0: 48 c9 26 21
	vlda.conv.fp32.bf16  cml2, [p5], #0x40; vldb  x9, [p7], #0x40; vconv.bfp16ebs8.fp32  ex3, dm2; vshuffle x10, x9, x8, r1; vmac.f dm0, dm0, ex3, ex4, r4	// 12b4: 4b 34 00 39 02 a6 02 00 00 36 89 e9 3c 7e a5 a3
	vlda.conv.fp32.bf16  cmh2, [p5], #0x40; vldb  x8, [p7], m0; vshuffle x11, x9, x8, r2; vmac.f dm4, dm4, ex2, ex6, r4	// 12c4: 66 c9 84 24 62 08 cc 6d 14 7e ad a3
	nopa; vldb  x7, [p1], #0x40; vconv.bfp16ebs8.fp32  ex6, dm2; nopx; vshuffle x10, x7, x5, r1; vmac.f dm3, dm3, ex2, ex4, r4	// 12d0: 4b 24 1b 39 42 9d 02 00 00 36 09 eb 3b f2 2c 00
	nopa; vldb  x5, [p1], m0; vconv.bfp16ebs8.fp32  ex4, dm2; add r22, r22, #0x2; vshuffle x11, x7, x5, r2; vmul.f dm2, y5, y0, r3	// 12e0: 8b a0 d7 38 44 dd 5a 60 2d 36 09 ea 12 f2 2c 00
	nopa; ltu  r23, r22, r6; nopm	// 12f0: ba 78 a5 01 64 73 2d f0 2c 00
	vlda.conv.fp32.bf16  cml2, [p6], #0x40; vconv.bfp16ebs8.fp32  ex2, dm2; add  r21, r21, r5; vmul.f dm2, y5, y0, r3	// 12fa: 66 11 f4 1a 84 52 2b 36 09 71 a5 c3
	vlda.conv.fp32.bf16  cmh2, [p6], #0x40	// 1306: 98 6b 1d 06
	vmac.f dm1, dm1, ex3, ex6, r4	// 130a: 48 c9 26 21
	vlda.conv.fp32.bf16  cml2, [p5], #0x40; vconv.bfp16ebs8.fp32  ex3, dm2; vshuffle x10, x9, x8, r1; vmac.f dm0, dm0, ex3, ex4, r4	// 130e: 6e 89 06 20 23 60 6a 00 00 6c 12 73 a5 a3
	vlda.conv.fp32.bf16  cmh2, [p5], #0x40; vshuffle x11, x9, x8, r2; vmac.f dm4, dm4, ex2, ex6, r4	// 131c: 4a c9 84 24 62 08 cc 75 ad a3
	vconv.bfp16ebs8.fp32  ex6, dm2; vshuffle x10, x7, x5, r1; vmac.f dm3, dm3, ex2, ex4, r4	// 1326: 4a 89 64 23 64 84 3a c5 26 61
	vconv.bfp16ebs8.fp32  ex4, dm2; vshuffle x11, x7, x5, r2; vmul.f dm2, y5, y0, r3	// 1330: 4a 11 f4 1a 64 88 ba c5 26 41
	nop	// 133a: 00 00
	vlda.conv.fp32.bf16  cml2, [p6], #0x40; vconv.bfp16ebs8.fp32  ex2, dm2; vmul.f dm2, y5, y0, r3	// 133c: 4a 11 f4 1a 09 36 09 71 a5 c3
	vlda.conv.fp32.bf16  cmh2, [p6], #0x40	// 1346: 98 6b 1d 06
	vmac.f dm1, dm1, ex3, ex6, r4	// 134a: 48 c9 26 21
	vconv.bfp16ebs8.fp32  ex3, dm2; vmac.f dm0, dm0, ex3, ex4, r4	// 134e: 62 89 06 20 02 c0 26 31
	vmac.f dm4, dm4, ex2, ex6, r4	// 1356: 48 c9 84 24
	vconv.bfp16ebs8.fp32  ex6, dm2; vmac.f dm3, dm3, ex2, ex4, r4	// 135a: 62 89 64 23 02 c0 26 61
	vconv.bfp16ebs8.fp32  ex4, dm2	// 1362: 18 36 09 0a
	nop	// 1366: 00 00
	vconv.bfp16ebs8.fp32  ex2, dm2	// 1368: 18 36 09 09
	nop	// 136c: 00 00
	vmac.f dm1, dm1, ex3, ex6, r4	// 136e: 48 c9 26 21
	vmac.f dm0, dm0, ex3, ex4, r4	// 1372: 48 89 06 20
	vmac.f dm4, dm4, ex2, ex6, r4	// 1376: 48 c9 84 24
	vmac.f dm3, dm3, ex2, ex4, r4	// 137a: 48 89 64 23
	nop	// 137e: 00 00
	nop	// 1380: 00 00
	vst.conv.bf16.fp32  cml1, [p3], #0x40	// 1382: 18 a3 1c 0b
	vst.conv.bf16.fp32  cmh1, [p3], #0x40	// 1386: 18 e3 1c 0b
	vst.conv.bf16.fp32  cml0, [p3], #0x40	// 138a: 18 23 1c 0b
	vst.conv.bf16.fp32  cmh0, [p3], #0x40; jnz  r23, #0x11c0	// 138e: 3a 61 00 10 38 02 2e 60 8c 63
	vst.conv.bf16.fp32  cml4, [p4], #0x40	// 1398: 18 23 1e 0c
	vst.conv.bf16.fp32  cmh4, [p4], #0x40	// 139c: 18 63 1e 0c
	vst.conv.bf16.fp32  cml3, [p4], #0x40	// 13a0: 18 a3 1d 0c
	vst.conv.bf16.fp32  cmh3, [p4], #0x40	// 13a4: 18 e3 1d 0c
	nop	// 13a8: 00 00
	add r17, r17, #0x2	// 13aa: 18 0b 62 14
	ltu  r21, r17, r6	// 13ae: 98 6c 6a 14
	jnz  r21, #0x1180	// 13b2: 84 01 40 c0 08 a8
	nop	// 13b8: 00 00
	nop	// 13ba: 00 00
	nop	// 13bc: 00 00
	nop	// 13be: 00 00
	add  r16, r16, r7	// 13c0: 98 70 20 14
	lda  p7, [sp, #-64]; event #1	// 13c4: 2c 00 20 24 73 f8
	lda  p6, [sp, #-60]	// 13ca: 18 19 c7 07
	ret lr	// 13ce: 18 00 28 10
	nop	// 13d2: 00 00
	nop	// 13d4: 00 00
	nop	// 13d6: 00 00
	paddxm  [sp], #-0x40	// 13d8: c4 01 00 00 f8 ff
	nop	// 13de: 00 00
	nopa; nopb; nops; movxm ls, #0x1460; nopv	// 13e0: e1 00 00 10 30 7a 04 00 00 5b 01 20 00 f0 2c 00
	mova r1, #0x80; nopb; movxm le, #0x1470	// 13f0: b6 10 38 ba 05 00 00 20 00 00 01 10
	add.nc lc, r1, #0x0	// 13fc: 18 80 70 1d
	nopa; nopb; nops; nopxm; nopv	// 1400: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; nopxm; nopv	// 1410: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; nopxm; nopv	// 1420: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	nopa; nopb; nops; nopxm; nopv	// 1430: e1 00 00 00 00 00 00 00 00 5b 01 20 00 f0 2c 00
	mova r0, #0x0; nopb; nops; nopxm; nopv	// 1440: e1 00 00 00 00 00 00 00 00 5b 01 20 00 00 00 00
	mova r1, #0x40; nopb; nops; event #0; vbcst.16  x0, r0; nopv	// 1450: e1 00 00 78 b9 00 00 80 00 5b 01 20 00 00 01 08
	nopa; nopb; nops; add  r2, r0, r1; mov dj0, r0; nopv	// 1460: e1 00 00 78 10 40 84 20 00 5b 01 20 00 f0 2c 00
	nopa; nopb; vst  x0, [p0, dj0]; nopx; mov r0, r2; nopv	// 1470: e1 00 00 78 90 08 00 00 00 13 00 20 00 f0 2c 00
	ret lr	// 1480: 18 00 28 10
	nop	// 1484: 00 00
	nop	// 1486: 00 00
	nop	// 1488: 00 00
	nop	// 148a: 00 00
	event #1	// 148c: 18 00 10 12
	nopa; nopb; nops; jl #0x20; nopv	// 1490: e1 00 00 40 00 00 04 00 00 5b 01 20 00 f0 2c 00
	nopa; paddxm  [sp], #0x40	// 14a0: ba 70 00 00 00 02 00 f0 2c 00
	st  p7, [sp, #-64]	// 14aa: 98 9d c3 0f
	st  lr, [sp, #-60]; mov p7, sp	// 14ae: 02 70 f0 b2 03 b0 87 f8
	padda  [p7], #-0x40	// 14b6: 98 67 fc 07
	mova p0, #0x0; movx r1, #0x0	// 14ba: 2c 02 04 40 03 00
	nopa; nopb; nops; done; nopm; nopv	// 14c0: e1 00 00 78 a5 01 00 40 00 5b 01 20 00 f0 2c 00
	nopx	// 14d0: 18 00 00 10
	nop	// 14d4: 00 00
	nop	// 14d6: 00 00
	nop	// 14d8: 00 00
	nop	// 14da: 00 00
	lda  lr, [sp, #-60]	// 14dc: 18 39 c4 07
	nop	// 14e0: 00 00
	nop	// 14e2: 00 00
	nop	// 14e4: 00 00
	nop	// 14e6: 00 00
	nop	// 14e8: 00 00
	lda  p7, [sp, #-64]	// 14ea: 18 99 c3 07
	ret lr	// 14ee: 18 00 28 10
	nop	// 14f2: 00 00
	nop	// 14f4: 00 00
	nop	// 14f6: 00 00
	paddxm  [sp], #-0x40	// 14f8: c4 01 00 00 f8 ff
	nop	// 14fe: 00 00
