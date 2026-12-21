; Converted from clang output by tools/asm/convert_clang_s.py.
.target gfx1151

.kernel scratch
  .workgroup_id x y z
  .workitem_id_dims 2
  .dispatch_ptr
  .queue_ptr
  .dispatch_id
  .vgprs 8
  .sgprs 34
  .scratch 296
  .kernarg_size 72
  .max_workgroup_size 256
  .arg global_buffer 0 8
  .arg by_value 8 4
  .arg by_value 12 4
  .arg by_value 16 8
  .arg by_value 24 8
  .arg by_value 32 8
  .arg by_value 40 8
  .arg by_value 48 8
  .arg by_value 56 8
  .arg by_value 64 8

  s_mov_b32 s33, 0
  s_load_b64 s[2:3], s[4:5], 0x0
  s_load_b32 s1, s[4:5], 0x8
  s_load_b32 s0, s[4:5], 0xc
  s_waitcnt lgkmcnt(0)
  v_mov_b32_e32 v2, s2
  v_mov_b32_e32 v3, s3
  scratch_store_b64 off, v[2:3], s33 offset:8
  v_mov_b32_e32 v2, s1
  scratch_store_b32 off, v2, s33 offset:16
  v_mov_b32_e32 v2, s0
  scratch_store_b32 off, v2, s33 offset:20
  s_mov_b32 s0, 0x3ff
  v_and_b32_e64 v0, v0, s0
  s_mov_b32 s0, 6
  v_lshl_add_u32 v0, s8, s0, v0
  scratch_store_b32 off, v0, s33 offset:280
  v_mov_b32_e32 v0, 0
  scratch_store_b32 off, v0, s33 offset:284
  s_mov_b32 s0, 0
  v_writelane_b32 v1, s0, 0
.LBB0_1:
  v_readlane_b32 s0, v1, 1
  v_readlane_b32 s1, v1, 0
  v_writelane_b32 v1, s1, 2
  scratch_load_b32 v0, off, s33 offset:284
  s_mov_b32 s1, 64
  s_waitcnt vmcnt(0)
  v_cmp_lt_u32_e64 s1, v0, s1
  s_mov_b32 s2, -1
  s_or_b32 s0, s0, exec_lo
  v_writelane_b32 v1, s0, 3
  v_writelane_b32 v1, s0, 4
  s_mov_b32 s0, exec_lo
  v_writelane_b32 v1, s0, 5
  s_and_b32 s0, s0, s1
  s_mov_b32 exec_lo, s0
  s_cbranch_execz .LBB0_3
  scratch_load_b32 v4, off, s33 offset:284
  scratch_load_b32 v6, off, s33 offset:280
  s_waitcnt vmcnt(0)
  v_add_nc_u32_e64 v0, v4, v6
  scratch_load_b32 v5, off, s33 offset:20
  v_mov_b32_e32 v2, s0
  v_mov_b32_e32 v7, v2
  s_waitcnt vmcnt(0)
  v_mad_u64_u32 v[2:3], s0, v4, v5, v[6:7]
  s_mov_b32 s0, 63
  v_and_b32_e64 v2, v2, s0
  s_mov_b32 s0, 2
  v_lshlrev_b32_e64 v2, s0, v2
  scratch_store_b32 v2, v0, s33 offset:24
  s_branch .LBB0_4
.LBB0_3:
  v_readlane_b32 s0, v1, 5
  s_or_b32 exec_lo, exec_lo, s0
  v_readlane_b32 s2, v1, 2
  v_readlane_b32 s1, v1, 4
  s_mov_b32 s0, s1
  s_and_b32 s0, exec_lo, s0
  s_or_b32 s0, s0, s2
  v_writelane_b32 v1, s1, 1
  s_mov_b32 s1, s0
  v_writelane_b32 v1, s1, 0
  s_mov_b32 s1, s0
  v_writelane_b32 v1, s1, 6
  s_and_not1_b32 exec_lo, exec_lo, s0
  s_cbranch_execnz .LBB0_1
  s_branch .LBB0_5
.LBB0_4:
  v_readlane_b32 s0, v1, 3
  scratch_load_b32 v0, off, s33 offset:284
  s_mov_b32 s1, 1
  s_waitcnt vmcnt(0)
  v_add_nc_u32_e64 v0, v0, s1
  scratch_store_b32 off, v0, s33 offset:284
  s_mov_b32 s1, 0
  s_and_not1_b32 s0, s0, exec_lo
  v_writelane_b32 v1, s0, 4
  s_branch .LBB0_3
.LBB0_5:
  v_readlane_b32 s0, v1, 6
  s_or_b32 exec_lo, exec_lo, s0
  v_mov_b32_e32 v0, 0
  scratch_store_b32 off, v0, s33 offset:288
  scratch_store_b32 off, v0, s33 offset:292
  s_mov_b32 s0, 0
  v_writelane_b32 v1, s0, 7
.LBB0_7:
  v_readlane_b32 s0, v1, 8
  v_readlane_b32 s1, v1, 7
  v_writelane_b32 v1, s1, 9
  scratch_load_b32 v0, off, s33 offset:292
  s_mov_b32 s1, 64
  s_waitcnt vmcnt(0)
  v_cmp_lt_u32_e64 s1, v0, s1
  s_mov_b32 s2, -1
  s_or_b32 s0, s0, exec_lo
  v_writelane_b32 v1, s0, 10
  v_writelane_b32 v1, s0, 11
  s_mov_b32 s0, exec_lo
  v_writelane_b32 v1, s0, 12
  s_and_b32 s0, s0, s1
  s_mov_b32 exec_lo, s0
  s_cbranch_execz .LBB0_9
  scratch_load_b32 v0, off, s33 offset:292
  scratch_load_b32 v4, off, s33 offset:20
  v_mov_b32_e32 v2, s0
  v_mov_b32_e32 v5, v2
  s_mov_b32 s0, 7
  s_waitcnt vmcnt(0)
  v_mad_u64_u32 v[2:3], s0, v0, s0, v[4:5]
  v_mov_b32_e32 v0, v2
  s_mov_b32 s0, 63
  v_and_b32_e64 v0, v0, s0
  s_mov_b32 s0, 2
  v_lshlrev_b32_e64 v0, s0, v0
  scratch_load_b32 v2, v0, s33 offset:24
  scratch_load_b32 v0, off, s33 offset:288
  s_waitcnt vmcnt(0)
  v_add_nc_u32_e64 v0, v0, v2
  scratch_store_b32 off, v0, s33 offset:288
  s_branch .LBB0_10
.LBB0_9:
  v_readlane_b32 s0, v1, 12
  s_or_b32 exec_lo, exec_lo, s0
  v_readlane_b32 s2, v1, 9
  v_readlane_b32 s1, v1, 11
  s_mov_b32 s0, s1
  s_and_b32 s0, exec_lo, s0
  s_or_b32 s0, s0, s2
  v_writelane_b32 v1, s1, 8
  s_mov_b32 s1, s0
  v_writelane_b32 v1, s1, 7
  s_mov_b32 s1, s0
  v_writelane_b32 v1, s1, 13
  s_and_not1_b32 exec_lo, exec_lo, s0
  s_cbranch_execnz .LBB0_7
  s_branch .LBB0_11
.LBB0_10:
  v_readlane_b32 s0, v1, 10
  scratch_load_b32 v0, off, s33 offset:292
  s_mov_b32 s1, 1
  s_waitcnt vmcnt(0)
  v_add_nc_u32_e64 v0, v0, s1
  scratch_store_b32 off, v0, s33 offset:292
  s_mov_b32 s1, 0
  s_and_not1_b32 s0, s0, exec_lo
  v_writelane_b32 v1, s0, 11
  s_branch .LBB0_9
.LBB0_11:
  v_readlane_b32 s0, v1, 13
  s_or_b32 exec_lo, exec_lo, s0
  scratch_load_b32 v0, off, s33 offset:280
  scratch_load_b32 v2, off, s33 offset:16
  s_waitcnt vmcnt(0)
  v_cmp_lt_u32_e64 s1, v0, v2
  s_mov_b32 s0, exec_lo
  v_writelane_b32 v1, s0, 14
  s_and_b32 s0, s0, s1
  s_mov_b32 exec_lo, s0
  s_cbranch_execz .LBB0_14
  scratch_load_b32 v0, off, s33 offset:288
  scratch_load_b64 v[3:4], off, s33 offset:8
  s_mov_b32 s0, 0
  scratch_load_b32 v5, off, s33 offset:280
  v_mov_b32_e32 v2, 0
  v_mov_b32_e32 v6, v2
  s_mov_b32 s0, 2
  s_waitcnt vmcnt(0)
  v_lshlrev_b64 v[6:7], s0, v[5:6]
  v_mov_b32_e32 v2, v3
  v_mov_b32_e32 v5, v6
  v_mov_b32_e32 v3, v4
  v_mov_b32_e32 v4, v7
  v_add_co_u32 v2, s0, v2, v5
  v_add_co_ci_u32_e64 v4, s0, v3, v4, s0
  v_mov_b32_e32 v3, v4
  global_store_b32 v[2:3], v0, off
.LBB0_14:
  v_readlane_b32 s0, v1, 14
  s_or_b32 exec_lo, exec_lo, s0
  s_endpgm
.end_kernel
