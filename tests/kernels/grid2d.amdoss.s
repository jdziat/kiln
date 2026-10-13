; Converted from clang output by tools/asm/convert_clang_s.py.
.target gfx1151

.kernel grid2d
  .workgroup_id x y
  .vgprs 5
  .sgprs 8
  .kernarg_size 16
  .max_workgroup_size 256
  .arg global_buffer 0 8
  .arg by_value 8 4
  .arg by_value 12 4

  s_load_b64 s[4:5], s[0:1], 0x8
  v_lshl_add_u32 v0, s2, 4, v0
  s_waitcnt lgkmcnt(0)
  s_delay_alu instid0(VALU_DEP_1) | instskip(SKIP_2) | instid1(SALU_CYCLE_1)
  v_cmp_gt_u32_e32 vcc_lo, s5, v0
  s_cmp_lt_u32 s3, s4
  s_cselect_b32 s2, -1, 0
  s_and_b32 s2, s2, vcc_lo
  s_delay_alu instid0(SALU_CYCLE_1)
  s_and_saveexec_b32 s4, s2
  s_cbranch_execz .LBB0_2
  s_load_b64 s[0:1], s[0:1], 0x0
  v_mad_u64_u32 v[1:2], null, s3, s5, v[0:1]
  v_mov_b32_e32 v2, 0
  s_delay_alu instid0(VALU_DEP_1) | instskip(NEXT) | instid1(VALU_DEP_1)
  v_lshlrev_b64 v[1:2], 2, v[1:2]
  v_mad_u64_u32 v[3:4], null, 0x3e8, s3, v[0:1]
  s_waitcnt lgkmcnt(0)
  v_add_co_u32 v0, vcc_lo, s0, v1
  s_delay_alu instid0(VALU_DEP_3)
  v_add_co_ci_u32_e32 v1, vcc_lo, s1, v2, vcc_lo
  global_store_b32 v[0:1], v3, off
.LBB0_2:
  s_nop 0
  s_sendmsg sendmsg(MSG_DEALLOC_VGPRS)
  s_endpgm
.end_kernel
