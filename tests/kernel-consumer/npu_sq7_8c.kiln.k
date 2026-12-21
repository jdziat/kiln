kernel cc_npu_sq7(global const i32* in_buf[8192 : tile 32 : depth 2],
                  global i32* out_buf[8192 : tile 32 : depth 2]) {
  lane u32 i = lane_id.x;
  lane i32 x = in_buf[i];
  out_buf[i] = x * x + 7;
}
