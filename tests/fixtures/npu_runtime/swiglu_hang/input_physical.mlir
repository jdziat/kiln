module {
  aie.device(npu2) {
    %tile_0_2 = aie.tile(0, 2) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 27>}
    %tile_0_3 = aie.tile(0, 3) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 29>}
    %tile_0_4 = aie.tile(0, 4) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 30>}
    %tile_0_5 = aie.tile(0, 5) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 31>}
    %tile_1_2 = aie.tile(1, 2) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 27>}
    %tile_1_3 = aie.tile(1, 3) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 29>}
    %tile_1_4 = aie.tile(1, 4) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 30>}
    %tile_1_5 = aie.tile(1, 5) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 31>}
    %shim_noc_tile_0_0 = aie.tile(0, 0) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 15>}
    %shim_noc_tile_1_0 = aie.tile(1, 0) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 15>}
    %shim_noc_tile_2_0 = aie.tile(2, 0) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 15>}
    %shim_noc_tile_3_0 = aie.tile(3, 0) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 15>}
    %shim_noc_tile_4_0 = aie.tile(4, 0) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 15>}
    %shim_noc_tile_5_0 = aie.tile(5, 0) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 15>}
    %shim_noc_tile_6_0 = aie.tile(6, 0) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 15>}
    %shim_noc_tile_7_0 = aie.tile(7, 0) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 15>}
    %swiglu_w7_cons_buff_0 = aie.buffer(%tile_1_5) {address = 1024 : i32, sym_name = "swiglu_w7_cons_buff_0"} : memref<1024xbf16> 
    %swiglu_w7_cons_buff_1 = aie.buffer(%tile_1_5) {address = 3072 : i32, sym_name = "swiglu_w7_cons_buff_1"} : memref<1024xbf16> 
    %swiglu_w7_cons_buff_2 = aie.buffer(%tile_1_5) {address = 5120 : i32, sym_name = "swiglu_w7_cons_buff_2"} : memref<1024xbf16> 
    %swiglu_w7_cons_prod_lock_0 = aie.lock(%tile_1_5, 4) {init = 3 : i32, sym_name = "swiglu_w7_cons_prod_lock_0"}
    %swiglu_w7_cons_cons_lock_0 = aie.lock(%tile_1_5, 5) {init = 0 : i32, sym_name = "swiglu_w7_cons_cons_lock_0"}
    %swiglu_w7_prod_lock_0 = aie.lock(%shim_noc_tile_7_0, 2) {init = 0 : i32, sym_name = "swiglu_w7_prod_lock_0"}
    %swiglu_w7_cons_lock_0 = aie.lock(%shim_noc_tile_7_0, 3) {init = 0 : i32, sym_name = "swiglu_w7_cons_lock_0"}
    %swiglu_w6_cons_buff_0 = aie.buffer(%tile_1_4) {address = 1024 : i32, sym_name = "swiglu_w6_cons_buff_0"} : memref<1024xbf16> 
    %swiglu_w6_cons_buff_1 = aie.buffer(%tile_1_4) {address = 3072 : i32, sym_name = "swiglu_w6_cons_buff_1"} : memref<1024xbf16> 
    %swiglu_w6_cons_buff_2 = aie.buffer(%tile_1_4) {address = 5120 : i32, sym_name = "swiglu_w6_cons_buff_2"} : memref<1024xbf16> 
    %swiglu_w6_cons_prod_lock_0 = aie.lock(%tile_1_4, 4) {init = 3 : i32, sym_name = "swiglu_w6_cons_prod_lock_0"}
    %swiglu_w6_cons_cons_lock_0 = aie.lock(%tile_1_4, 5) {init = 0 : i32, sym_name = "swiglu_w6_cons_cons_lock_0"}
    %swiglu_w6_prod_lock_0 = aie.lock(%shim_noc_tile_7_0, 0) {init = 0 : i32, sym_name = "swiglu_w6_prod_lock_0"}
    %swiglu_w6_cons_lock_0 = aie.lock(%shim_noc_tile_7_0, 1) {init = 0 : i32, sym_name = "swiglu_w6_cons_lock_0"}
    %swiglu_w5_cons_buff_0 = aie.buffer(%tile_1_3) {address = 1024 : i32, sym_name = "swiglu_w5_cons_buff_0"} : memref<1024xbf16> 
    %swiglu_w5_cons_buff_1 = aie.buffer(%tile_1_3) {address = 3072 : i32, sym_name = "swiglu_w5_cons_buff_1"} : memref<1024xbf16> 
    %swiglu_w5_cons_buff_2 = aie.buffer(%tile_1_3) {address = 5120 : i32, sym_name = "swiglu_w5_cons_buff_2"} : memref<1024xbf16> 
    %swiglu_w5_cons_prod_lock_0 = aie.lock(%tile_1_3, 4) {init = 3 : i32, sym_name = "swiglu_w5_cons_prod_lock_0"}
    %swiglu_w5_cons_cons_lock_0 = aie.lock(%tile_1_3, 5) {init = 0 : i32, sym_name = "swiglu_w5_cons_cons_lock_0"}
    %swiglu_w5_prod_lock_0 = aie.lock(%shim_noc_tile_6_0, 2) {init = 0 : i32, sym_name = "swiglu_w5_prod_lock_0"}
    %swiglu_w5_cons_lock_0 = aie.lock(%shim_noc_tile_6_0, 3) {init = 0 : i32, sym_name = "swiglu_w5_cons_lock_0"}
    %swiglu_w4_cons_buff_0 = aie.buffer(%tile_1_2) {address = 1024 : i32, sym_name = "swiglu_w4_cons_buff_0"} : memref<1024xbf16> 
    %swiglu_w4_cons_buff_1 = aie.buffer(%tile_1_2) {address = 3072 : i32, sym_name = "swiglu_w4_cons_buff_1"} : memref<1024xbf16> 
    %swiglu_w4_cons_buff_2 = aie.buffer(%tile_1_2) {address = 5120 : i32, sym_name = "swiglu_w4_cons_buff_2"} : memref<1024xbf16> 
    %swiglu_w4_cons_prod_lock_0 = aie.lock(%tile_1_2, 4) {init = 3 : i32, sym_name = "swiglu_w4_cons_prod_lock_0"}
    %swiglu_w4_cons_cons_lock_0 = aie.lock(%tile_1_2, 5) {init = 0 : i32, sym_name = "swiglu_w4_cons_cons_lock_0"}
    %swiglu_w4_prod_lock_0 = aie.lock(%shim_noc_tile_6_0, 0) {init = 0 : i32, sym_name = "swiglu_w4_prod_lock_0"}
    %swiglu_w4_cons_lock_0 = aie.lock(%shim_noc_tile_6_0, 1) {init = 0 : i32, sym_name = "swiglu_w4_cons_lock_0"}
    %swiglu_w3_cons_buff_0 = aie.buffer(%tile_0_5) {address = 1024 : i32, sym_name = "swiglu_w3_cons_buff_0"} : memref<1024xbf16> 
    %swiglu_w3_cons_buff_1 = aie.buffer(%tile_0_5) {address = 3072 : i32, sym_name = "swiglu_w3_cons_buff_1"} : memref<1024xbf16> 
    %swiglu_w3_cons_buff_2 = aie.buffer(%tile_0_5) {address = 5120 : i32, sym_name = "swiglu_w3_cons_buff_2"} : memref<1024xbf16> 
    %swiglu_w3_cons_prod_lock_0 = aie.lock(%tile_0_5, 4) {init = 3 : i32, sym_name = "swiglu_w3_cons_prod_lock_0"}
    %swiglu_w3_cons_cons_lock_0 = aie.lock(%tile_0_5, 5) {init = 0 : i32, sym_name = "swiglu_w3_cons_cons_lock_0"}
    %swiglu_w3_prod_lock_0 = aie.lock(%shim_noc_tile_5_0, 2) {init = 0 : i32, sym_name = "swiglu_w3_prod_lock_0"}
    %swiglu_w3_cons_lock_0 = aie.lock(%shim_noc_tile_5_0, 3) {init = 0 : i32, sym_name = "swiglu_w3_cons_lock_0"}
    %swiglu_w2_cons_buff_0 = aie.buffer(%tile_0_4) {address = 1024 : i32, sym_name = "swiglu_w2_cons_buff_0"} : memref<1024xbf16> 
    %swiglu_w2_cons_buff_1 = aie.buffer(%tile_0_4) {address = 3072 : i32, sym_name = "swiglu_w2_cons_buff_1"} : memref<1024xbf16> 
    %swiglu_w2_cons_buff_2 = aie.buffer(%tile_0_4) {address = 5120 : i32, sym_name = "swiglu_w2_cons_buff_2"} : memref<1024xbf16> 
    %swiglu_w2_cons_prod_lock_0 = aie.lock(%tile_0_4, 4) {init = 3 : i32, sym_name = "swiglu_w2_cons_prod_lock_0"}
    %swiglu_w2_cons_cons_lock_0 = aie.lock(%tile_0_4, 5) {init = 0 : i32, sym_name = "swiglu_w2_cons_cons_lock_0"}
    %swiglu_w2_prod_lock_0 = aie.lock(%shim_noc_tile_5_0, 0) {init = 0 : i32, sym_name = "swiglu_w2_prod_lock_0"}
    %swiglu_w2_cons_lock_0 = aie.lock(%shim_noc_tile_5_0, 1) {init = 0 : i32, sym_name = "swiglu_w2_cons_lock_0"}
    %swiglu_w1_cons_buff_0 = aie.buffer(%tile_0_3) {address = 1024 : i32, sym_name = "swiglu_w1_cons_buff_0"} : memref<1024xbf16> 
    %swiglu_w1_cons_buff_1 = aie.buffer(%tile_0_3) {address = 3072 : i32, sym_name = "swiglu_w1_cons_buff_1"} : memref<1024xbf16> 
    %swiglu_w1_cons_buff_2 = aie.buffer(%tile_0_3) {address = 5120 : i32, sym_name = "swiglu_w1_cons_buff_2"} : memref<1024xbf16> 
    %swiglu_w1_cons_prod_lock_0 = aie.lock(%tile_0_3, 4) {init = 3 : i32, sym_name = "swiglu_w1_cons_prod_lock_0"}
    %swiglu_w1_cons_cons_lock_0 = aie.lock(%tile_0_3, 5) {init = 0 : i32, sym_name = "swiglu_w1_cons_cons_lock_0"}
    %swiglu_w1_prod_lock_0 = aie.lock(%shim_noc_tile_4_0, 2) {init = 0 : i32, sym_name = "swiglu_w1_prod_lock_0"}
    %swiglu_w1_cons_lock_0 = aie.lock(%shim_noc_tile_4_0, 3) {init = 0 : i32, sym_name = "swiglu_w1_cons_lock_0"}
    %swiglu_w0_cons_buff_0 = aie.buffer(%tile_0_2) {address = 1024 : i32, sym_name = "swiglu_w0_cons_buff_0"} : memref<1024xbf16> 
    %swiglu_w0_cons_buff_1 = aie.buffer(%tile_0_2) {address = 3072 : i32, sym_name = "swiglu_w0_cons_buff_1"} : memref<1024xbf16> 
    %swiglu_w0_cons_buff_2 = aie.buffer(%tile_0_2) {address = 5120 : i32, sym_name = "swiglu_w0_cons_buff_2"} : memref<1024xbf16> 
    %swiglu_w0_cons_prod_lock_0 = aie.lock(%tile_0_2, 4) {init = 3 : i32, sym_name = "swiglu_w0_cons_prod_lock_0"}
    %swiglu_w0_cons_cons_lock_0 = aie.lock(%tile_0_2, 5) {init = 0 : i32, sym_name = "swiglu_w0_cons_cons_lock_0"}
    %swiglu_w0_prod_lock_0 = aie.lock(%shim_noc_tile_4_0, 0) {init = 0 : i32, sym_name = "swiglu_w0_prod_lock_0"}
    %swiglu_w0_cons_lock_0 = aie.lock(%shim_noc_tile_4_0, 1) {init = 0 : i32, sym_name = "swiglu_w0_cons_lock_0"}
    %swiglu_out7_cons_prod_lock_0 = aie.lock(%shim_noc_tile_3_0, 6) {init = 0 : i32, sym_name = "swiglu_out7_cons_prod_lock_0"}
    %swiglu_out7_cons_cons_lock_0 = aie.lock(%shim_noc_tile_3_0, 7) {init = 0 : i32, sym_name = "swiglu_out7_cons_cons_lock_0"}
    %swiglu_out7_buff_0 = aie.buffer(%tile_1_5) {address = 7168 : i32, sym_name = "swiglu_out7_buff_0"} : memref<1024xbf16> 
    %swiglu_out7_buff_1 = aie.buffer(%tile_1_5) {address = 9216 : i32, sym_name = "swiglu_out7_buff_1"} : memref<1024xbf16> 
    %swiglu_out7_prod_lock_0 = aie.lock(%tile_1_5, 2) {init = 2 : i32, sym_name = "swiglu_out7_prod_lock_0"}
    %swiglu_out7_cons_lock_0 = aie.lock(%tile_1_5, 3) {init = 0 : i32, sym_name = "swiglu_out7_cons_lock_0"}
    %swiglu_out6_cons_prod_lock_0 = aie.lock(%shim_noc_tile_3_0, 4) {init = 0 : i32, sym_name = "swiglu_out6_cons_prod_lock_0"}
    %swiglu_out6_cons_cons_lock_0 = aie.lock(%shim_noc_tile_3_0, 5) {init = 0 : i32, sym_name = "swiglu_out6_cons_cons_lock_0"}
    %swiglu_out6_buff_0 = aie.buffer(%tile_1_4) {address = 7168 : i32, sym_name = "swiglu_out6_buff_0"} : memref<1024xbf16> 
    %swiglu_out6_buff_1 = aie.buffer(%tile_1_4) {address = 9216 : i32, sym_name = "swiglu_out6_buff_1"} : memref<1024xbf16> 
    %swiglu_out6_prod_lock_0 = aie.lock(%tile_1_4, 2) {init = 2 : i32, sym_name = "swiglu_out6_prod_lock_0"}
    %swiglu_out6_cons_lock_0 = aie.lock(%tile_1_4, 3) {init = 0 : i32, sym_name = "swiglu_out6_cons_lock_0"}
    %swiglu_out5_cons_prod_lock_0 = aie.lock(%shim_noc_tile_2_0, 6) {init = 0 : i32, sym_name = "swiglu_out5_cons_prod_lock_0"}
    %swiglu_out5_cons_cons_lock_0 = aie.lock(%shim_noc_tile_2_0, 7) {init = 0 : i32, sym_name = "swiglu_out5_cons_cons_lock_0"}
    %swiglu_out5_buff_0 = aie.buffer(%tile_1_3) {address = 7168 : i32, sym_name = "swiglu_out5_buff_0"} : memref<1024xbf16> 
    %swiglu_out5_buff_1 = aie.buffer(%tile_1_3) {address = 9216 : i32, sym_name = "swiglu_out5_buff_1"} : memref<1024xbf16> 
    %swiglu_out5_prod_lock_0 = aie.lock(%tile_1_3, 2) {init = 2 : i32, sym_name = "swiglu_out5_prod_lock_0"}
    %swiglu_out5_cons_lock_0 = aie.lock(%tile_1_3, 3) {init = 0 : i32, sym_name = "swiglu_out5_cons_lock_0"}
    %swiglu_out4_cons_prod_lock_0 = aie.lock(%shim_noc_tile_2_0, 4) {init = 0 : i32, sym_name = "swiglu_out4_cons_prod_lock_0"}
    %swiglu_out4_cons_cons_lock_0 = aie.lock(%shim_noc_tile_2_0, 5) {init = 0 : i32, sym_name = "swiglu_out4_cons_cons_lock_0"}
    %swiglu_out4_buff_0 = aie.buffer(%tile_1_2) {address = 7168 : i32, sym_name = "swiglu_out4_buff_0"} : memref<1024xbf16> 
    %swiglu_out4_buff_1 = aie.buffer(%tile_1_2) {address = 9216 : i32, sym_name = "swiglu_out4_buff_1"} : memref<1024xbf16> 
    %swiglu_out4_prod_lock_0 = aie.lock(%tile_1_2, 2) {init = 2 : i32, sym_name = "swiglu_out4_prod_lock_0"}
    %swiglu_out4_cons_lock_0 = aie.lock(%tile_1_2, 3) {init = 0 : i32, sym_name = "swiglu_out4_cons_lock_0"}
    %swiglu_out3_cons_prod_lock_0 = aie.lock(%shim_noc_tile_1_0, 6) {init = 0 : i32, sym_name = "swiglu_out3_cons_prod_lock_0"}
    %swiglu_out3_cons_cons_lock_0 = aie.lock(%shim_noc_tile_1_0, 7) {init = 0 : i32, sym_name = "swiglu_out3_cons_cons_lock_0"}
    %swiglu_out3_buff_0 = aie.buffer(%tile_0_5) {address = 7168 : i32, sym_name = "swiglu_out3_buff_0"} : memref<1024xbf16> 
    %swiglu_out3_buff_1 = aie.buffer(%tile_0_5) {address = 9216 : i32, sym_name = "swiglu_out3_buff_1"} : memref<1024xbf16> 
    %swiglu_out3_prod_lock_0 = aie.lock(%tile_0_5, 2) {init = 2 : i32, sym_name = "swiglu_out3_prod_lock_0"}
    %swiglu_out3_cons_lock_0 = aie.lock(%tile_0_5, 3) {init = 0 : i32, sym_name = "swiglu_out3_cons_lock_0"}
    %swiglu_out2_cons_prod_lock_0 = aie.lock(%shim_noc_tile_1_0, 4) {init = 0 : i32, sym_name = "swiglu_out2_cons_prod_lock_0"}
    %swiglu_out2_cons_cons_lock_0 = aie.lock(%shim_noc_tile_1_0, 5) {init = 0 : i32, sym_name = "swiglu_out2_cons_cons_lock_0"}
    %swiglu_out2_buff_0 = aie.buffer(%tile_0_4) {address = 7168 : i32, sym_name = "swiglu_out2_buff_0"} : memref<1024xbf16> 
    %swiglu_out2_buff_1 = aie.buffer(%tile_0_4) {address = 9216 : i32, sym_name = "swiglu_out2_buff_1"} : memref<1024xbf16> 
    %swiglu_out2_prod_lock_0 = aie.lock(%tile_0_4, 2) {init = 2 : i32, sym_name = "swiglu_out2_prod_lock_0"}
    %swiglu_out2_cons_lock_0 = aie.lock(%tile_0_4, 3) {init = 0 : i32, sym_name = "swiglu_out2_cons_lock_0"}
    %swiglu_out1_cons_prod_lock_0 = aie.lock(%shim_noc_tile_0_0, 6) {init = 0 : i32, sym_name = "swiglu_out1_cons_prod_lock_0"}
    %swiglu_out1_cons_cons_lock_0 = aie.lock(%shim_noc_tile_0_0, 7) {init = 0 : i32, sym_name = "swiglu_out1_cons_cons_lock_0"}
    %swiglu_out1_buff_0 = aie.buffer(%tile_0_3) {address = 7168 : i32, sym_name = "swiglu_out1_buff_0"} : memref<1024xbf16> 
    %swiglu_out1_buff_1 = aie.buffer(%tile_0_3) {address = 9216 : i32, sym_name = "swiglu_out1_buff_1"} : memref<1024xbf16> 
    %swiglu_out1_prod_lock_0 = aie.lock(%tile_0_3, 2) {init = 2 : i32, sym_name = "swiglu_out1_prod_lock_0"}
    %swiglu_out1_cons_lock_0 = aie.lock(%tile_0_3, 3) {init = 0 : i32, sym_name = "swiglu_out1_cons_lock_0"}
    %swiglu_out0_cons_prod_lock_0 = aie.lock(%shim_noc_tile_0_0, 4) {init = 0 : i32, sym_name = "swiglu_out0_cons_prod_lock_0"}
    %swiglu_out0_cons_cons_lock_0 = aie.lock(%shim_noc_tile_0_0, 5) {init = 0 : i32, sym_name = "swiglu_out0_cons_cons_lock_0"}
    %swiglu_out0_buff_0 = aie.buffer(%tile_0_2) {address = 7168 : i32, sym_name = "swiglu_out0_buff_0"} : memref<1024xbf16> 
    %swiglu_out0_buff_1 = aie.buffer(%tile_0_2) {address = 9216 : i32, sym_name = "swiglu_out0_buff_1"} : memref<1024xbf16> 
    %swiglu_out0_prod_lock_0 = aie.lock(%tile_0_2, 2) {init = 2 : i32, sym_name = "swiglu_out0_prod_lock_0"}
    %swiglu_out0_cons_lock_0 = aie.lock(%tile_0_2, 3) {init = 0 : i32, sym_name = "swiglu_out0_cons_lock_0"}
    %swiglu_in7_cons_buff_0 = aie.buffer(%tile_1_5) {address = 11264 : i32, sym_name = "swiglu_in7_cons_buff_0"} : memref<1024xbf16> 
    %swiglu_in7_cons_buff_1 = aie.buffer(%tile_1_5) {address = 13312 : i32, sym_name = "swiglu_in7_cons_buff_1"} : memref<1024xbf16> 
    %swiglu_in7_cons_prod_lock_0 = aie.lock(%tile_1_5, 0) {init = 2 : i32, sym_name = "swiglu_in7_cons_prod_lock_0"}
    %swiglu_in7_cons_cons_lock_0 = aie.lock(%tile_1_5, 1) {init = 0 : i32, sym_name = "swiglu_in7_cons_cons_lock_0"}
    %swiglu_in7_prod_lock_0 = aie.lock(%shim_noc_tile_3_0, 2) {init = 0 : i32, sym_name = "swiglu_in7_prod_lock_0"}
    %swiglu_in7_cons_lock_0 = aie.lock(%shim_noc_tile_3_0, 3) {init = 0 : i32, sym_name = "swiglu_in7_cons_lock_0"}
    %swiglu_in6_cons_buff_0 = aie.buffer(%tile_1_4) {address = 11264 : i32, sym_name = "swiglu_in6_cons_buff_0"} : memref<1024xbf16> 
    %swiglu_in6_cons_buff_1 = aie.buffer(%tile_1_4) {address = 13312 : i32, sym_name = "swiglu_in6_cons_buff_1"} : memref<1024xbf16> 
    %swiglu_in6_cons_prod_lock_0 = aie.lock(%tile_1_4, 0) {init = 2 : i32, sym_name = "swiglu_in6_cons_prod_lock_0"}
    %swiglu_in6_cons_cons_lock_0 = aie.lock(%tile_1_4, 1) {init = 0 : i32, sym_name = "swiglu_in6_cons_cons_lock_0"}
    %swiglu_in6_prod_lock_0 = aie.lock(%shim_noc_tile_3_0, 0) {init = 0 : i32, sym_name = "swiglu_in6_prod_lock_0"}
    %swiglu_in6_cons_lock_0 = aie.lock(%shim_noc_tile_3_0, 1) {init = 0 : i32, sym_name = "swiglu_in6_cons_lock_0"}
    %swiglu_in5_cons_buff_0 = aie.buffer(%tile_1_3) {address = 11264 : i32, sym_name = "swiglu_in5_cons_buff_0"} : memref<1024xbf16> 
    %swiglu_in5_cons_buff_1 = aie.buffer(%tile_1_3) {address = 13312 : i32, sym_name = "swiglu_in5_cons_buff_1"} : memref<1024xbf16> 
    %swiglu_in5_cons_prod_lock_0 = aie.lock(%tile_1_3, 0) {init = 2 : i32, sym_name = "swiglu_in5_cons_prod_lock_0"}
    %swiglu_in5_cons_cons_lock_0 = aie.lock(%tile_1_3, 1) {init = 0 : i32, sym_name = "swiglu_in5_cons_cons_lock_0"}
    %swiglu_in5_prod_lock_0 = aie.lock(%shim_noc_tile_2_0, 2) {init = 0 : i32, sym_name = "swiglu_in5_prod_lock_0"}
    %swiglu_in5_cons_lock_0 = aie.lock(%shim_noc_tile_2_0, 3) {init = 0 : i32, sym_name = "swiglu_in5_cons_lock_0"}
    %swiglu_in4_cons_buff_0 = aie.buffer(%tile_1_2) {address = 11264 : i32, sym_name = "swiglu_in4_cons_buff_0"} : memref<1024xbf16> 
    %swiglu_in4_cons_buff_1 = aie.buffer(%tile_1_2) {address = 13312 : i32, sym_name = "swiglu_in4_cons_buff_1"} : memref<1024xbf16> 
    %swiglu_in4_cons_prod_lock_0 = aie.lock(%tile_1_2, 0) {init = 2 : i32, sym_name = "swiglu_in4_cons_prod_lock_0"}
    %swiglu_in4_cons_cons_lock_0 = aie.lock(%tile_1_2, 1) {init = 0 : i32, sym_name = "swiglu_in4_cons_cons_lock_0"}
    %swiglu_in4_prod_lock_0 = aie.lock(%shim_noc_tile_2_0, 0) {init = 0 : i32, sym_name = "swiglu_in4_prod_lock_0"}
    %swiglu_in4_cons_lock_0 = aie.lock(%shim_noc_tile_2_0, 1) {init = 0 : i32, sym_name = "swiglu_in4_cons_lock_0"}
    %swiglu_in3_cons_buff_0 = aie.buffer(%tile_0_5) {address = 11264 : i32, sym_name = "swiglu_in3_cons_buff_0"} : memref<1024xbf16> 
    %swiglu_in3_cons_buff_1 = aie.buffer(%tile_0_5) {address = 13312 : i32, sym_name = "swiglu_in3_cons_buff_1"} : memref<1024xbf16> 
    %swiglu_in3_cons_prod_lock_0 = aie.lock(%tile_0_5, 0) {init = 2 : i32, sym_name = "swiglu_in3_cons_prod_lock_0"}
    %swiglu_in3_cons_cons_lock_0 = aie.lock(%tile_0_5, 1) {init = 0 : i32, sym_name = "swiglu_in3_cons_cons_lock_0"}
    %swiglu_in3_prod_lock_0 = aie.lock(%shim_noc_tile_1_0, 2) {init = 0 : i32, sym_name = "swiglu_in3_prod_lock_0"}
    %swiglu_in3_cons_lock_0 = aie.lock(%shim_noc_tile_1_0, 3) {init = 0 : i32, sym_name = "swiglu_in3_cons_lock_0"}
    %swiglu_in2_cons_buff_0 = aie.buffer(%tile_0_4) {address = 11264 : i32, sym_name = "swiglu_in2_cons_buff_0"} : memref<1024xbf16> 
    %swiglu_in2_cons_buff_1 = aie.buffer(%tile_0_4) {address = 13312 : i32, sym_name = "swiglu_in2_cons_buff_1"} : memref<1024xbf16> 
    %swiglu_in2_cons_prod_lock_0 = aie.lock(%tile_0_4, 0) {init = 2 : i32, sym_name = "swiglu_in2_cons_prod_lock_0"}
    %swiglu_in2_cons_cons_lock_0 = aie.lock(%tile_0_4, 1) {init = 0 : i32, sym_name = "swiglu_in2_cons_cons_lock_0"}
    %swiglu_in2_prod_lock_0 = aie.lock(%shim_noc_tile_1_0, 0) {init = 0 : i32, sym_name = "swiglu_in2_prod_lock_0"}
    %swiglu_in2_cons_lock_0 = aie.lock(%shim_noc_tile_1_0, 1) {init = 0 : i32, sym_name = "swiglu_in2_cons_lock_0"}
    %swiglu_in1_cons_buff_0 = aie.buffer(%tile_0_3) {address = 11264 : i32, sym_name = "swiglu_in1_cons_buff_0"} : memref<1024xbf16> 
    %swiglu_in1_cons_buff_1 = aie.buffer(%tile_0_3) {address = 13312 : i32, sym_name = "swiglu_in1_cons_buff_1"} : memref<1024xbf16> 
    %swiglu_in1_cons_prod_lock_0 = aie.lock(%tile_0_3, 0) {init = 2 : i32, sym_name = "swiglu_in1_cons_prod_lock_0"}
    %swiglu_in1_cons_cons_lock_0 = aie.lock(%tile_0_3, 1) {init = 0 : i32, sym_name = "swiglu_in1_cons_cons_lock_0"}
    %swiglu_in1_prod_lock_0 = aie.lock(%shim_noc_tile_0_0, 2) {init = 0 : i32, sym_name = "swiglu_in1_prod_lock_0"}
    %swiglu_in1_cons_lock_0 = aie.lock(%shim_noc_tile_0_0, 3) {init = 0 : i32, sym_name = "swiglu_in1_cons_lock_0"}
    %swiglu_in0_cons_buff_0 = aie.buffer(%tile_0_2) {address = 11264 : i32, sym_name = "swiglu_in0_cons_buff_0"} : memref<1024xbf16> 
    %swiglu_in0_cons_buff_1 = aie.buffer(%tile_0_2) {address = 13312 : i32, sym_name = "swiglu_in0_cons_buff_1"} : memref<1024xbf16> 
    %swiglu_in0_cons_prod_lock_0 = aie.lock(%tile_0_2, 0) {init = 2 : i32, sym_name = "swiglu_in0_cons_prod_lock_0"}
    %swiglu_in0_cons_cons_lock_0 = aie.lock(%tile_0_2, 1) {init = 0 : i32, sym_name = "swiglu_in0_cons_cons_lock_0"}
    %swiglu_in0_prod_lock_0 = aie.lock(%shim_noc_tile_0_0, 0) {init = 0 : i32, sym_name = "swiglu_in0_prod_lock_0"}
    %swiglu_in0_cons_lock_0 = aie.lock(%shim_noc_tile_0_0, 1) {init = 0 : i32, sym_name = "swiglu_in0_cons_lock_0"}
    func.func private @swiglu_bf16(memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>)
    %core_0_2 = aie.core(%tile_0_2) {
      %c0 = arith.constant 0 : index
      %c9223372036854775806 = arith.constant 9223372036854775806 : index
      %c6 = arith.constant 6 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb2
      %1 = arith.cmpi slt, %0, %c9223372036854775806 : index
      cf.cond_br %1, ^bb2, ^bb3
    ^bb2:  // pred: ^bb1
      aie.use_lock(%swiglu_out0_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w0_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in0_cons_buff_0, %swiglu_w0_cons_buff_0, %swiglu_w0_cons_buff_1, %swiglu_out0_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w0_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in0_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out0_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out0_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w0_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in0_cons_buff_1, %swiglu_w0_cons_buff_2, %swiglu_w0_cons_buff_0, %swiglu_out0_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w0_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in0_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out0_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out0_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w0_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in0_cons_buff_0, %swiglu_w0_cons_buff_1, %swiglu_w0_cons_buff_2, %swiglu_out0_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w0_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in0_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out0_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out0_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w0_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in0_cons_buff_1, %swiglu_w0_cons_buff_0, %swiglu_w0_cons_buff_1, %swiglu_out0_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w0_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in0_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out0_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out0_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w0_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in0_cons_buff_0, %swiglu_w0_cons_buff_2, %swiglu_w0_cons_buff_0, %swiglu_out0_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w0_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in0_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out0_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out0_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w0_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in0_cons_buff_1, %swiglu_w0_cons_buff_1, %swiglu_w0_cons_buff_2, %swiglu_out0_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w0_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in0_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out0_cons_lock_0, Release, 1)
      %2 = arith.addi %0, %c6 : index
      cf.br ^bb1(%2 : index)
    ^bb3:  // pred: ^bb1
      aie.use_lock(%swiglu_out0_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w0_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in0_cons_buff_0, %swiglu_w0_cons_buff_0, %swiglu_w0_cons_buff_1, %swiglu_out0_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w0_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in0_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out0_cons_lock_0, Release, 1)
      aie.end
    } {link_with = "swiglu.o"}
    %core_0_3 = aie.core(%tile_0_3) {
      %c0 = arith.constant 0 : index
      %c9223372036854775806 = arith.constant 9223372036854775806 : index
      %c6 = arith.constant 6 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb2
      %1 = arith.cmpi slt, %0, %c9223372036854775806 : index
      cf.cond_br %1, ^bb2, ^bb3
    ^bb2:  // pred: ^bb1
      aie.use_lock(%swiglu_out1_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in1_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w1_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in1_cons_buff_0, %swiglu_w1_cons_buff_0, %swiglu_w1_cons_buff_1, %swiglu_out1_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w1_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in1_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out1_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out1_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in1_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w1_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in1_cons_buff_1, %swiglu_w1_cons_buff_2, %swiglu_w1_cons_buff_0, %swiglu_out1_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w1_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in1_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out1_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out1_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in1_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w1_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in1_cons_buff_0, %swiglu_w1_cons_buff_1, %swiglu_w1_cons_buff_2, %swiglu_out1_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w1_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in1_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out1_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out1_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in1_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w1_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in1_cons_buff_1, %swiglu_w1_cons_buff_0, %swiglu_w1_cons_buff_1, %swiglu_out1_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w1_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in1_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out1_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out1_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in1_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w1_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in1_cons_buff_0, %swiglu_w1_cons_buff_2, %swiglu_w1_cons_buff_0, %swiglu_out1_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w1_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in1_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out1_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out1_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in1_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w1_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in1_cons_buff_1, %swiglu_w1_cons_buff_1, %swiglu_w1_cons_buff_2, %swiglu_out1_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w1_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in1_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out1_cons_lock_0, Release, 1)
      %2 = arith.addi %0, %c6 : index
      cf.br ^bb1(%2 : index)
    ^bb3:  // pred: ^bb1
      aie.use_lock(%swiglu_out1_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in1_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w1_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in1_cons_buff_0, %swiglu_w1_cons_buff_0, %swiglu_w1_cons_buff_1, %swiglu_out1_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w1_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in1_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out1_cons_lock_0, Release, 1)
      aie.end
    } {link_with = "swiglu.o"}
    %core_0_4 = aie.core(%tile_0_4) {
      %c0 = arith.constant 0 : index
      %c9223372036854775806 = arith.constant 9223372036854775806 : index
      %c6 = arith.constant 6 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb2
      %1 = arith.cmpi slt, %0, %c9223372036854775806 : index
      cf.cond_br %1, ^bb2, ^bb3
    ^bb2:  // pred: ^bb1
      aie.use_lock(%swiglu_out2_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in2_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w2_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in2_cons_buff_0, %swiglu_w2_cons_buff_0, %swiglu_w2_cons_buff_1, %swiglu_out2_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w2_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in2_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out2_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out2_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in2_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w2_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in2_cons_buff_1, %swiglu_w2_cons_buff_2, %swiglu_w2_cons_buff_0, %swiglu_out2_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w2_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in2_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out2_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out2_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in2_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w2_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in2_cons_buff_0, %swiglu_w2_cons_buff_1, %swiglu_w2_cons_buff_2, %swiglu_out2_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w2_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in2_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out2_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out2_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in2_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w2_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in2_cons_buff_1, %swiglu_w2_cons_buff_0, %swiglu_w2_cons_buff_1, %swiglu_out2_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w2_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in2_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out2_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out2_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in2_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w2_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in2_cons_buff_0, %swiglu_w2_cons_buff_2, %swiglu_w2_cons_buff_0, %swiglu_out2_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w2_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in2_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out2_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out2_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in2_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w2_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in2_cons_buff_1, %swiglu_w2_cons_buff_1, %swiglu_w2_cons_buff_2, %swiglu_out2_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w2_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in2_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out2_cons_lock_0, Release, 1)
      %2 = arith.addi %0, %c6 : index
      cf.br ^bb1(%2 : index)
    ^bb3:  // pred: ^bb1
      aie.use_lock(%swiglu_out2_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in2_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w2_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in2_cons_buff_0, %swiglu_w2_cons_buff_0, %swiglu_w2_cons_buff_1, %swiglu_out2_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w2_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in2_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out2_cons_lock_0, Release, 1)
      aie.end
    } {link_with = "swiglu.o"}
    %core_0_5 = aie.core(%tile_0_5) {
      %c0 = arith.constant 0 : index
      %c9223372036854775806 = arith.constant 9223372036854775806 : index
      %c6 = arith.constant 6 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb2
      %1 = arith.cmpi slt, %0, %c9223372036854775806 : index
      cf.cond_br %1, ^bb2, ^bb3
    ^bb2:  // pred: ^bb1
      aie.use_lock(%swiglu_out3_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in3_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w3_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in3_cons_buff_0, %swiglu_w3_cons_buff_0, %swiglu_w3_cons_buff_1, %swiglu_out3_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w3_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in3_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out3_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out3_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in3_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w3_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in3_cons_buff_1, %swiglu_w3_cons_buff_2, %swiglu_w3_cons_buff_0, %swiglu_out3_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w3_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in3_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out3_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out3_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in3_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w3_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in3_cons_buff_0, %swiglu_w3_cons_buff_1, %swiglu_w3_cons_buff_2, %swiglu_out3_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w3_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in3_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out3_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out3_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in3_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w3_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in3_cons_buff_1, %swiglu_w3_cons_buff_0, %swiglu_w3_cons_buff_1, %swiglu_out3_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w3_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in3_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out3_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out3_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in3_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w3_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in3_cons_buff_0, %swiglu_w3_cons_buff_2, %swiglu_w3_cons_buff_0, %swiglu_out3_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w3_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in3_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out3_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out3_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in3_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w3_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in3_cons_buff_1, %swiglu_w3_cons_buff_1, %swiglu_w3_cons_buff_2, %swiglu_out3_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w3_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in3_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out3_cons_lock_0, Release, 1)
      %2 = arith.addi %0, %c6 : index
      cf.br ^bb1(%2 : index)
    ^bb3:  // pred: ^bb1
      aie.use_lock(%swiglu_out3_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in3_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w3_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in3_cons_buff_0, %swiglu_w3_cons_buff_0, %swiglu_w3_cons_buff_1, %swiglu_out3_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w3_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in3_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out3_cons_lock_0, Release, 1)
      aie.end
    } {link_with = "swiglu.o"}
    %core_1_2 = aie.core(%tile_1_2) {
      %c0 = arith.constant 0 : index
      %c9223372036854775806 = arith.constant 9223372036854775806 : index
      %c6 = arith.constant 6 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb2
      %1 = arith.cmpi slt, %0, %c9223372036854775806 : index
      cf.cond_br %1, ^bb2, ^bb3
    ^bb2:  // pred: ^bb1
      aie.use_lock(%swiglu_out4_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in4_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w4_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in4_cons_buff_0, %swiglu_w4_cons_buff_0, %swiglu_w4_cons_buff_1, %swiglu_out4_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w4_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in4_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out4_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out4_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in4_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w4_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in4_cons_buff_1, %swiglu_w4_cons_buff_2, %swiglu_w4_cons_buff_0, %swiglu_out4_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w4_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in4_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out4_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out4_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in4_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w4_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in4_cons_buff_0, %swiglu_w4_cons_buff_1, %swiglu_w4_cons_buff_2, %swiglu_out4_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w4_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in4_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out4_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out4_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in4_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w4_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in4_cons_buff_1, %swiglu_w4_cons_buff_0, %swiglu_w4_cons_buff_1, %swiglu_out4_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w4_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in4_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out4_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out4_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in4_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w4_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in4_cons_buff_0, %swiglu_w4_cons_buff_2, %swiglu_w4_cons_buff_0, %swiglu_out4_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w4_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in4_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out4_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out4_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in4_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w4_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in4_cons_buff_1, %swiglu_w4_cons_buff_1, %swiglu_w4_cons_buff_2, %swiglu_out4_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w4_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in4_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out4_cons_lock_0, Release, 1)
      %2 = arith.addi %0, %c6 : index
      cf.br ^bb1(%2 : index)
    ^bb3:  // pred: ^bb1
      aie.use_lock(%swiglu_out4_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in4_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w4_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in4_cons_buff_0, %swiglu_w4_cons_buff_0, %swiglu_w4_cons_buff_1, %swiglu_out4_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w4_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in4_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out4_cons_lock_0, Release, 1)
      aie.end
    } {link_with = "swiglu.o"}
    %core_1_3 = aie.core(%tile_1_3) {
      %c0 = arith.constant 0 : index
      %c9223372036854775806 = arith.constant 9223372036854775806 : index
      %c6 = arith.constant 6 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb2
      %1 = arith.cmpi slt, %0, %c9223372036854775806 : index
      cf.cond_br %1, ^bb2, ^bb3
    ^bb2:  // pred: ^bb1
      aie.use_lock(%swiglu_out5_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in5_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w5_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in5_cons_buff_0, %swiglu_w5_cons_buff_0, %swiglu_w5_cons_buff_1, %swiglu_out5_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w5_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in5_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out5_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out5_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in5_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w5_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in5_cons_buff_1, %swiglu_w5_cons_buff_2, %swiglu_w5_cons_buff_0, %swiglu_out5_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w5_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in5_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out5_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out5_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in5_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w5_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in5_cons_buff_0, %swiglu_w5_cons_buff_1, %swiglu_w5_cons_buff_2, %swiglu_out5_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w5_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in5_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out5_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out5_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in5_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w5_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in5_cons_buff_1, %swiglu_w5_cons_buff_0, %swiglu_w5_cons_buff_1, %swiglu_out5_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w5_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in5_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out5_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out5_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in5_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w5_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in5_cons_buff_0, %swiglu_w5_cons_buff_2, %swiglu_w5_cons_buff_0, %swiglu_out5_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w5_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in5_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out5_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out5_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in5_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w5_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in5_cons_buff_1, %swiglu_w5_cons_buff_1, %swiglu_w5_cons_buff_2, %swiglu_out5_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w5_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in5_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out5_cons_lock_0, Release, 1)
      %2 = arith.addi %0, %c6 : index
      cf.br ^bb1(%2 : index)
    ^bb3:  // pred: ^bb1
      aie.use_lock(%swiglu_out5_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in5_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w5_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in5_cons_buff_0, %swiglu_w5_cons_buff_0, %swiglu_w5_cons_buff_1, %swiglu_out5_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w5_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in5_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out5_cons_lock_0, Release, 1)
      aie.end
    } {link_with = "swiglu.o"}
    %core_1_4 = aie.core(%tile_1_4) {
      %c0 = arith.constant 0 : index
      %c9223372036854775806 = arith.constant 9223372036854775806 : index
      %c6 = arith.constant 6 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb2
      %1 = arith.cmpi slt, %0, %c9223372036854775806 : index
      cf.cond_br %1, ^bb2, ^bb3
    ^bb2:  // pred: ^bb1
      aie.use_lock(%swiglu_out6_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in6_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w6_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in6_cons_buff_0, %swiglu_w6_cons_buff_0, %swiglu_w6_cons_buff_1, %swiglu_out6_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w6_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in6_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out6_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out6_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in6_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w6_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in6_cons_buff_1, %swiglu_w6_cons_buff_2, %swiglu_w6_cons_buff_0, %swiglu_out6_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w6_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in6_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out6_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out6_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in6_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w6_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in6_cons_buff_0, %swiglu_w6_cons_buff_1, %swiglu_w6_cons_buff_2, %swiglu_out6_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w6_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in6_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out6_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out6_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in6_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w6_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in6_cons_buff_1, %swiglu_w6_cons_buff_0, %swiglu_w6_cons_buff_1, %swiglu_out6_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w6_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in6_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out6_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out6_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in6_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w6_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in6_cons_buff_0, %swiglu_w6_cons_buff_2, %swiglu_w6_cons_buff_0, %swiglu_out6_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w6_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in6_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out6_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out6_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in6_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w6_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in6_cons_buff_1, %swiglu_w6_cons_buff_1, %swiglu_w6_cons_buff_2, %swiglu_out6_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w6_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in6_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out6_cons_lock_0, Release, 1)
      %2 = arith.addi %0, %c6 : index
      cf.br ^bb1(%2 : index)
    ^bb3:  // pred: ^bb1
      aie.use_lock(%swiglu_out6_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in6_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w6_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in6_cons_buff_0, %swiglu_w6_cons_buff_0, %swiglu_w6_cons_buff_1, %swiglu_out6_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w6_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in6_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out6_cons_lock_0, Release, 1)
      aie.end
    } {link_with = "swiglu.o"}
    %core_1_5 = aie.core(%tile_1_5) {
      %c0 = arith.constant 0 : index
      %c9223372036854775806 = arith.constant 9223372036854775806 : index
      %c6 = arith.constant 6 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb2
      %1 = arith.cmpi slt, %0, %c9223372036854775806 : index
      cf.cond_br %1, ^bb2, ^bb3
    ^bb2:  // pred: ^bb1
      aie.use_lock(%swiglu_out7_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in7_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w7_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in7_cons_buff_0, %swiglu_w7_cons_buff_0, %swiglu_w7_cons_buff_1, %swiglu_out7_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w7_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in7_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out7_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out7_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in7_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w7_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in7_cons_buff_1, %swiglu_w7_cons_buff_2, %swiglu_w7_cons_buff_0, %swiglu_out7_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w7_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in7_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out7_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out7_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in7_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w7_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in7_cons_buff_0, %swiglu_w7_cons_buff_1, %swiglu_w7_cons_buff_2, %swiglu_out7_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w7_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in7_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out7_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out7_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in7_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w7_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in7_cons_buff_1, %swiglu_w7_cons_buff_0, %swiglu_w7_cons_buff_1, %swiglu_out7_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w7_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in7_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out7_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out7_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in7_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w7_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in7_cons_buff_0, %swiglu_w7_cons_buff_2, %swiglu_w7_cons_buff_0, %swiglu_out7_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w7_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in7_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out7_cons_lock_0, Release, 1)
      aie.use_lock(%swiglu_out7_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in7_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w7_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in7_cons_buff_1, %swiglu_w7_cons_buff_1, %swiglu_w7_cons_buff_2, %swiglu_out7_buff_1) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w7_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in7_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out7_cons_lock_0, Release, 1)
      %2 = arith.addi %0, %c6 : index
      cf.br ^bb1(%2 : index)
    ^bb3:  // pred: ^bb1
      aie.use_lock(%swiglu_out7_prod_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_in7_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%swiglu_w7_cons_cons_lock_0, AcquireGreaterEqual, 2)
      func.call @swiglu_bf16(%swiglu_in7_cons_buff_0, %swiglu_w7_cons_buff_0, %swiglu_w7_cons_buff_1, %swiglu_out7_buff_0) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>) -> ()
      aie.use_lock(%swiglu_w7_cons_prod_lock_0, Release, 2)
      aie.use_lock(%swiglu_in7_cons_prod_lock_0, Release, 1)
      aie.use_lock(%swiglu_out7_cons_lock_0, Release, 1)
      aie.end
    } {link_with = "swiglu.o"}
    aie.runtime_sequence(%arg0: memref<11264xbf16>, %arg1: memref<22528xbf16>, %arg2: memref<11264xbf16>) {
      %0 = aiex.dma_configure_task_for @swiglu_in0_shim_alloc {
        aie.dma_bd(%arg0 : memref<11264xbf16>, 0, 1408, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1408, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%0)
      %1 = aiex.dma_configure_task_for @swiglu_w0_shim_alloc {
        aie.dma_bd(%arg1 : memref<22528xbf16>, 0, 2816, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 2816, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%1)
      %2 = aiex.dma_configure_task_for @swiglu_in1_shim_alloc {
        aie.dma_bd(%arg0 : memref<11264xbf16>, 1408, 1408, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1408, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%2)
      %3 = aiex.dma_configure_task_for @swiglu_w1_shim_alloc {
        aie.dma_bd(%arg1 : memref<22528xbf16>, 2816, 2816, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 2816, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%3)
      %4 = aiex.dma_configure_task_for @swiglu_in2_shim_alloc {
        aie.dma_bd(%arg0 : memref<11264xbf16>, 2816, 1408, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1408, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%4)
      %5 = aiex.dma_configure_task_for @swiglu_w2_shim_alloc {
        aie.dma_bd(%arg1 : memref<22528xbf16>, 5632, 2816, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 2816, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%5)
      %6 = aiex.dma_configure_task_for @swiglu_in3_shim_alloc {
        aie.dma_bd(%arg0 : memref<11264xbf16>, 4224, 1408, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1408, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%6)
      %7 = aiex.dma_configure_task_for @swiglu_w3_shim_alloc {
        aie.dma_bd(%arg1 : memref<22528xbf16>, 8448, 2816, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 2816, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%7)
      %8 = aiex.dma_configure_task_for @swiglu_in4_shim_alloc {
        aie.dma_bd(%arg0 : memref<11264xbf16>, 5632, 1408, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1408, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%8)
      %9 = aiex.dma_configure_task_for @swiglu_w4_shim_alloc {
        aie.dma_bd(%arg1 : memref<22528xbf16>, 11264, 2816, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 2816, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%9)
      %10 = aiex.dma_configure_task_for @swiglu_in5_shim_alloc {
        aie.dma_bd(%arg0 : memref<11264xbf16>, 7040, 1408, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1408, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%10)
      %11 = aiex.dma_configure_task_for @swiglu_w5_shim_alloc {
        aie.dma_bd(%arg1 : memref<22528xbf16>, 14080, 2816, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 2816, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%11)
      %12 = aiex.dma_configure_task_for @swiglu_in6_shim_alloc {
        aie.dma_bd(%arg0 : memref<11264xbf16>, 8448, 1408, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1408, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%12)
      %13 = aiex.dma_configure_task_for @swiglu_w6_shim_alloc {
        aie.dma_bd(%arg1 : memref<22528xbf16>, 16896, 2816, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 2816, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%13)
      %14 = aiex.dma_configure_task_for @swiglu_in7_shim_alloc {
        aie.dma_bd(%arg0 : memref<11264xbf16>, 9856, 1408, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1408, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%14)
      %15 = aiex.dma_configure_task_for @swiglu_w7_shim_alloc {
        aie.dma_bd(%arg1 : memref<22528xbf16>, 19712, 2816, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 2816, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%15)
      %16 = aiex.dma_configure_task_for @swiglu_out0_shim_alloc {
        aie.dma_bd(%arg2 : memref<11264xbf16>, 0, 1408, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1408, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      } {issue_token = true}
      aiex.dma_start_task(%16)
      %17 = aiex.dma_configure_task_for @swiglu_out1_shim_alloc {
        aie.dma_bd(%arg2 : memref<11264xbf16>, 1408, 1408, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1408, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      } {issue_token = true}
      aiex.dma_start_task(%17)
      %18 = aiex.dma_configure_task_for @swiglu_out2_shim_alloc {
        aie.dma_bd(%arg2 : memref<11264xbf16>, 2816, 1408, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1408, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      } {issue_token = true}
      aiex.dma_start_task(%18)
      %19 = aiex.dma_configure_task_for @swiglu_out3_shim_alloc {
        aie.dma_bd(%arg2 : memref<11264xbf16>, 4224, 1408, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1408, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      } {issue_token = true}
      aiex.dma_start_task(%19)
      %20 = aiex.dma_configure_task_for @swiglu_out4_shim_alloc {
        aie.dma_bd(%arg2 : memref<11264xbf16>, 5632, 1408, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1408, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      } {issue_token = true}
      aiex.dma_start_task(%20)
      %21 = aiex.dma_configure_task_for @swiglu_out5_shim_alloc {
        aie.dma_bd(%arg2 : memref<11264xbf16>, 7040, 1408, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1408, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      } {issue_token = true}
      aiex.dma_start_task(%21)
      %22 = aiex.dma_configure_task_for @swiglu_out6_shim_alloc {
        aie.dma_bd(%arg2 : memref<11264xbf16>, 8448, 1408, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1408, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      } {issue_token = true}
      aiex.dma_start_task(%22)
      %23 = aiex.dma_configure_task_for @swiglu_out7_shim_alloc {
        aie.dma_bd(%arg2 : memref<11264xbf16>, 9856, 1408, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1408, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      } {issue_token = true}
      aiex.dma_start_task(%23)
      aiex.dma_await_task(%16)
      aiex.dma_await_task(%17)
      aiex.dma_await_task(%18)
      aiex.dma_await_task(%19)
      aiex.dma_await_task(%20)
      aiex.dma_await_task(%21)
      aiex.dma_await_task(%22)
      aiex.dma_await_task(%23)
      aiex.dma_free_task(%0)
      aiex.dma_free_task(%1)
      aiex.dma_free_task(%2)
      aiex.dma_free_task(%3)
      aiex.dma_free_task(%4)
      aiex.dma_free_task(%5)
      aiex.dma_free_task(%6)
      aiex.dma_free_task(%7)
      aiex.dma_free_task(%8)
      aiex.dma_free_task(%9)
      aiex.dma_free_task(%10)
      aiex.dma_free_task(%11)
      aiex.dma_free_task(%12)
      aiex.dma_free_task(%13)
      aiex.dma_free_task(%14)
      aiex.dma_free_task(%15)
    }
    aie.shim_dma_allocation @swiglu_in0_shim_alloc(%shim_noc_tile_0_0, MM2S, 0)
    %mem_0_2 = aie.mem(%tile_0_2) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb3)
    ^bb1:  // 2 preds: ^bb0, ^bb2
      aie.use_lock(%swiglu_in0_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_in0_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%swiglu_in0_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb2
    ^bb2:  // pred: ^bb1
      aie.use_lock(%swiglu_in0_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_in0_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%swiglu_in0_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb3:  // pred: ^bb0
      %1 = aie.dma_start(MM2S, 0, ^bb4, ^bb6)
    ^bb4:  // 2 preds: ^bb3, ^bb5
      aie.use_lock(%swiglu_out0_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_out0_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 2 : i32, next_bd_id = 3 : i32}
      aie.use_lock(%swiglu_out0_prod_lock_0, Release, 1)
      aie.next_bd ^bb5
    ^bb5:  // pred: ^bb4
      aie.use_lock(%swiglu_out0_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_out0_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 3 : i32, next_bd_id = 2 : i32}
      aie.use_lock(%swiglu_out0_prod_lock_0, Release, 1)
      aie.next_bd ^bb4
    ^bb6:  // pred: ^bb3
      %2 = aie.dma_start(S2MM, 1, ^bb7, ^bb10)
    ^bb7:  // 2 preds: ^bb6, ^bb9
      aie.use_lock(%swiglu_w0_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w0_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 4 : i32, next_bd_id = 5 : i32}
      aie.use_lock(%swiglu_w0_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb8
    ^bb8:  // pred: ^bb7
      aie.use_lock(%swiglu_w0_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w0_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 5 : i32, next_bd_id = 6 : i32}
      aie.use_lock(%swiglu_w0_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb9
    ^bb9:  // pred: ^bb8
      aie.use_lock(%swiglu_w0_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w0_cons_buff_2 : memref<1024xbf16>, 0, 1024) {bd_id = 6 : i32, next_bd_id = 4 : i32}
      aie.use_lock(%swiglu_w0_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb7
    ^bb10:  // pred: ^bb6
      aie.end
    }
    aie.shim_dma_allocation @swiglu_in1_shim_alloc(%shim_noc_tile_0_0, MM2S, 1)
    %mem_0_3 = aie.mem(%tile_0_3) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb3)
    ^bb1:  // 2 preds: ^bb0, ^bb2
      aie.use_lock(%swiglu_in1_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_in1_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%swiglu_in1_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb2
    ^bb2:  // pred: ^bb1
      aie.use_lock(%swiglu_in1_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_in1_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%swiglu_in1_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb3:  // pred: ^bb0
      %1 = aie.dma_start(MM2S, 0, ^bb4, ^bb6)
    ^bb4:  // 2 preds: ^bb3, ^bb5
      aie.use_lock(%swiglu_out1_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_out1_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 2 : i32, next_bd_id = 3 : i32}
      aie.use_lock(%swiglu_out1_prod_lock_0, Release, 1)
      aie.next_bd ^bb5
    ^bb5:  // pred: ^bb4
      aie.use_lock(%swiglu_out1_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_out1_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 3 : i32, next_bd_id = 2 : i32}
      aie.use_lock(%swiglu_out1_prod_lock_0, Release, 1)
      aie.next_bd ^bb4
    ^bb6:  // pred: ^bb3
      %2 = aie.dma_start(S2MM, 1, ^bb7, ^bb10)
    ^bb7:  // 2 preds: ^bb6, ^bb9
      aie.use_lock(%swiglu_w1_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w1_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 4 : i32, next_bd_id = 5 : i32}
      aie.use_lock(%swiglu_w1_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb8
    ^bb8:  // pred: ^bb7
      aie.use_lock(%swiglu_w1_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w1_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 5 : i32, next_bd_id = 6 : i32}
      aie.use_lock(%swiglu_w1_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb9
    ^bb9:  // pred: ^bb8
      aie.use_lock(%swiglu_w1_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w1_cons_buff_2 : memref<1024xbf16>, 0, 1024) {bd_id = 6 : i32, next_bd_id = 4 : i32}
      aie.use_lock(%swiglu_w1_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb7
    ^bb10:  // pred: ^bb6
      aie.end
    }
    aie.shim_dma_allocation @swiglu_in2_shim_alloc(%shim_noc_tile_1_0, MM2S, 0)
    %mem_0_4 = aie.mem(%tile_0_4) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb3)
    ^bb1:  // 2 preds: ^bb0, ^bb2
      aie.use_lock(%swiglu_in2_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_in2_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%swiglu_in2_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb2
    ^bb2:  // pred: ^bb1
      aie.use_lock(%swiglu_in2_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_in2_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%swiglu_in2_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb3:  // pred: ^bb0
      %1 = aie.dma_start(MM2S, 0, ^bb4, ^bb6)
    ^bb4:  // 2 preds: ^bb3, ^bb5
      aie.use_lock(%swiglu_out2_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_out2_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 2 : i32, next_bd_id = 3 : i32}
      aie.use_lock(%swiglu_out2_prod_lock_0, Release, 1)
      aie.next_bd ^bb5
    ^bb5:  // pred: ^bb4
      aie.use_lock(%swiglu_out2_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_out2_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 3 : i32, next_bd_id = 2 : i32}
      aie.use_lock(%swiglu_out2_prod_lock_0, Release, 1)
      aie.next_bd ^bb4
    ^bb6:  // pred: ^bb3
      %2 = aie.dma_start(S2MM, 1, ^bb7, ^bb10)
    ^bb7:  // 2 preds: ^bb6, ^bb9
      aie.use_lock(%swiglu_w2_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w2_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 4 : i32, next_bd_id = 5 : i32}
      aie.use_lock(%swiglu_w2_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb8
    ^bb8:  // pred: ^bb7
      aie.use_lock(%swiglu_w2_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w2_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 5 : i32, next_bd_id = 6 : i32}
      aie.use_lock(%swiglu_w2_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb9
    ^bb9:  // pred: ^bb8
      aie.use_lock(%swiglu_w2_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w2_cons_buff_2 : memref<1024xbf16>, 0, 1024) {bd_id = 6 : i32, next_bd_id = 4 : i32}
      aie.use_lock(%swiglu_w2_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb7
    ^bb10:  // pred: ^bb6
      aie.end
    }
    aie.shim_dma_allocation @swiglu_in3_shim_alloc(%shim_noc_tile_1_0, MM2S, 1)
    %mem_0_5 = aie.mem(%tile_0_5) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb3)
    ^bb1:  // 2 preds: ^bb0, ^bb2
      aie.use_lock(%swiglu_in3_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_in3_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%swiglu_in3_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb2
    ^bb2:  // pred: ^bb1
      aie.use_lock(%swiglu_in3_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_in3_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%swiglu_in3_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb3:  // pred: ^bb0
      %1 = aie.dma_start(MM2S, 0, ^bb4, ^bb6)
    ^bb4:  // 2 preds: ^bb3, ^bb5
      aie.use_lock(%swiglu_out3_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_out3_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 2 : i32, next_bd_id = 3 : i32}
      aie.use_lock(%swiglu_out3_prod_lock_0, Release, 1)
      aie.next_bd ^bb5
    ^bb5:  // pred: ^bb4
      aie.use_lock(%swiglu_out3_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_out3_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 3 : i32, next_bd_id = 2 : i32}
      aie.use_lock(%swiglu_out3_prod_lock_0, Release, 1)
      aie.next_bd ^bb4
    ^bb6:  // pred: ^bb3
      %2 = aie.dma_start(S2MM, 1, ^bb7, ^bb10)
    ^bb7:  // 2 preds: ^bb6, ^bb9
      aie.use_lock(%swiglu_w3_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w3_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 4 : i32, next_bd_id = 5 : i32}
      aie.use_lock(%swiglu_w3_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb8
    ^bb8:  // pred: ^bb7
      aie.use_lock(%swiglu_w3_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w3_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 5 : i32, next_bd_id = 6 : i32}
      aie.use_lock(%swiglu_w3_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb9
    ^bb9:  // pred: ^bb8
      aie.use_lock(%swiglu_w3_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w3_cons_buff_2 : memref<1024xbf16>, 0, 1024) {bd_id = 6 : i32, next_bd_id = 4 : i32}
      aie.use_lock(%swiglu_w3_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb7
    ^bb10:  // pred: ^bb6
      aie.end
    }
    aie.shim_dma_allocation @swiglu_in4_shim_alloc(%shim_noc_tile_2_0, MM2S, 0)
    %mem_1_2 = aie.mem(%tile_1_2) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb3)
    ^bb1:  // 2 preds: ^bb0, ^bb2
      aie.use_lock(%swiglu_in4_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_in4_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%swiglu_in4_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb2
    ^bb2:  // pred: ^bb1
      aie.use_lock(%swiglu_in4_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_in4_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%swiglu_in4_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb3:  // pred: ^bb0
      %1 = aie.dma_start(MM2S, 0, ^bb4, ^bb6)
    ^bb4:  // 2 preds: ^bb3, ^bb5
      aie.use_lock(%swiglu_out4_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_out4_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 2 : i32, next_bd_id = 3 : i32}
      aie.use_lock(%swiglu_out4_prod_lock_0, Release, 1)
      aie.next_bd ^bb5
    ^bb5:  // pred: ^bb4
      aie.use_lock(%swiglu_out4_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_out4_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 3 : i32, next_bd_id = 2 : i32}
      aie.use_lock(%swiglu_out4_prod_lock_0, Release, 1)
      aie.next_bd ^bb4
    ^bb6:  // pred: ^bb3
      %2 = aie.dma_start(S2MM, 1, ^bb7, ^bb10)
    ^bb7:  // 2 preds: ^bb6, ^bb9
      aie.use_lock(%swiglu_w4_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w4_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 4 : i32, next_bd_id = 5 : i32}
      aie.use_lock(%swiglu_w4_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb8
    ^bb8:  // pred: ^bb7
      aie.use_lock(%swiglu_w4_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w4_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 5 : i32, next_bd_id = 6 : i32}
      aie.use_lock(%swiglu_w4_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb9
    ^bb9:  // pred: ^bb8
      aie.use_lock(%swiglu_w4_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w4_cons_buff_2 : memref<1024xbf16>, 0, 1024) {bd_id = 6 : i32, next_bd_id = 4 : i32}
      aie.use_lock(%swiglu_w4_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb7
    ^bb10:  // pred: ^bb6
      aie.end
    }
    aie.shim_dma_allocation @swiglu_in5_shim_alloc(%shim_noc_tile_2_0, MM2S, 1)
    %mem_1_3 = aie.mem(%tile_1_3) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb3)
    ^bb1:  // 2 preds: ^bb0, ^bb2
      aie.use_lock(%swiglu_in5_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_in5_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%swiglu_in5_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb2
    ^bb2:  // pred: ^bb1
      aie.use_lock(%swiglu_in5_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_in5_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%swiglu_in5_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb3:  // pred: ^bb0
      %1 = aie.dma_start(MM2S, 0, ^bb4, ^bb6)
    ^bb4:  // 2 preds: ^bb3, ^bb5
      aie.use_lock(%swiglu_out5_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_out5_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 2 : i32, next_bd_id = 3 : i32}
      aie.use_lock(%swiglu_out5_prod_lock_0, Release, 1)
      aie.next_bd ^bb5
    ^bb5:  // pred: ^bb4
      aie.use_lock(%swiglu_out5_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_out5_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 3 : i32, next_bd_id = 2 : i32}
      aie.use_lock(%swiglu_out5_prod_lock_0, Release, 1)
      aie.next_bd ^bb4
    ^bb6:  // pred: ^bb3
      %2 = aie.dma_start(S2MM, 1, ^bb7, ^bb10)
    ^bb7:  // 2 preds: ^bb6, ^bb9
      aie.use_lock(%swiglu_w5_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w5_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 4 : i32, next_bd_id = 5 : i32}
      aie.use_lock(%swiglu_w5_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb8
    ^bb8:  // pred: ^bb7
      aie.use_lock(%swiglu_w5_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w5_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 5 : i32, next_bd_id = 6 : i32}
      aie.use_lock(%swiglu_w5_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb9
    ^bb9:  // pred: ^bb8
      aie.use_lock(%swiglu_w5_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w5_cons_buff_2 : memref<1024xbf16>, 0, 1024) {bd_id = 6 : i32, next_bd_id = 4 : i32}
      aie.use_lock(%swiglu_w5_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb7
    ^bb10:  // pred: ^bb6
      aie.end
    }
    aie.shim_dma_allocation @swiglu_in6_shim_alloc(%shim_noc_tile_3_0, MM2S, 0)
    %mem_1_4 = aie.mem(%tile_1_4) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb3)
    ^bb1:  // 2 preds: ^bb0, ^bb2
      aie.use_lock(%swiglu_in6_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_in6_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%swiglu_in6_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb2
    ^bb2:  // pred: ^bb1
      aie.use_lock(%swiglu_in6_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_in6_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%swiglu_in6_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb3:  // pred: ^bb0
      %1 = aie.dma_start(MM2S, 0, ^bb4, ^bb6)
    ^bb4:  // 2 preds: ^bb3, ^bb5
      aie.use_lock(%swiglu_out6_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_out6_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 2 : i32, next_bd_id = 3 : i32}
      aie.use_lock(%swiglu_out6_prod_lock_0, Release, 1)
      aie.next_bd ^bb5
    ^bb5:  // pred: ^bb4
      aie.use_lock(%swiglu_out6_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_out6_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 3 : i32, next_bd_id = 2 : i32}
      aie.use_lock(%swiglu_out6_prod_lock_0, Release, 1)
      aie.next_bd ^bb4
    ^bb6:  // pred: ^bb3
      %2 = aie.dma_start(S2MM, 1, ^bb7, ^bb10)
    ^bb7:  // 2 preds: ^bb6, ^bb9
      aie.use_lock(%swiglu_w6_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w6_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 4 : i32, next_bd_id = 5 : i32}
      aie.use_lock(%swiglu_w6_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb8
    ^bb8:  // pred: ^bb7
      aie.use_lock(%swiglu_w6_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w6_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 5 : i32, next_bd_id = 6 : i32}
      aie.use_lock(%swiglu_w6_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb9
    ^bb9:  // pred: ^bb8
      aie.use_lock(%swiglu_w6_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w6_cons_buff_2 : memref<1024xbf16>, 0, 1024) {bd_id = 6 : i32, next_bd_id = 4 : i32}
      aie.use_lock(%swiglu_w6_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb7
    ^bb10:  // pred: ^bb6
      aie.end
    }
    aie.shim_dma_allocation @swiglu_in7_shim_alloc(%shim_noc_tile_3_0, MM2S, 1)
    %mem_1_5 = aie.mem(%tile_1_5) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb3)
    ^bb1:  // 2 preds: ^bb0, ^bb2
      aie.use_lock(%swiglu_in7_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_in7_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%swiglu_in7_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb2
    ^bb2:  // pred: ^bb1
      aie.use_lock(%swiglu_in7_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_in7_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%swiglu_in7_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb3:  // pred: ^bb0
      %1 = aie.dma_start(MM2S, 0, ^bb4, ^bb6)
    ^bb4:  // 2 preds: ^bb3, ^bb5
      aie.use_lock(%swiglu_out7_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_out7_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 2 : i32, next_bd_id = 3 : i32}
      aie.use_lock(%swiglu_out7_prod_lock_0, Release, 1)
      aie.next_bd ^bb5
    ^bb5:  // pred: ^bb4
      aie.use_lock(%swiglu_out7_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_out7_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 3 : i32, next_bd_id = 2 : i32}
      aie.use_lock(%swiglu_out7_prod_lock_0, Release, 1)
      aie.next_bd ^bb4
    ^bb6:  // pred: ^bb3
      %2 = aie.dma_start(S2MM, 1, ^bb7, ^bb10)
    ^bb7:  // 2 preds: ^bb6, ^bb9
      aie.use_lock(%swiglu_w7_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w7_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 4 : i32, next_bd_id = 5 : i32}
      aie.use_lock(%swiglu_w7_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb8
    ^bb8:  // pred: ^bb7
      aie.use_lock(%swiglu_w7_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w7_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 5 : i32, next_bd_id = 6 : i32}
      aie.use_lock(%swiglu_w7_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb9
    ^bb9:  // pred: ^bb8
      aie.use_lock(%swiglu_w7_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%swiglu_w7_cons_buff_2 : memref<1024xbf16>, 0, 1024) {bd_id = 6 : i32, next_bd_id = 4 : i32}
      aie.use_lock(%swiglu_w7_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb7
    ^bb10:  // pred: ^bb6
      aie.end
    }
    aie.shim_dma_allocation @swiglu_out0_shim_alloc(%shim_noc_tile_0_0, S2MM, 0)
    aie.shim_dma_allocation @swiglu_out1_shim_alloc(%shim_noc_tile_0_0, S2MM, 1)
    aie.shim_dma_allocation @swiglu_out2_shim_alloc(%shim_noc_tile_1_0, S2MM, 0)
    aie.shim_dma_allocation @swiglu_out3_shim_alloc(%shim_noc_tile_1_0, S2MM, 1)
    aie.shim_dma_allocation @swiglu_out4_shim_alloc(%shim_noc_tile_2_0, S2MM, 0)
    aie.shim_dma_allocation @swiglu_out5_shim_alloc(%shim_noc_tile_2_0, S2MM, 1)
    aie.shim_dma_allocation @swiglu_out6_shim_alloc(%shim_noc_tile_3_0, S2MM, 0)
    aie.shim_dma_allocation @swiglu_out7_shim_alloc(%shim_noc_tile_3_0, S2MM, 1)
    aie.shim_dma_allocation @swiglu_w0_shim_alloc(%shim_noc_tile_4_0, MM2S, 0)
    aie.shim_dma_allocation @swiglu_w1_shim_alloc(%shim_noc_tile_4_0, MM2S, 1)
    aie.shim_dma_allocation @swiglu_w2_shim_alloc(%shim_noc_tile_5_0, MM2S, 0)
    aie.shim_dma_allocation @swiglu_w3_shim_alloc(%shim_noc_tile_5_0, MM2S, 1)
    aie.shim_dma_allocation @swiglu_w4_shim_alloc(%shim_noc_tile_6_0, MM2S, 0)
    aie.shim_dma_allocation @swiglu_w5_shim_alloc(%shim_noc_tile_6_0, MM2S, 1)
    aie.shim_dma_allocation @swiglu_w6_shim_alloc(%shim_noc_tile_7_0, MM2S, 0)
    aie.shim_dma_allocation @swiglu_w7_shim_alloc(%shim_noc_tile_7_0, MM2S, 1)
    aie.packet_flow(15) {
      aie.packet_source<%shim_noc_tile_0_0, TileControl : 0>
      aie.packet_dest<%shim_noc_tile_0_0, South : 0>
    } {keep_pkt_header = true, priority_route = true}
    aie.packet_flow(15) {
      aie.packet_source<%shim_noc_tile_1_0, TileControl : 0>
      aie.packet_dest<%shim_noc_tile_1_0, South : 0>
    } {keep_pkt_header = true, priority_route = true}
    aie.packet_flow(15) {
      aie.packet_source<%shim_noc_tile_2_0, TileControl : 0>
      aie.packet_dest<%shim_noc_tile_2_0, South : 0>
    } {keep_pkt_header = true, priority_route = true}
    aie.packet_flow(15) {
      aie.packet_source<%shim_noc_tile_3_0, TileControl : 0>
      aie.packet_dest<%shim_noc_tile_3_0, South : 0>
    } {keep_pkt_header = true, priority_route = true}
    aie.packet_flow(15) {
      aie.packet_source<%shim_noc_tile_4_0, TileControl : 0>
      aie.packet_dest<%shim_noc_tile_4_0, South : 0>
    } {keep_pkt_header = true, priority_route = true}
    aie.packet_flow(15) {
      aie.packet_source<%shim_noc_tile_5_0, TileControl : 0>
      aie.packet_dest<%shim_noc_tile_5_0, South : 0>
    } {keep_pkt_header = true, priority_route = true}
    aie.packet_flow(15) {
      aie.packet_source<%shim_noc_tile_6_0, TileControl : 0>
      aie.packet_dest<%shim_noc_tile_6_0, South : 0>
    } {keep_pkt_header = true, priority_route = true}
    aie.packet_flow(15) {
      aie.packet_source<%shim_noc_tile_7_0, TileControl : 0>
      aie.packet_dest<%shim_noc_tile_7_0, South : 0>
    } {keep_pkt_header = true, priority_route = true}
    %switchbox_0_0 = aie.switchbox(%shim_noc_tile_0_0) {
      aie.connect<South : 3, North : 1>
      aie.connect<South : 7, North : 2>
      aie.connect<North : 1, South : 2>
      aie.connect<North : 3, South : 3>
      aie.connect<North : 0, East : 0>
      %0 = aie.amsel<5> (3)
      %1 = aie.masterset(South : 0, %0) {keep_pkt_header = true}
      aie.packet_rules(TileControl : 0) {
        aie.rule(31, 15, %0)
      }
    }
    %shim_mux_0_0 = aie.shim_mux(%shim_noc_tile_0_0) {
      aie.connect<DMA : 0, North : 3>
      aie.connect<DMA : 1, North : 7>
      aie.connect<North : 2, DMA : 0>
      aie.connect<North : 3, DMA : 1>
    }
    %mem_tile_0_1 = aie.tile(0, 1)
    %switchbox_0_1 = aie.switchbox(%mem_tile_0_1) {
      aie.connect<South : 1, North : 1>
      aie.connect<South : 2, North : 2>
      aie.connect<North : 1, South : 1>
      aie.connect<North : 3, South : 3>
      aie.connect<North : 0, South : 0>
    }
    %switchbox_0_2 = aie.switchbox(%tile_0_2) {
      aie.connect<South : 1, DMA : 0>
      aie.connect<South : 2, North : 0>
      aie.connect<East : 0, North : 5>
      aie.connect<DMA : 0, South : 1>
      aie.connect<North : 1, South : 3>
      aie.connect<North : 0, South : 0>
      aie.connect<East : 3, DMA : 1>
    }
    %switchbox_0_3 = aie.switchbox(%tile_0_3) {
      aie.connect<South : 0, DMA : 0>
      aie.connect<South : 5, North : 4>
      aie.connect<DMA : 0, South : 1>
      aie.connect<North : 0, South : 0>
      aie.connect<East : 0, DMA : 1>
    }
    %switchbox_0_4 = aie.switchbox(%tile_0_4) {
      aie.connect<South : 4, DMA : 0>
      aie.connect<DMA : 0, East : 0>
      aie.connect<North : 0, South : 0>
      aie.connect<East : 3, DMA : 1>
    }
    %switchbox_1_0 = aie.switchbox(%shim_noc_tile_1_0) {
      aie.connect<South : 3, North : 1>
      aie.connect<South : 7, North : 5>
      aie.connect<East : 2, North : 3>
      aie.connect<East : 1, North : 2>
      aie.connect<North : 1, South : 2>
      aie.connect<West : 0, South : 3>
      aie.connect<North : 3, East : 1>
      aie.connect<East : 0, North : 0>
      %0 = aie.amsel<5> (3)
      %1 = aie.masterset(South : 0, %0) {keep_pkt_header = true}
      aie.packet_rules(TileControl : 0) {
        aie.rule(31, 15, %0)
      }
    }
    %shim_mux_1_0 = aie.shim_mux(%shim_noc_tile_1_0) {
      aie.connect<DMA : 0, North : 3>
      aie.connect<DMA : 1, North : 7>
      aie.connect<North : 2, DMA : 0>
      aie.connect<North : 3, DMA : 1>
    }
    %mem_tile_1_1 = aie.tile(1, 1)
    %switchbox_1_1 = aie.switchbox(%mem_tile_1_1) {
      aie.connect<South : 1, North : 1>
      aie.connect<South : 5, North : 5>
      aie.connect<South : 3, North : 3>
      aie.connect<South : 2, North : 2>
      aie.connect<North : 1, South : 1>
      aie.connect<North : 3, South : 3>
      aie.connect<South : 0, North : 0>
    }
    %switchbox_1_2 = aie.switchbox(%tile_1_2) {
      aie.connect<South : 1, West : 0>
      aie.connect<South : 5, North : 3>
      aie.connect<East : 0, DMA : 0>
      aie.connect<South : 3, North : 2>
      aie.connect<South : 2, North : 4>
      aie.connect<North : 3, South : 1>
      aie.connect<DMA : 0, East : 0>
      aie.connect<North : 1, East : 3>
      aie.connect<North : 0, South : 3>
      aie.connect<South : 0, West : 3>
      aie.connect<East : 2, North : 5>
      aie.connect<East : 3, DMA : 1>
      aie.connect<East : 1, North : 0>
    }
    %switchbox_0_5 = aie.switchbox(%tile_0_5) {
      aie.connect<East : 0, DMA : 0>
      aie.connect<DMA : 0, South : 0>
      aie.connect<East : 3, DMA : 1>
    }
    %switchbox_1_3 = aie.switchbox(%tile_1_3) {
      aie.connect<South : 3, North : 5>
      aie.connect<South : 2, DMA : 0>
      aie.connect<East : 0, North : 1>
      aie.connect<South : 4, North : 2>
      aie.connect<North : 1, South : 3>
      aie.connect<DMA : 0, South : 1>
      aie.connect<North : 3, South : 0>
      aie.connect<North : 2, East : 3>
      aie.connect<South : 5, West : 0>
      aie.connect<East : 3, North : 4>
      aie.connect<South : 0, DMA : 1>
      aie.connect<East : 2, North : 3>
    }
    %switchbox_1_4 = aie.switchbox(%tile_1_4) {
      aie.connect<South : 5, North : 5>
      aie.connect<South : 1, DMA : 0>
      aie.connect<South : 2, North : 2>
      aie.connect<West : 0, South : 1>
      aie.connect<DMA : 0, South : 3>
      aie.connect<North : 0, South : 2>
      aie.connect<South : 4, West : 3>
      aie.connect<South : 3, DMA : 1>
    }
    %switchbox_1_5 = aie.switchbox(%tile_1_5) {
      aie.connect<South : 5, West : 0>
      aie.connect<South : 2, DMA : 0>
      aie.connect<DMA : 0, South : 0>
      aie.connect<East : 3, West : 3>
      aie.connect<East : 2, DMA : 1>
    }
    %switchbox_2_0 = aie.switchbox(%shim_noc_tile_2_0) {
      aie.connect<South : 3, North : 1>
      aie.connect<South : 7, West : 2>
      aie.connect<East : 2, North : 5>
      aie.connect<East : 1, West : 1>
      aie.connect<North : 2, South : 2>
      aie.connect<North : 3, South : 3>
      aie.connect<West : 1, East : 1>
      aie.connect<North : 1, East : 3>
      aie.connect<East : 0, West : 0>
      aie.connect<East : 3, North : 4>
      %0 = aie.amsel<5> (3)
      %1 = aie.masterset(South : 0, %0) {keep_pkt_header = true}
      aie.packet_rules(TileControl : 0) {
        aie.rule(31, 15, %0)
      }
    }
    %shim_mux_2_0 = aie.shim_mux(%shim_noc_tile_2_0) {
      aie.connect<DMA : 0, North : 3>
      aie.connect<DMA : 1, North : 7>
      aie.connect<North : 2, DMA : 0>
      aie.connect<North : 3, DMA : 1>
    }
    %mem_tile_2_1 = aie.tile(2, 1)
    %switchbox_2_1 = aie.switchbox(%mem_tile_2_1) {
      aie.connect<South : 1, North : 1>
      aie.connect<South : 5, North : 5>
      aie.connect<North : 2, South : 2>
      aie.connect<North : 3, South : 3>
      aie.connect<North : 1, South : 1>
      aie.connect<South : 4, North : 4>
    }
    %tile_2_2 = aie.tile(2, 2)
    %switchbox_2_2 = aie.switchbox(%tile_2_2) {
      aie.connect<South : 1, West : 0>
      aie.connect<South : 5, North : 5>
      aie.connect<West : 0, South : 2>
      aie.connect<West : 3, South : 3>
      aie.connect<North : 3, South : 1>
      aie.connect<South : 4, West : 2>
      aie.connect<East : 0, West : 3>
      aie.connect<East : 1, West : 1>
      aie.connect<East : 2, North : 0>
    }
    %tile_2_3 = aie.tile(2, 3)
    %switchbox_2_3 = aie.switchbox(%tile_2_3) {
      aie.connect<South : 5, West : 0>
      aie.connect<West : 3, South : 3>
      aie.connect<East : 1, West : 3>
      aie.connect<East : 2, North : 5>
      aie.connect<South : 0, West : 2>
      aie.connect<East : 3, North : 0>
    }
    %switchbox_3_0 = aie.switchbox(%shim_noc_tile_3_0) {
      aie.connect<South : 3, West : 2>
      aie.connect<South : 7, West : 1>
      aie.connect<West : 1, South : 2>
      aie.connect<West : 3, South : 3>
      aie.connect<East : 2, West : 0>
      aie.connect<East : 1, West : 3>
      aie.connect<East : 0, North : 1>
      aie.connect<East : 3, North : 5>
      %0 = aie.amsel<5> (3)
      %1 = aie.masterset(South : 0, %0) {keep_pkt_header = true}
      aie.packet_rules(TileControl : 0) {
        aie.rule(31, 15, %0)
      }
    }
    %shim_mux_3_0 = aie.shim_mux(%shim_noc_tile_3_0) {
      aie.connect<DMA : 0, North : 3>
      aie.connect<DMA : 1, North : 7>
      aie.connect<North : 2, DMA : 0>
      aie.connect<North : 3, DMA : 1>
    }
    %switchbox_4_0 = aie.switchbox(%shim_noc_tile_4_0) {
      aie.connect<South : 3, West : 2>
      aie.connect<South : 7, West : 1>
      aie.connect<East : 2, North : 5>
      aie.connect<East : 1, West : 0>
      aie.connect<East : 0, West : 3>
      aie.connect<East : 3, North : 0>
      %0 = aie.amsel<5> (3)
      %1 = aie.masterset(South : 0, %0) {keep_pkt_header = true}
      aie.packet_rules(TileControl : 0) {
        aie.rule(31, 15, %0)
      }
    }
    %shim_mux_4_0 = aie.shim_mux(%shim_noc_tile_4_0) {
      aie.connect<DMA : 0, North : 3>
      aie.connect<DMA : 1, North : 7>
    }
    %tile_3_2 = aie.tile(3, 2)
    %switchbox_3_2 = aie.switchbox(%tile_3_2) {
      aie.connect<East : 3, North : 0>
      aie.connect<South : 1, North : 3>
      aie.connect<South : 5, West : 0>
      aie.connect<East : 2, West : 1>
      aie.connect<East : 1, West : 2>
      aie.connect<East : 0, North : 4>
    }
    %tile_3_3 = aie.tile(3, 3)
    %switchbox_3_3 = aie.switchbox(%tile_3_3) {
      aie.connect<South : 0, West : 1>
      aie.connect<South : 3, West : 2>
      aie.connect<South : 4, West : 3>
    }
    %mem_tile_4_1 = aie.tile(4, 1)
    %switchbox_4_1 = aie.switchbox(%mem_tile_4_1) {
      aie.connect<South : 5, North : 5>
      aie.connect<South : 0, North : 0>
    }
    %tile_4_2 = aie.tile(4, 2)
    %switchbox_4_2 = aie.switchbox(%tile_4_2) {
      aie.connect<South : 5, West : 3>
      aie.connect<East : 1, West : 2>
      aie.connect<East : 3, West : 1>
      aie.connect<South : 0, West : 0>
    }
    %switchbox_5_0 = aie.switchbox(%shim_noc_tile_5_0) {
      aie.connect<South : 3, West : 2>
      aie.connect<South : 7, West : 1>
      aie.connect<East : 2, West : 0>
      aie.connect<East : 1, North : 5>
      aie.connect<East : 0, West : 3>
      %0 = aie.amsel<5> (3)
      %1 = aie.masterset(South : 0, %0) {keep_pkt_header = true}
      aie.packet_rules(TileControl : 0) {
        aie.rule(31, 15, %0)
      }
    }
    %shim_mux_5_0 = aie.shim_mux(%shim_noc_tile_5_0) {
      aie.connect<DMA : 0, North : 3>
      aie.connect<DMA : 1, North : 7>
    }
    %tile_2_4 = aie.tile(2, 4)
    %switchbox_2_4 = aie.switchbox(%tile_2_4) {
      aie.connect<South : 5, North : 5>
      aie.connect<South : 0, North : 3>
    }
    %tile_2_5 = aie.tile(2, 5)
    %switchbox_2_5 = aie.switchbox(%tile_2_5) {
      aie.connect<South : 5, West : 3>
      aie.connect<South : 3, West : 2>
    }
    %mem_tile_3_1 = aie.tile(3, 1)
    %switchbox_3_1 = aie.switchbox(%mem_tile_3_1) {
      aie.connect<South : 1, North : 1>
      aie.connect<South : 5, North : 5>
    }
    %switchbox_6_0 = aie.switchbox(%shim_noc_tile_6_0) {
      aie.connect<South : 3, West : 2>
      aie.connect<South : 7, West : 1>
      aie.connect<East : 3, West : 0>
      %0 = aie.amsel<5> (3)
      %1 = aie.masterset(South : 0, %0) {keep_pkt_header = true}
      aie.packet_rules(TileControl : 0) {
        aie.rule(31, 15, %0)
      }
    }
    %shim_mux_6_0 = aie.shim_mux(%shim_noc_tile_6_0) {
      aie.connect<DMA : 0, North : 3>
      aie.connect<DMA : 1, North : 7>
    }
    %mem_tile_5_1 = aie.tile(5, 1)
    %switchbox_5_1 = aie.switchbox(%mem_tile_5_1) {
      aie.connect<South : 5, North : 5>
    }
    %tile_5_2 = aie.tile(5, 2)
    %switchbox_5_2 = aie.switchbox(%tile_5_2) {
      aie.connect<South : 5, West : 1>
      aie.connect<East : 3, West : 3>
    }
    %tile_6_2 = aie.tile(6, 2)
    %switchbox_6_2 = aie.switchbox(%tile_6_2) {
      aie.connect<East : 1, West : 3>
    }
    %switchbox_7_0 = aie.switchbox(%shim_noc_tile_7_0) {
      aie.connect<South : 3, North : 0>
      aie.connect<South : 7, West : 3>
      %0 = aie.amsel<5> (3)
      %1 = aie.masterset(South : 0, %0) {keep_pkt_header = true}
      aie.packet_rules(TileControl : 0) {
        aie.rule(31, 15, %0)
      }
    }
    %shim_mux_7_0 = aie.shim_mux(%shim_noc_tile_7_0) {
      aie.connect<DMA : 0, North : 3>
      aie.connect<DMA : 1, North : 7>
    }
    %mem_tile_7_1 = aie.tile(7, 1)
    %switchbox_7_1 = aie.switchbox(%mem_tile_7_1) {
      aie.connect<South : 0, North : 0>
    }
    %tile_7_2 = aie.tile(7, 2)
    %switchbox_7_2 = aie.switchbox(%tile_7_2) {
      aie.connect<South : 0, West : 1>
    }
    aie.wire(%shim_mux_0_0 : North, %switchbox_0_0 : South)
    aie.wire(%shim_noc_tile_0_0 : DMA, %shim_mux_0_0 : DMA)
    aie.wire(%mem_tile_0_1 : Core, %switchbox_0_1 : Core)
    aie.wire(%mem_tile_0_1 : DMA, %switchbox_0_1 : DMA)
    aie.wire(%switchbox_0_0 : North, %switchbox_0_1 : South)
    aie.wire(%tile_0_2 : Core, %switchbox_0_2 : Core)
    aie.wire(%tile_0_2 : DMA, %switchbox_0_2 : DMA)
    aie.wire(%switchbox_0_1 : North, %switchbox_0_2 : South)
    aie.wire(%tile_0_3 : Core, %switchbox_0_3 : Core)
    aie.wire(%tile_0_3 : DMA, %switchbox_0_3 : DMA)
    aie.wire(%switchbox_0_2 : North, %switchbox_0_3 : South)
    aie.wire(%tile_0_4 : Core, %switchbox_0_4 : Core)
    aie.wire(%tile_0_4 : DMA, %switchbox_0_4 : DMA)
    aie.wire(%switchbox_0_3 : North, %switchbox_0_4 : South)
    aie.wire(%tile_0_5 : Core, %switchbox_0_5 : Core)
    aie.wire(%tile_0_5 : DMA, %switchbox_0_5 : DMA)
    aie.wire(%switchbox_0_4 : North, %switchbox_0_5 : South)
    aie.wire(%switchbox_0_0 : East, %switchbox_1_0 : West)
    aie.wire(%shim_mux_1_0 : North, %switchbox_1_0 : South)
    aie.wire(%shim_noc_tile_1_0 : DMA, %shim_mux_1_0 : DMA)
    aie.wire(%switchbox_0_1 : East, %switchbox_1_1 : West)
    aie.wire(%mem_tile_1_1 : Core, %switchbox_1_1 : Core)
    aie.wire(%mem_tile_1_1 : DMA, %switchbox_1_1 : DMA)
    aie.wire(%switchbox_1_0 : North, %switchbox_1_1 : South)
    aie.wire(%switchbox_0_2 : East, %switchbox_1_2 : West)
    aie.wire(%tile_1_2 : Core, %switchbox_1_2 : Core)
    aie.wire(%tile_1_2 : DMA, %switchbox_1_2 : DMA)
    aie.wire(%switchbox_1_1 : North, %switchbox_1_2 : South)
    aie.wire(%switchbox_0_3 : East, %switchbox_1_3 : West)
    aie.wire(%tile_1_3 : Core, %switchbox_1_3 : Core)
    aie.wire(%tile_1_3 : DMA, %switchbox_1_3 : DMA)
    aie.wire(%switchbox_1_2 : North, %switchbox_1_3 : South)
    aie.wire(%switchbox_0_4 : East, %switchbox_1_4 : West)
    aie.wire(%tile_1_4 : Core, %switchbox_1_4 : Core)
    aie.wire(%tile_1_4 : DMA, %switchbox_1_4 : DMA)
    aie.wire(%switchbox_1_3 : North, %switchbox_1_4 : South)
    aie.wire(%switchbox_0_5 : East, %switchbox_1_5 : West)
    aie.wire(%tile_1_5 : Core, %switchbox_1_5 : Core)
    aie.wire(%tile_1_5 : DMA, %switchbox_1_5 : DMA)
    aie.wire(%switchbox_1_4 : North, %switchbox_1_5 : South)
    aie.wire(%switchbox_1_0 : East, %switchbox_2_0 : West)
    aie.wire(%shim_mux_2_0 : North, %switchbox_2_0 : South)
    aie.wire(%shim_noc_tile_2_0 : DMA, %shim_mux_2_0 : DMA)
    aie.wire(%switchbox_1_1 : East, %switchbox_2_1 : West)
    aie.wire(%mem_tile_2_1 : Core, %switchbox_2_1 : Core)
    aie.wire(%mem_tile_2_1 : DMA, %switchbox_2_1 : DMA)
    aie.wire(%switchbox_2_0 : North, %switchbox_2_1 : South)
    aie.wire(%switchbox_1_2 : East, %switchbox_2_2 : West)
    aie.wire(%tile_2_2 : Core, %switchbox_2_2 : Core)
    aie.wire(%tile_2_2 : DMA, %switchbox_2_2 : DMA)
    aie.wire(%switchbox_2_1 : North, %switchbox_2_2 : South)
    aie.wire(%switchbox_1_3 : East, %switchbox_2_3 : West)
    aie.wire(%tile_2_3 : Core, %switchbox_2_3 : Core)
    aie.wire(%tile_2_3 : DMA, %switchbox_2_3 : DMA)
    aie.wire(%switchbox_2_2 : North, %switchbox_2_3 : South)
    aie.wire(%switchbox_1_4 : East, %switchbox_2_4 : West)
    aie.wire(%tile_2_4 : Core, %switchbox_2_4 : Core)
    aie.wire(%tile_2_4 : DMA, %switchbox_2_4 : DMA)
    aie.wire(%switchbox_2_3 : North, %switchbox_2_4 : South)
    aie.wire(%switchbox_1_5 : East, %switchbox_2_5 : West)
    aie.wire(%tile_2_5 : Core, %switchbox_2_5 : Core)
    aie.wire(%tile_2_5 : DMA, %switchbox_2_5 : DMA)
    aie.wire(%switchbox_2_4 : North, %switchbox_2_5 : South)
    aie.wire(%switchbox_2_0 : East, %switchbox_3_0 : West)
    aie.wire(%shim_mux_3_0 : North, %switchbox_3_0 : South)
    aie.wire(%shim_noc_tile_3_0 : DMA, %shim_mux_3_0 : DMA)
    aie.wire(%switchbox_2_1 : East, %switchbox_3_1 : West)
    aie.wire(%mem_tile_3_1 : Core, %switchbox_3_1 : Core)
    aie.wire(%mem_tile_3_1 : DMA, %switchbox_3_1 : DMA)
    aie.wire(%switchbox_3_0 : North, %switchbox_3_1 : South)
    aie.wire(%switchbox_2_2 : East, %switchbox_3_2 : West)
    aie.wire(%tile_3_2 : Core, %switchbox_3_2 : Core)
    aie.wire(%tile_3_2 : DMA, %switchbox_3_2 : DMA)
    aie.wire(%switchbox_3_1 : North, %switchbox_3_2 : South)
    aie.wire(%switchbox_2_3 : East, %switchbox_3_3 : West)
    aie.wire(%tile_3_3 : Core, %switchbox_3_3 : Core)
    aie.wire(%tile_3_3 : DMA, %switchbox_3_3 : DMA)
    aie.wire(%switchbox_3_2 : North, %switchbox_3_3 : South)
    aie.wire(%switchbox_3_0 : East, %switchbox_4_0 : West)
    aie.wire(%shim_mux_4_0 : North, %switchbox_4_0 : South)
    aie.wire(%shim_noc_tile_4_0 : DMA, %shim_mux_4_0 : DMA)
    aie.wire(%switchbox_3_1 : East, %switchbox_4_1 : West)
    aie.wire(%mem_tile_4_1 : Core, %switchbox_4_1 : Core)
    aie.wire(%mem_tile_4_1 : DMA, %switchbox_4_1 : DMA)
    aie.wire(%switchbox_4_0 : North, %switchbox_4_1 : South)
    aie.wire(%switchbox_3_2 : East, %switchbox_4_2 : West)
    aie.wire(%tile_4_2 : Core, %switchbox_4_2 : Core)
    aie.wire(%tile_4_2 : DMA, %switchbox_4_2 : DMA)
    aie.wire(%switchbox_4_1 : North, %switchbox_4_2 : South)
    aie.wire(%switchbox_4_0 : East, %switchbox_5_0 : West)
    aie.wire(%shim_mux_5_0 : North, %switchbox_5_0 : South)
    aie.wire(%shim_noc_tile_5_0 : DMA, %shim_mux_5_0 : DMA)
    aie.wire(%switchbox_4_1 : East, %switchbox_5_1 : West)
    aie.wire(%mem_tile_5_1 : Core, %switchbox_5_1 : Core)
    aie.wire(%mem_tile_5_1 : DMA, %switchbox_5_1 : DMA)
    aie.wire(%switchbox_5_0 : North, %switchbox_5_1 : South)
    aie.wire(%switchbox_4_2 : East, %switchbox_5_2 : West)
    aie.wire(%tile_5_2 : Core, %switchbox_5_2 : Core)
    aie.wire(%tile_5_2 : DMA, %switchbox_5_2 : DMA)
    aie.wire(%switchbox_5_1 : North, %switchbox_5_2 : South)
    aie.wire(%switchbox_5_0 : East, %switchbox_6_0 : West)
    aie.wire(%shim_mux_6_0 : North, %switchbox_6_0 : South)
    aie.wire(%shim_noc_tile_6_0 : DMA, %shim_mux_6_0 : DMA)
    aie.wire(%switchbox_5_2 : East, %switchbox_6_2 : West)
    aie.wire(%tile_6_2 : Core, %switchbox_6_2 : Core)
    aie.wire(%tile_6_2 : DMA, %switchbox_6_2 : DMA)
    aie.wire(%switchbox_6_0 : East, %switchbox_7_0 : West)
    aie.wire(%shim_mux_7_0 : North, %switchbox_7_0 : South)
    aie.wire(%shim_noc_tile_7_0 : DMA, %shim_mux_7_0 : DMA)
    aie.wire(%mem_tile_7_1 : Core, %switchbox_7_1 : Core)
    aie.wire(%mem_tile_7_1 : DMA, %switchbox_7_1 : DMA)
    aie.wire(%switchbox_7_0 : North, %switchbox_7_1 : South)
    aie.wire(%switchbox_6_2 : East, %switchbox_7_2 : West)
    aie.wire(%tile_7_2 : Core, %switchbox_7_2 : Core)
    aie.wire(%tile_7_2 : DMA, %switchbox_7_2 : DMA)
    aie.wire(%switchbox_7_1 : North, %switchbox_7_2 : South)
  }
}
