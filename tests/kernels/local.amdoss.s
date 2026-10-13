; Converted from clang output by tools/asm/convert_clang_s.py.
.target gfx1151

.kernel local_sum
  .workgroup_id x
  .vgprs 5
  .sgprs 10
  .lds 256
  .kernarg_size 20
  .max_workgroup_size 256
  .arg global_buffer 0 8 const
  .arg global_buffer 8 8
  .arg by_value 16 4

  s_load_b128 s[4:7], s[0:1], 0x0
  v_lshl_add_u32 v1, s2, 6, v0
  s_load_b32 s0, s[0:1], 0x10
  v_mov_b32_e32 v2, 0
  v_lshlrev_b32_e32 v0, 2, v0
  s_delay_alu instid0(VALU_DEP_2) | instskip(SKIP_1) | instid1(VALU_DEP_1)
  v_lshlrev_b64 v[1:2], 2, v[1:2]
  s_waitcnt lgkmcnt(0)
  v_add_co_u32 v3, vcc_lo, s4, v1
  s_delay_alu instid0(VALU_DEP_2)
  v_add_co_ci_u32_e32 v4, vcc_lo, s5, v2, vcc_lo
  global_load_b32 v3, v[3:4], off
  s_waitcnt vmcnt(0)
  ds_store_b32 v0, v3
  s_waitcnt lgkmcnt(0)
  s_barrier
  ds_load_b32 v0, v0
  s_waitcnt lgkmcnt(0)
  v_add_nc_u32_e32 v3, s0, v0
  v_add_co_u32 v0, vcc_lo, s6, v1
  v_add_co_ci_u32_e32 v1, vcc_lo, s7, v2, vcc_lo
  global_store_b32 v[0:1], v3, off
  s_nop 0
  s_sendmsg sendmsg(MSG_DEALLOC_VGPRS)
  s_endpgm
.end_kernel
