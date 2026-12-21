; matvec: y[row] = sum_k a[row*K + k] * x[k], one work-item per row.
; Hand-written for the in-repo toolchain; there is no OpenCL source for it.
.target gfx1151

.kernel matvec
  .workgroup_id x
  .vgprs 8
  .sgprs 16
  .kernarg_size 32
  .max_workgroup_size 64
  .arg global_buffer 0 8 const
  .arg global_buffer 8 8 const
  .arg global_buffer 16 8
  .arg by_value 24 4
  .arg by_value 28 4

  s_load_b128 s[4:7], s[0:1], 0x0        ; a, x
  s_load_b64 s[8:9], s[0:1], 0x10        ; y
  s_load_b64 s[10:11], s[0:1], 0x18      ; K, N
  v_lshl_add_u32 v1, s2, 6, v0           ; row = workgroup * 64 + lane
  s_waitcnt lgkmcnt(0)
  v_cmp_gt_u32_e32 vcc_lo, s11, v1       ; row < N
  s_and_saveexec_b32 s12, vcc_lo
  s_cbranch_execz .Ldone
  v_mul_lo_u32 v2, v1, s10               ; row * K
  v_lshlrev_b32_e32 v2, 2, v2            ; byte offset of the row in a
  v_mov_b32_e32 v6, 0                    ; accumulator
  s_mov_b32 s14, 0                       ; byte offset into x
  s_lshl_b32 s15, s10, 2                 ; K * 4
.Lloop:
  s_load_b32 s13, s[6:7], s14
  global_load_b32 v5, v2, s[4:5]
  s_waitcnt vmcnt(0) lgkmcnt(0)
  v_fmac_f32_e32 v6, s13, v5
  v_add_nc_u32_e32 v2, 4, v2
  s_add_u32 s14, s14, 4
  s_cmp_lt_u32 s14, s15
  s_cbranch_scc1 .Lloop
  v_lshlrev_b32_e32 v7, 2, v1
  global_store_b32 v7, v6, s[8:9]
.Ldone:
  s_endpgm
.end_kernel
