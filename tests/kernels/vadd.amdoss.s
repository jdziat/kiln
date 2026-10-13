; Converted from clang output by tools/asm/convert_clang_s.py.
.target gfx1151

.kernel vadd
  .workgroup_id x
  .vgprs 6
  .sgprs 10
  .kernarg_size 28
  .max_workgroup_size 256
  .arg global_buffer 0 8 const
  .arg global_buffer 8 8 const
  .arg global_buffer 16 8
  .arg by_value 24 4

  s_load_b32 s3, s[0:1], 0x18
  v_lshl_add_u32 v0, s2, 6, v0
  s_mov_b32 s2, exec_lo
  s_waitcnt lgkmcnt(0)
  s_delay_alu instid0(VALU_DEP_1)
  v_cmpx_gt_u32_e64 s3, v0
  s_cbranch_execz .LBB0_2
  s_load_b128 s[4:7], s[0:1], 0x0
  v_mov_b32_e32 v1, 0
  s_load_b64 s[0:1], s[0:1], 0x10
  s_delay_alu instid0(VALU_DEP_1) | instskip(SKIP_1) | instid1(VALU_DEP_1)
  v_lshlrev_b64 v[0:1], 2, v[0:1]
  s_waitcnt lgkmcnt(0)
  v_add_co_u32 v2, vcc_lo, s4, v0
  s_delay_alu instid0(VALU_DEP_2)
  v_add_co_ci_u32_e32 v3, vcc_lo, s5, v1, vcc_lo
  v_add_co_u32 v4, vcc_lo, s6, v0
  v_add_co_ci_u32_e32 v5, vcc_lo, s7, v1, vcc_lo
  v_add_co_u32 v0, vcc_lo, s0, v0
  global_load_b32 v2, v[2:3], off
  global_load_b32 v3, v[4:5], off
  v_add_co_ci_u32_e32 v1, vcc_lo, s1, v1, vcc_lo
  s_waitcnt vmcnt(0)
  v_add_nc_u32_e32 v2, v3, v2
  global_store_b32 v[0:1], v2, off
.LBB0_2:
  s_nop 0
  s_sendmsg sendmsg(MSG_DEALLOC_VGPRS)
  s_endpgm
.end_kernel
