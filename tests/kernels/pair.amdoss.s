; Converted from clang output by tools/asm/convert_clang_s.py.
.target gfx1151

.kernel fill_a
  .workgroup_id x
  .vgprs 4
  .sgprs 5
  .kernarg_size 8
  .max_workgroup_size 256
  .arg global_buffer 0 8

  s_load_b64 s[0:1], s[0:1], 0x0
  v_mov_b32_e32 v1, 0
  v_lshl_add_u32 v0, s2, 6, v0
  s_delay_alu instid0(VALU_DEP_1) | instskip(SKIP_2) | instid1(VALU_DEP_2)
  v_lshlrev_b64 v[1:2], 2, v[0:1]
  v_add_nc_u32_e32 v3, 1, v0
  s_waitcnt lgkmcnt(0)
  v_add_co_u32 v0, vcc_lo, s0, v1
  s_delay_alu instid0(VALU_DEP_3)
  v_add_co_ci_u32_e32 v1, vcc_lo, s1, v2, vcc_lo
  global_store_b32 v[0:1], v3, off
  s_nop 0
  s_sendmsg sendmsg(MSG_DEALLOC_VGPRS)
  s_endpgm
.end_kernel

.kernel fill_b
  .workgroup_id x
  .vgprs 4
  .sgprs 5
  .kernarg_size 8
  .max_workgroup_size 256
  .arg global_buffer 0 8

  s_load_b64 s[0:1], s[0:1], 0x0
  v_mov_b32_e32 v1, 0
  v_lshl_add_u32 v0, s2, 6, v0
  s_delay_alu instid0(VALU_DEP_1) | instskip(SKIP_2) | instid1(VALU_DEP_2)
  v_lshlrev_b64 v[1:2], 2, v[0:1]
  v_add_nc_u32_e32 v3, 0x100, v0
  s_waitcnt lgkmcnt(0)
  v_add_co_u32 v0, vcc_lo, s0, v1
  s_delay_alu instid0(VALU_DEP_3)
  v_add_co_ci_u32_e32 v1, vcc_lo, s1, v2, vcc_lo
  global_store_b32 v[0:1], v3, off
  s_nop 0
  s_sendmsg sendmsg(MSG_DEALLOC_VGPRS)
  s_endpgm
.end_kernel
