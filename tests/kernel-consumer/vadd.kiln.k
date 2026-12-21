kernel cc_vadd(global const f32* a, global const f32* b, global f32* c, uniform u32 n) workgroup(64) {
  lane u32 i = workgroup_id.x * 64u + lane_id.x;
  if (i < n) {
    c[i] = a[i] + b[i];
  }
}
