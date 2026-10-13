; Minimal gfx1151 kernel for the consumer test: out[0] = in[0].
.target gfx1151

.kernel consumer
  .vgprs 2
  .sgprs 6
  .kernarg_size 16
  .max_workgroup_size 64
  .arg global_buffer 0 8 const
  .arg global_buffer 8 8

  s_load_b128 s[0:3], s[0:1], 0x0
  s_waitcnt lgkmcnt(0)
  s_load_b32 s4, s[0:1], 0x0
  s_waitcnt lgkmcnt(0)
  v_mov_b32 v0, 0
  v_mov_b32 v1, s4
  global_store_b32 v0, v1, s[2:3]
  s_endpgm
.end_kernel
