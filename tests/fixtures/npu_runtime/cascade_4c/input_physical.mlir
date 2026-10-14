module {
  aie.device(npu2) {
    func.func private @zero_scalar_i32(memref<32x32xi32>)
    func.func private @matmul_scalar_cascade_get_only_i16_i32(memref<32x32xi16>, memref<32x32xi16>, memref<32x32xi32>)
    func.func private @matmul_scalar_cascade_put_only_i16_i32(memref<32x32xi16>, memref<32x32xi16>, memref<32x32xi32>)
    func.func private @matmul_scalar_cascade_put_get_i16_i32(memref<32x32xi16>, memref<32x32xi16>, memref<32x32xi32>)
    %shim_noc_tile_0_0 = aie.tile(0, 0) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 15>}
    %shim_noc_tile_1_0 = aie.tile(1, 0) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 15>}
    %shim_noc_tile_2_0 = aie.tile(2, 0) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 15>}
    %shim_noc_tile_3_0 = aie.tile(3, 0) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 15>}
    %mem_tile_0_1 = aie.tile(0, 1) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 26>}
    %mem_tile_1_1 = aie.tile(1, 1) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 26>}
    %mem_tile_2_1 = aie.tile(2, 1) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 26>}
    %mem_tile_3_1 = aie.tile(3, 1) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 26>}
    %tile_0_2 = aie.tile(0, 2) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 27>}
    %tile_1_2 = aie.tile(1, 2) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 27>}
    %tile_2_2 = aie.tile(2, 2) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 27>}
    %tile_3_2 = aie.tile(3, 2) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 27>}
    %tile_0_3 = aie.tile(0, 3) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 29>}
    %tile_1_3 = aie.tile(1, 3) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 29>}
    %tile_2_3 = aie.tile(2, 3) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 29>}
    %tile_3_3 = aie.tile(3, 3) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 29>}
    %tile_0_4 = aie.tile(0, 4) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 30>}
    %tile_1_4 = aie.tile(1, 4) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 30>}
    %tile_2_4 = aie.tile(2, 4) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 30>}
    %tile_3_4 = aie.tile(3, 4) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 30>}
    %tile_0_5 = aie.tile(0, 5) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 31>}
    %tile_1_5 = aie.tile(1, 5) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 31>}
    %tile_2_5 = aie.tile(2, 5) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 31>}
    %tile_3_5 = aie.tile(3, 5) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 31>}
    %C_L2L3_3_cons_prod_lock_0 = aie.lock(%shim_noc_tile_3_0, 4) {init = 0 : i32, sym_name = "C_L2L3_3_cons_prod_lock_0"}
    %C_L2L3_3_cons_cons_lock_0 = aie.lock(%shim_noc_tile_3_0, 5) {init = 0 : i32, sym_name = "C_L2L3_3_cons_cons_lock_0"}
    %C_L1L2_3_0_cons_buff_0 = aie.buffer(%mem_tile_3_1) {address = 8192 : i32, sym_name = "C_L1L2_3_0_cons_buff_0"} : memref<32x32xi32> 
    %C_L1L2_3_0_cons_prod_lock_0 = aie.lock(%mem_tile_3_1, 10) {init = 1 : i32, sym_name = "C_L1L2_3_0_cons_prod_lock_0"}
    %C_L1L2_3_0_cons_cons_lock_0 = aie.lock(%mem_tile_3_1, 11) {init = 0 : i32, sym_name = "C_L1L2_3_0_cons_cons_lock_0"}
    %C_L1L2_3_0_buff_0 = aie.buffer(%tile_3_2) {address = 1024 : i32, sym_name = "C_L1L2_3_0_buff_0"} : memref<32x32xi32> 
    %C_L1L2_3_0_prod_lock_0 = aie.lock(%tile_3_2, 4) {init = 1 : i32, sym_name = "C_L1L2_3_0_prod_lock_0"}
    %C_L1L2_3_0_cons_lock_0 = aie.lock(%tile_3_2, 5) {init = 0 : i32, sym_name = "C_L1L2_3_0_cons_lock_0"}
    %C_L2L3_2_cons_prod_lock_0 = aie.lock(%shim_noc_tile_2_0, 4) {init = 0 : i32, sym_name = "C_L2L3_2_cons_prod_lock_0"}
    %C_L2L3_2_cons_cons_lock_0 = aie.lock(%shim_noc_tile_2_0, 5) {init = 0 : i32, sym_name = "C_L2L3_2_cons_cons_lock_0"}
    %C_L1L2_2_0_cons_buff_0 = aie.buffer(%mem_tile_2_1) {address = 8192 : i32, sym_name = "C_L1L2_2_0_cons_buff_0"} : memref<32x32xi32> 
    %C_L1L2_2_0_cons_prod_lock_0 = aie.lock(%mem_tile_2_1, 10) {init = 1 : i32, sym_name = "C_L1L2_2_0_cons_prod_lock_0"}
    %C_L1L2_2_0_cons_cons_lock_0 = aie.lock(%mem_tile_2_1, 11) {init = 0 : i32, sym_name = "C_L1L2_2_0_cons_cons_lock_0"}
    %C_L1L2_2_0_buff_0 = aie.buffer(%tile_2_2) {address = 1024 : i32, sym_name = "C_L1L2_2_0_buff_0"} : memref<32x32xi32> 
    %C_L1L2_2_0_prod_lock_0 = aie.lock(%tile_2_2, 4) {init = 1 : i32, sym_name = "C_L1L2_2_0_prod_lock_0"}
    %C_L1L2_2_0_cons_lock_0 = aie.lock(%tile_2_2, 5) {init = 0 : i32, sym_name = "C_L1L2_2_0_cons_lock_0"}
    %C_L2L3_1_cons_prod_lock_0 = aie.lock(%shim_noc_tile_1_0, 4) {init = 0 : i32, sym_name = "C_L2L3_1_cons_prod_lock_0"}
    %C_L2L3_1_cons_cons_lock_0 = aie.lock(%shim_noc_tile_1_0, 5) {init = 0 : i32, sym_name = "C_L2L3_1_cons_cons_lock_0"}
    %C_L1L2_1_0_cons_buff_0 = aie.buffer(%mem_tile_1_1) {address = 8192 : i32, sym_name = "C_L1L2_1_0_cons_buff_0"} : memref<32x32xi32> 
    %C_L1L2_1_0_cons_prod_lock_0 = aie.lock(%mem_tile_1_1, 10) {init = 1 : i32, sym_name = "C_L1L2_1_0_cons_prod_lock_0"}
    %C_L1L2_1_0_cons_cons_lock_0 = aie.lock(%mem_tile_1_1, 11) {init = 0 : i32, sym_name = "C_L1L2_1_0_cons_cons_lock_0"}
    %C_L1L2_1_0_buff_0 = aie.buffer(%tile_1_2) {address = 1024 : i32, sym_name = "C_L1L2_1_0_buff_0"} : memref<32x32xi32> 
    %C_L1L2_1_0_prod_lock_0 = aie.lock(%tile_1_2, 4) {init = 1 : i32, sym_name = "C_L1L2_1_0_prod_lock_0"}
    %C_L1L2_1_0_cons_lock_0 = aie.lock(%tile_1_2, 5) {init = 0 : i32, sym_name = "C_L1L2_1_0_cons_lock_0"}
    %C_L2L3_0_cons_prod_lock_0 = aie.lock(%shim_noc_tile_0_0, 4) {init = 0 : i32, sym_name = "C_L2L3_0_cons_prod_lock_0"}
    %C_L2L3_0_cons_cons_lock_0 = aie.lock(%shim_noc_tile_0_0, 5) {init = 0 : i32, sym_name = "C_L2L3_0_cons_cons_lock_0"}
    %C_L1L2_0_0_cons_buff_0 = aie.buffer(%mem_tile_0_1) {address = 8192 : i32, sym_name = "C_L1L2_0_0_cons_buff_0"} : memref<32x32xi32> 
    %C_L1L2_0_0_cons_prod_lock_0 = aie.lock(%mem_tile_0_1, 10) {init = 1 : i32, sym_name = "C_L1L2_0_0_cons_prod_lock_0"}
    %C_L1L2_0_0_cons_cons_lock_0 = aie.lock(%mem_tile_0_1, 11) {init = 0 : i32, sym_name = "C_L1L2_0_0_cons_cons_lock_0"}
    %C_L1L2_0_0_buff_0 = aie.buffer(%tile_0_2) {address = 1024 : i32, sym_name = "C_L1L2_0_0_buff_0"} : memref<32x32xi32> 
    %C_L1L2_0_0_prod_lock_0 = aie.lock(%tile_0_2, 4) {init = 1 : i32, sym_name = "C_L1L2_0_0_prod_lock_0"}
    %C_L1L2_0_0_cons_lock_0 = aie.lock(%tile_0_2, 5) {init = 0 : i32, sym_name = "C_L1L2_0_0_cons_lock_0"}
    %B_L2L1_3_3_cons_buff_0 = aie.buffer(%tile_3_5) {address = 5120 : i32, sym_name = "B_L2L1_3_3_cons_buff_0"} : memref<32x32xi16> 
    %B_L2L1_3_3_cons_prod_lock_0 = aie.lock(%tile_3_5, 2) {init = 1 : i32, sym_name = "B_L2L1_3_3_cons_prod_lock_0"}
    %B_L2L1_3_3_cons_cons_lock_0 = aie.lock(%tile_3_5, 3) {init = 0 : i32, sym_name = "B_L2L1_3_3_cons_cons_lock_0"}
    %B_L2L1_3_2_cons_buff_0 = aie.buffer(%tile_3_4) {address = 5120 : i32, sym_name = "B_L2L1_3_2_cons_buff_0"} : memref<32x32xi16> 
    %B_L2L1_3_2_cons_prod_lock_0 = aie.lock(%tile_3_4, 2) {init = 1 : i32, sym_name = "B_L2L1_3_2_cons_prod_lock_0"}
    %B_L2L1_3_2_cons_cons_lock_0 = aie.lock(%tile_3_4, 3) {init = 0 : i32, sym_name = "B_L2L1_3_2_cons_cons_lock_0"}
    %B_L2L1_3_1_cons_buff_0 = aie.buffer(%tile_3_3) {address = 5120 : i32, sym_name = "B_L2L1_3_1_cons_buff_0"} : memref<32x32xi16> 
    %B_L2L1_3_1_cons_prod_lock_0 = aie.lock(%tile_3_3, 2) {init = 1 : i32, sym_name = "B_L2L1_3_1_cons_prod_lock_0"}
    %B_L2L1_3_1_cons_cons_lock_0 = aie.lock(%tile_3_3, 3) {init = 0 : i32, sym_name = "B_L2L1_3_1_cons_cons_lock_0"}
    %B_L2L1_3_0_cons_buff_0 = aie.buffer(%tile_3_2) {address = 5120 : i32, sym_name = "B_L2L1_3_0_cons_buff_0"} : memref<32x32xi16> 
    %B_L2L1_3_0_cons_prod_lock_0 = aie.lock(%tile_3_2, 2) {init = 1 : i32, sym_name = "B_L2L1_3_0_cons_prod_lock_0"}
    %B_L2L1_3_0_cons_cons_lock_0 = aie.lock(%tile_3_2, 3) {init = 0 : i32, sym_name = "B_L2L1_3_0_cons_cons_lock_0"}
    %B_L3L2_3_cons_buff_0 = aie.buffer(%mem_tile_3_1) {address = 0 : i32, sym_name = "B_L3L2_3_cons_buff_0"} : memref<4096xi16> 
    %B_L3L2_3_cons_prod_lock_0 = aie.lock(%mem_tile_3_1, 2) {init = 1 : i32, sym_name = "B_L3L2_3_cons_prod_lock_0"}
    %B_L3L2_3_cons_cons_lock_0 = aie.lock(%mem_tile_3_1, 3) {init = 0 : i32, sym_name = "B_L3L2_3_cons_cons_lock_0"}
    %B_L3L2_3_cons_prod_lock_1 = aie.lock(%mem_tile_3_1, 4) {init = 1 : i32, sym_name = "B_L3L2_3_cons_prod_lock_1"}
    %B_L3L2_3_cons_cons_lock_1 = aie.lock(%mem_tile_3_1, 5) {init = 0 : i32, sym_name = "B_L3L2_3_cons_cons_lock_1"}
    %B_L3L2_3_cons_prod_lock_2 = aie.lock(%mem_tile_3_1, 6) {init = 1 : i32, sym_name = "B_L3L2_3_cons_prod_lock_2"}
    %B_L3L2_3_cons_cons_lock_2 = aie.lock(%mem_tile_3_1, 7) {init = 0 : i32, sym_name = "B_L3L2_3_cons_cons_lock_2"}
    %B_L3L2_3_cons_prod_lock_3 = aie.lock(%mem_tile_3_1, 8) {init = 1 : i32, sym_name = "B_L3L2_3_cons_prod_lock_3"}
    %B_L3L2_3_cons_cons_lock_3 = aie.lock(%mem_tile_3_1, 9) {init = 0 : i32, sym_name = "B_L3L2_3_cons_cons_lock_3"}
    %B_L3L2_3_prod_lock_0 = aie.lock(%shim_noc_tile_3_0, 2) {init = 0 : i32, sym_name = "B_L3L2_3_prod_lock_0"}
    %B_L3L2_3_cons_lock_0 = aie.lock(%shim_noc_tile_3_0, 3) {init = 0 : i32, sym_name = "B_L3L2_3_cons_lock_0"}
    %B_L2L1_2_3_cons_buff_0 = aie.buffer(%tile_2_5) {address = 5120 : i32, sym_name = "B_L2L1_2_3_cons_buff_0"} : memref<32x32xi16> 
    %B_L2L1_2_3_cons_prod_lock_0 = aie.lock(%tile_2_5, 2) {init = 1 : i32, sym_name = "B_L2L1_2_3_cons_prod_lock_0"}
    %B_L2L1_2_3_cons_cons_lock_0 = aie.lock(%tile_2_5, 3) {init = 0 : i32, sym_name = "B_L2L1_2_3_cons_cons_lock_0"}
    %B_L2L1_2_2_cons_buff_0 = aie.buffer(%tile_2_4) {address = 5120 : i32, sym_name = "B_L2L1_2_2_cons_buff_0"} : memref<32x32xi16> 
    %B_L2L1_2_2_cons_prod_lock_0 = aie.lock(%tile_2_4, 2) {init = 1 : i32, sym_name = "B_L2L1_2_2_cons_prod_lock_0"}
    %B_L2L1_2_2_cons_cons_lock_0 = aie.lock(%tile_2_4, 3) {init = 0 : i32, sym_name = "B_L2L1_2_2_cons_cons_lock_0"}
    %B_L2L1_2_1_cons_buff_0 = aie.buffer(%tile_2_3) {address = 5120 : i32, sym_name = "B_L2L1_2_1_cons_buff_0"} : memref<32x32xi16> 
    %B_L2L1_2_1_cons_prod_lock_0 = aie.lock(%tile_2_3, 2) {init = 1 : i32, sym_name = "B_L2L1_2_1_cons_prod_lock_0"}
    %B_L2L1_2_1_cons_cons_lock_0 = aie.lock(%tile_2_3, 3) {init = 0 : i32, sym_name = "B_L2L1_2_1_cons_cons_lock_0"}
    %B_L2L1_2_0_cons_buff_0 = aie.buffer(%tile_2_2) {address = 5120 : i32, sym_name = "B_L2L1_2_0_cons_buff_0"} : memref<32x32xi16> 
    %B_L2L1_2_0_cons_prod_lock_0 = aie.lock(%tile_2_2, 2) {init = 1 : i32, sym_name = "B_L2L1_2_0_cons_prod_lock_0"}
    %B_L2L1_2_0_cons_cons_lock_0 = aie.lock(%tile_2_2, 3) {init = 0 : i32, sym_name = "B_L2L1_2_0_cons_cons_lock_0"}
    %B_L3L2_2_cons_buff_0 = aie.buffer(%mem_tile_2_1) {address = 0 : i32, sym_name = "B_L3L2_2_cons_buff_0"} : memref<4096xi16> 
    %B_L3L2_2_cons_prod_lock_0 = aie.lock(%mem_tile_2_1, 2) {init = 1 : i32, sym_name = "B_L3L2_2_cons_prod_lock_0"}
    %B_L3L2_2_cons_cons_lock_0 = aie.lock(%mem_tile_2_1, 3) {init = 0 : i32, sym_name = "B_L3L2_2_cons_cons_lock_0"}
    %B_L3L2_2_cons_prod_lock_1 = aie.lock(%mem_tile_2_1, 4) {init = 1 : i32, sym_name = "B_L3L2_2_cons_prod_lock_1"}
    %B_L3L2_2_cons_cons_lock_1 = aie.lock(%mem_tile_2_1, 5) {init = 0 : i32, sym_name = "B_L3L2_2_cons_cons_lock_1"}
    %B_L3L2_2_cons_prod_lock_2 = aie.lock(%mem_tile_2_1, 6) {init = 1 : i32, sym_name = "B_L3L2_2_cons_prod_lock_2"}
    %B_L3L2_2_cons_cons_lock_2 = aie.lock(%mem_tile_2_1, 7) {init = 0 : i32, sym_name = "B_L3L2_2_cons_cons_lock_2"}
    %B_L3L2_2_cons_prod_lock_3 = aie.lock(%mem_tile_2_1, 8) {init = 1 : i32, sym_name = "B_L3L2_2_cons_prod_lock_3"}
    %B_L3L2_2_cons_cons_lock_3 = aie.lock(%mem_tile_2_1, 9) {init = 0 : i32, sym_name = "B_L3L2_2_cons_cons_lock_3"}
    %B_L3L2_2_prod_lock_0 = aie.lock(%shim_noc_tile_2_0, 2) {init = 0 : i32, sym_name = "B_L3L2_2_prod_lock_0"}
    %B_L3L2_2_cons_lock_0 = aie.lock(%shim_noc_tile_2_0, 3) {init = 0 : i32, sym_name = "B_L3L2_2_cons_lock_0"}
    %B_L2L1_1_3_cons_buff_0 = aie.buffer(%tile_1_5) {address = 5120 : i32, sym_name = "B_L2L1_1_3_cons_buff_0"} : memref<32x32xi16> 
    %B_L2L1_1_3_cons_prod_lock_0 = aie.lock(%tile_1_5, 2) {init = 1 : i32, sym_name = "B_L2L1_1_3_cons_prod_lock_0"}
    %B_L2L1_1_3_cons_cons_lock_0 = aie.lock(%tile_1_5, 3) {init = 0 : i32, sym_name = "B_L2L1_1_3_cons_cons_lock_0"}
    %B_L2L1_1_2_cons_buff_0 = aie.buffer(%tile_1_4) {address = 5120 : i32, sym_name = "B_L2L1_1_2_cons_buff_0"} : memref<32x32xi16> 
    %B_L2L1_1_2_cons_prod_lock_0 = aie.lock(%tile_1_4, 2) {init = 1 : i32, sym_name = "B_L2L1_1_2_cons_prod_lock_0"}
    %B_L2L1_1_2_cons_cons_lock_0 = aie.lock(%tile_1_4, 3) {init = 0 : i32, sym_name = "B_L2L1_1_2_cons_cons_lock_0"}
    %B_L2L1_1_1_cons_buff_0 = aie.buffer(%tile_1_3) {address = 5120 : i32, sym_name = "B_L2L1_1_1_cons_buff_0"} : memref<32x32xi16> 
    %B_L2L1_1_1_cons_prod_lock_0 = aie.lock(%tile_1_3, 2) {init = 1 : i32, sym_name = "B_L2L1_1_1_cons_prod_lock_0"}
    %B_L2L1_1_1_cons_cons_lock_0 = aie.lock(%tile_1_3, 3) {init = 0 : i32, sym_name = "B_L2L1_1_1_cons_cons_lock_0"}
    %B_L2L1_1_0_cons_buff_0 = aie.buffer(%tile_1_2) {address = 5120 : i32, sym_name = "B_L2L1_1_0_cons_buff_0"} : memref<32x32xi16> 
    %B_L2L1_1_0_cons_prod_lock_0 = aie.lock(%tile_1_2, 2) {init = 1 : i32, sym_name = "B_L2L1_1_0_cons_prod_lock_0"}
    %B_L2L1_1_0_cons_cons_lock_0 = aie.lock(%tile_1_2, 3) {init = 0 : i32, sym_name = "B_L2L1_1_0_cons_cons_lock_0"}
    %B_L3L2_1_cons_buff_0 = aie.buffer(%mem_tile_1_1) {address = 0 : i32, sym_name = "B_L3L2_1_cons_buff_0"} : memref<4096xi16> 
    %B_L3L2_1_cons_prod_lock_0 = aie.lock(%mem_tile_1_1, 2) {init = 1 : i32, sym_name = "B_L3L2_1_cons_prod_lock_0"}
    %B_L3L2_1_cons_cons_lock_0 = aie.lock(%mem_tile_1_1, 3) {init = 0 : i32, sym_name = "B_L3L2_1_cons_cons_lock_0"}
    %B_L3L2_1_cons_prod_lock_1 = aie.lock(%mem_tile_1_1, 4) {init = 1 : i32, sym_name = "B_L3L2_1_cons_prod_lock_1"}
    %B_L3L2_1_cons_cons_lock_1 = aie.lock(%mem_tile_1_1, 5) {init = 0 : i32, sym_name = "B_L3L2_1_cons_cons_lock_1"}
    %B_L3L2_1_cons_prod_lock_2 = aie.lock(%mem_tile_1_1, 6) {init = 1 : i32, sym_name = "B_L3L2_1_cons_prod_lock_2"}
    %B_L3L2_1_cons_cons_lock_2 = aie.lock(%mem_tile_1_1, 7) {init = 0 : i32, sym_name = "B_L3L2_1_cons_cons_lock_2"}
    %B_L3L2_1_cons_prod_lock_3 = aie.lock(%mem_tile_1_1, 8) {init = 1 : i32, sym_name = "B_L3L2_1_cons_prod_lock_3"}
    %B_L3L2_1_cons_cons_lock_3 = aie.lock(%mem_tile_1_1, 9) {init = 0 : i32, sym_name = "B_L3L2_1_cons_cons_lock_3"}
    %B_L3L2_1_prod_lock_0 = aie.lock(%shim_noc_tile_1_0, 2) {init = 0 : i32, sym_name = "B_L3L2_1_prod_lock_0"}
    %B_L3L2_1_cons_lock_0 = aie.lock(%shim_noc_tile_1_0, 3) {init = 0 : i32, sym_name = "B_L3L2_1_cons_lock_0"}
    %B_L2L1_0_3_cons_buff_0 = aie.buffer(%tile_0_5) {address = 5120 : i32, sym_name = "B_L2L1_0_3_cons_buff_0"} : memref<32x32xi16> 
    %B_L2L1_0_3_cons_prod_lock_0 = aie.lock(%tile_0_5, 2) {init = 1 : i32, sym_name = "B_L2L1_0_3_cons_prod_lock_0"}
    %B_L2L1_0_3_cons_cons_lock_0 = aie.lock(%tile_0_5, 3) {init = 0 : i32, sym_name = "B_L2L1_0_3_cons_cons_lock_0"}
    %B_L2L1_0_2_cons_buff_0 = aie.buffer(%tile_0_4) {address = 5120 : i32, sym_name = "B_L2L1_0_2_cons_buff_0"} : memref<32x32xi16> 
    %B_L2L1_0_2_cons_prod_lock_0 = aie.lock(%tile_0_4, 2) {init = 1 : i32, sym_name = "B_L2L1_0_2_cons_prod_lock_0"}
    %B_L2L1_0_2_cons_cons_lock_0 = aie.lock(%tile_0_4, 3) {init = 0 : i32, sym_name = "B_L2L1_0_2_cons_cons_lock_0"}
    %B_L2L1_0_1_cons_buff_0 = aie.buffer(%tile_0_3) {address = 5120 : i32, sym_name = "B_L2L1_0_1_cons_buff_0"} : memref<32x32xi16> 
    %B_L2L1_0_1_cons_prod_lock_0 = aie.lock(%tile_0_3, 2) {init = 1 : i32, sym_name = "B_L2L1_0_1_cons_prod_lock_0"}
    %B_L2L1_0_1_cons_cons_lock_0 = aie.lock(%tile_0_3, 3) {init = 0 : i32, sym_name = "B_L2L1_0_1_cons_cons_lock_0"}
    %B_L2L1_0_0_cons_buff_0 = aie.buffer(%tile_0_2) {address = 5120 : i32, sym_name = "B_L2L1_0_0_cons_buff_0"} : memref<32x32xi16> 
    %B_L2L1_0_0_cons_prod_lock_0 = aie.lock(%tile_0_2, 2) {init = 1 : i32, sym_name = "B_L2L1_0_0_cons_prod_lock_0"}
    %B_L2L1_0_0_cons_cons_lock_0 = aie.lock(%tile_0_2, 3) {init = 0 : i32, sym_name = "B_L2L1_0_0_cons_cons_lock_0"}
    %B_L3L2_0_cons_buff_0 = aie.buffer(%mem_tile_0_1) {address = 0 : i32, sym_name = "B_L3L2_0_cons_buff_0"} : memref<4096xi16> 
    %B_L3L2_0_cons_prod_lock_0 = aie.lock(%mem_tile_0_1, 2) {init = 1 : i32, sym_name = "B_L3L2_0_cons_prod_lock_0"}
    %B_L3L2_0_cons_cons_lock_0 = aie.lock(%mem_tile_0_1, 3) {init = 0 : i32, sym_name = "B_L3L2_0_cons_cons_lock_0"}
    %B_L3L2_0_cons_prod_lock_1 = aie.lock(%mem_tile_0_1, 4) {init = 1 : i32, sym_name = "B_L3L2_0_cons_prod_lock_1"}
    %B_L3L2_0_cons_cons_lock_1 = aie.lock(%mem_tile_0_1, 5) {init = 0 : i32, sym_name = "B_L3L2_0_cons_cons_lock_1"}
    %B_L3L2_0_cons_prod_lock_2 = aie.lock(%mem_tile_0_1, 6) {init = 1 : i32, sym_name = "B_L3L2_0_cons_prod_lock_2"}
    %B_L3L2_0_cons_cons_lock_2 = aie.lock(%mem_tile_0_1, 7) {init = 0 : i32, sym_name = "B_L3L2_0_cons_cons_lock_2"}
    %B_L3L2_0_cons_prod_lock_3 = aie.lock(%mem_tile_0_1, 8) {init = 1 : i32, sym_name = "B_L3L2_0_cons_prod_lock_3"}
    %B_L3L2_0_cons_cons_lock_3 = aie.lock(%mem_tile_0_1, 9) {init = 0 : i32, sym_name = "B_L3L2_0_cons_cons_lock_3"}
    %B_L3L2_0_prod_lock_0 = aie.lock(%shim_noc_tile_0_0, 2) {init = 0 : i32, sym_name = "B_L3L2_0_prod_lock_0"}
    %B_L3L2_0_cons_lock_0 = aie.lock(%shim_noc_tile_0_0, 3) {init = 0 : i32, sym_name = "B_L3L2_0_cons_lock_0"}
    %A_L3L2_3_cons_buff_0 = aie.buffer(%mem_tile_3_1) {address = 12288 : i32, sym_name = "A_L3L2_3_cons_buff_0"} : memref<1024xi16> 
    %A_L3L2_3_cons_prod_lock_0 = aie.lock(%mem_tile_3_1, 0) {init = 1 : i32, sym_name = "A_L3L2_3_cons_prod_lock_0"}
    %A_L3L2_3_cons_cons_lock_0 = aie.lock(%mem_tile_3_1, 1) {init = 0 : i32, sym_name = "A_L3L2_3_cons_cons_lock_0"}
    %A_L3L2_3_prod_lock_0 = aie.lock(%shim_noc_tile_3_0, 0) {init = 0 : i32, sym_name = "A_L3L2_3_prod_lock_0"}
    %A_L3L2_3_cons_lock_0 = aie.lock(%shim_noc_tile_3_0, 1) {init = 0 : i32, sym_name = "A_L3L2_3_cons_lock_0"}
    %A_L3L2_2_cons_buff_0 = aie.buffer(%mem_tile_2_1) {address = 12288 : i32, sym_name = "A_L3L2_2_cons_buff_0"} : memref<1024xi16> 
    %A_L3L2_2_cons_prod_lock_0 = aie.lock(%mem_tile_2_1, 0) {init = 1 : i32, sym_name = "A_L3L2_2_cons_prod_lock_0"}
    %A_L3L2_2_cons_cons_lock_0 = aie.lock(%mem_tile_2_1, 1) {init = 0 : i32, sym_name = "A_L3L2_2_cons_cons_lock_0"}
    %A_L3L2_2_prod_lock_0 = aie.lock(%shim_noc_tile_2_0, 0) {init = 0 : i32, sym_name = "A_L3L2_2_prod_lock_0"}
    %A_L3L2_2_cons_lock_0 = aie.lock(%shim_noc_tile_2_0, 1) {init = 0 : i32, sym_name = "A_L3L2_2_cons_lock_0"}
    %A_L3L2_1_cons_buff_0 = aie.buffer(%mem_tile_1_1) {address = 12288 : i32, sym_name = "A_L3L2_1_cons_buff_0"} : memref<1024xi16> 
    %A_L3L2_1_cons_prod_lock_0 = aie.lock(%mem_tile_1_1, 0) {init = 1 : i32, sym_name = "A_L3L2_1_cons_prod_lock_0"}
    %A_L3L2_1_cons_cons_lock_0 = aie.lock(%mem_tile_1_1, 1) {init = 0 : i32, sym_name = "A_L3L2_1_cons_cons_lock_0"}
    %A_L3L2_1_prod_lock_0 = aie.lock(%shim_noc_tile_1_0, 0) {init = 0 : i32, sym_name = "A_L3L2_1_prod_lock_0"}
    %A_L3L2_1_cons_lock_0 = aie.lock(%shim_noc_tile_1_0, 1) {init = 0 : i32, sym_name = "A_L3L2_1_cons_lock_0"}
    %A_L3L2_0_cons_buff_0 = aie.buffer(%mem_tile_0_1) {address = 12288 : i32, sym_name = "A_L3L2_0_cons_buff_0"} : memref<1024xi16> 
    %A_L3L2_0_cons_prod_lock_0 = aie.lock(%mem_tile_0_1, 0) {init = 1 : i32, sym_name = "A_L3L2_0_cons_prod_lock_0"}
    %A_L3L2_0_cons_cons_lock_0 = aie.lock(%mem_tile_0_1, 1) {init = 0 : i32, sym_name = "A_L3L2_0_cons_cons_lock_0"}
    %A_L3L2_0_prod_lock_0 = aie.lock(%shim_noc_tile_0_0, 0) {init = 0 : i32, sym_name = "A_L3L2_0_prod_lock_0"}
    %A_L3L2_0_cons_lock_0 = aie.lock(%shim_noc_tile_0_0, 1) {init = 0 : i32, sym_name = "A_L3L2_0_cons_lock_0"}
    %A_L2L1_3_0_cons_buff_0 = aie.buffer(%tile_0_5) {address = 7168 : i32, sym_name = "A_L2L1_3_0_cons_buff_0"} : memref<32x32xi16> 
    %A_L2L1_3_0_cons_prod_lock_0 = aie.lock(%tile_0_5, 0) {init = 1 : i32, sym_name = "A_L2L1_3_0_cons_prod_lock_0"}
    %A_L2L1_3_0_cons_cons_lock_0 = aie.lock(%tile_0_5, 1) {init = 0 : i32, sym_name = "A_L2L1_3_0_cons_cons_lock_0"}
    %A_L2L1_3_1_cons_buff_0 = aie.buffer(%tile_1_5) {address = 7168 : i32, sym_name = "A_L2L1_3_1_cons_buff_0"} : memref<32x32xi16> 
    %A_L2L1_3_1_cons_prod_lock_0 = aie.lock(%tile_1_5, 0) {init = 1 : i32, sym_name = "A_L2L1_3_1_cons_prod_lock_0"}
    %A_L2L1_3_1_cons_cons_lock_0 = aie.lock(%tile_1_5, 1) {init = 0 : i32, sym_name = "A_L2L1_3_1_cons_cons_lock_0"}
    %A_L2L1_3_2_cons_buff_0 = aie.buffer(%tile_2_5) {address = 7168 : i32, sym_name = "A_L2L1_3_2_cons_buff_0"} : memref<32x32xi16> 
    %A_L2L1_3_2_cons_prod_lock_0 = aie.lock(%tile_2_5, 0) {init = 1 : i32, sym_name = "A_L2L1_3_2_cons_prod_lock_0"}
    %A_L2L1_3_2_cons_cons_lock_0 = aie.lock(%tile_2_5, 1) {init = 0 : i32, sym_name = "A_L2L1_3_2_cons_cons_lock_0"}
    %A_L2L1_3_3_cons_buff_0 = aie.buffer(%tile_3_5) {address = 7168 : i32, sym_name = "A_L2L1_3_3_cons_buff_0"} : memref<32x32xi16> 
    %A_L2L1_3_3_cons_prod_lock_0 = aie.lock(%tile_3_5, 0) {init = 1 : i32, sym_name = "A_L2L1_3_3_cons_prod_lock_0"}
    %A_L2L1_3_3_cons_cons_lock_0 = aie.lock(%tile_3_5, 1) {init = 0 : i32, sym_name = "A_L2L1_3_3_cons_cons_lock_0"}
    %A_L2L1_2_0_cons_buff_0 = aie.buffer(%tile_0_4) {address = 7168 : i32, sym_name = "A_L2L1_2_0_cons_buff_0"} : memref<32x32xi16> 
    %A_L2L1_2_0_cons_prod_lock_0 = aie.lock(%tile_0_4, 0) {init = 1 : i32, sym_name = "A_L2L1_2_0_cons_prod_lock_0"}
    %A_L2L1_2_0_cons_cons_lock_0 = aie.lock(%tile_0_4, 1) {init = 0 : i32, sym_name = "A_L2L1_2_0_cons_cons_lock_0"}
    %A_L2L1_2_1_cons_buff_0 = aie.buffer(%tile_1_4) {address = 7168 : i32, sym_name = "A_L2L1_2_1_cons_buff_0"} : memref<32x32xi16> 
    %A_L2L1_2_1_cons_prod_lock_0 = aie.lock(%tile_1_4, 0) {init = 1 : i32, sym_name = "A_L2L1_2_1_cons_prod_lock_0"}
    %A_L2L1_2_1_cons_cons_lock_0 = aie.lock(%tile_1_4, 1) {init = 0 : i32, sym_name = "A_L2L1_2_1_cons_cons_lock_0"}
    %A_L2L1_2_2_cons_buff_0 = aie.buffer(%tile_2_4) {address = 7168 : i32, sym_name = "A_L2L1_2_2_cons_buff_0"} : memref<32x32xi16> 
    %A_L2L1_2_2_cons_prod_lock_0 = aie.lock(%tile_2_4, 0) {init = 1 : i32, sym_name = "A_L2L1_2_2_cons_prod_lock_0"}
    %A_L2L1_2_2_cons_cons_lock_0 = aie.lock(%tile_2_4, 1) {init = 0 : i32, sym_name = "A_L2L1_2_2_cons_cons_lock_0"}
    %A_L2L1_2_3_cons_buff_0 = aie.buffer(%tile_3_4) {address = 7168 : i32, sym_name = "A_L2L1_2_3_cons_buff_0"} : memref<32x32xi16> 
    %A_L2L1_2_3_cons_prod_lock_0 = aie.lock(%tile_3_4, 0) {init = 1 : i32, sym_name = "A_L2L1_2_3_cons_prod_lock_0"}
    %A_L2L1_2_3_cons_cons_lock_0 = aie.lock(%tile_3_4, 1) {init = 0 : i32, sym_name = "A_L2L1_2_3_cons_cons_lock_0"}
    %A_L2L1_1_0_cons_buff_0 = aie.buffer(%tile_0_3) {address = 7168 : i32, sym_name = "A_L2L1_1_0_cons_buff_0"} : memref<32x32xi16> 
    %A_L2L1_1_0_cons_prod_lock_0 = aie.lock(%tile_0_3, 0) {init = 1 : i32, sym_name = "A_L2L1_1_0_cons_prod_lock_0"}
    %A_L2L1_1_0_cons_cons_lock_0 = aie.lock(%tile_0_3, 1) {init = 0 : i32, sym_name = "A_L2L1_1_0_cons_cons_lock_0"}
    %A_L2L1_1_1_cons_buff_0 = aie.buffer(%tile_1_3) {address = 7168 : i32, sym_name = "A_L2L1_1_1_cons_buff_0"} : memref<32x32xi16> 
    %A_L2L1_1_1_cons_prod_lock_0 = aie.lock(%tile_1_3, 0) {init = 1 : i32, sym_name = "A_L2L1_1_1_cons_prod_lock_0"}
    %A_L2L1_1_1_cons_cons_lock_0 = aie.lock(%tile_1_3, 1) {init = 0 : i32, sym_name = "A_L2L1_1_1_cons_cons_lock_0"}
    %A_L2L1_1_2_cons_buff_0 = aie.buffer(%tile_2_3) {address = 7168 : i32, sym_name = "A_L2L1_1_2_cons_buff_0"} : memref<32x32xi16> 
    %A_L2L1_1_2_cons_prod_lock_0 = aie.lock(%tile_2_3, 0) {init = 1 : i32, sym_name = "A_L2L1_1_2_cons_prod_lock_0"}
    %A_L2L1_1_2_cons_cons_lock_0 = aie.lock(%tile_2_3, 1) {init = 0 : i32, sym_name = "A_L2L1_1_2_cons_cons_lock_0"}
    %A_L2L1_1_3_cons_buff_0 = aie.buffer(%tile_3_3) {address = 7168 : i32, sym_name = "A_L2L1_1_3_cons_buff_0"} : memref<32x32xi16> 
    %A_L2L1_1_3_cons_prod_lock_0 = aie.lock(%tile_3_3, 0) {init = 1 : i32, sym_name = "A_L2L1_1_3_cons_prod_lock_0"}
    %A_L2L1_1_3_cons_cons_lock_0 = aie.lock(%tile_3_3, 1) {init = 0 : i32, sym_name = "A_L2L1_1_3_cons_cons_lock_0"}
    %A_L2L1_0_0_cons_buff_0 = aie.buffer(%tile_0_2) {address = 7168 : i32, sym_name = "A_L2L1_0_0_cons_buff_0"} : memref<32x32xi16> 
    %A_L2L1_0_0_cons_prod_lock_0 = aie.lock(%tile_0_2, 0) {init = 1 : i32, sym_name = "A_L2L1_0_0_cons_prod_lock_0"}
    %A_L2L1_0_0_cons_cons_lock_0 = aie.lock(%tile_0_2, 1) {init = 0 : i32, sym_name = "A_L2L1_0_0_cons_cons_lock_0"}
    %A_L2L1_0_1_cons_buff_0 = aie.buffer(%tile_1_2) {address = 7168 : i32, sym_name = "A_L2L1_0_1_cons_buff_0"} : memref<32x32xi16> 
    %A_L2L1_0_1_cons_prod_lock_0 = aie.lock(%tile_1_2, 0) {init = 1 : i32, sym_name = "A_L2L1_0_1_cons_prod_lock_0"}
    %A_L2L1_0_1_cons_cons_lock_0 = aie.lock(%tile_1_2, 1) {init = 0 : i32, sym_name = "A_L2L1_0_1_cons_cons_lock_0"}
    %A_L2L1_0_2_cons_buff_0 = aie.buffer(%tile_2_2) {address = 7168 : i32, sym_name = "A_L2L1_0_2_cons_buff_0"} : memref<32x32xi16> 
    %A_L2L1_0_2_cons_prod_lock_0 = aie.lock(%tile_2_2, 0) {init = 1 : i32, sym_name = "A_L2L1_0_2_cons_prod_lock_0"}
    %A_L2L1_0_2_cons_cons_lock_0 = aie.lock(%tile_2_2, 1) {init = 0 : i32, sym_name = "A_L2L1_0_2_cons_cons_lock_0"}
    %A_L2L1_0_3_cons_buff_0 = aie.buffer(%tile_3_2) {address = 7168 : i32, sym_name = "A_L2L1_0_3_cons_buff_0"} : memref<32x32xi16> 
    %A_L2L1_0_3_cons_prod_lock_0 = aie.lock(%tile_3_2, 0) {init = 1 : i32, sym_name = "A_L2L1_0_3_cons_prod_lock_0"}
    %A_L2L1_0_3_cons_cons_lock_0 = aie.lock(%tile_3_2, 1) {init = 0 : i32, sym_name = "A_L2L1_0_3_cons_cons_lock_0"}
    aie.flow(%mem_tile_0_1, DMA : 0, %tile_2_2, DMA : 0)
    aie.flow(%mem_tile_0_1, DMA : 0, %tile_1_2, DMA : 0)
    aie.flow(%mem_tile_0_1, DMA : 0, %tile_0_2, DMA : 0)
    aie.flow(%mem_tile_1_1, DMA : 0, %tile_2_3, DMA : 0)
    aie.flow(%mem_tile_1_1, DMA : 0, %tile_1_3, DMA : 0)
    aie.flow(%mem_tile_1_1, DMA : 0, %tile_0_3, DMA : 0)
    aie.flow(%mem_tile_2_1, DMA : 0, %tile_2_4, DMA : 0)
    aie.flow(%mem_tile_2_1, DMA : 0, %tile_1_4, DMA : 0)
    aie.flow(%mem_tile_2_1, DMA : 0, %tile_0_4, DMA : 0)
    aie.flow(%mem_tile_3_1, DMA : 0, %tile_2_5, DMA : 0)
    aie.flow(%mem_tile_3_1, DMA : 0, %tile_1_5, DMA : 0)
    aie.flow(%mem_tile_3_1, DMA : 0, %tile_0_5, DMA : 0)
    %C_L1L2_0_1 = aie.buffer(%tile_0_3) {address = 1024 : i32, sym_name = "C_L1L2_0_1"} : memref<32x32xi32> 
    %C_L1L2_0_2 = aie.buffer(%tile_0_4) {address = 1024 : i32, sym_name = "C_L1L2_0_2"} : memref<32x32xi32> 
    %C_L1L2_0_3 = aie.buffer(%tile_0_5) {address = 1024 : i32, sym_name = "C_L1L2_0_3"} : memref<32x32xi32> 
    %C_L1L2_1_1 = aie.buffer(%tile_1_3) {address = 1024 : i32, sym_name = "C_L1L2_1_1"} : memref<32x32xi32> 
    %C_L1L2_1_2 = aie.buffer(%tile_1_4) {address = 1024 : i32, sym_name = "C_L1L2_1_2"} : memref<32x32xi32> 
    %C_L1L2_1_3 = aie.buffer(%tile_1_5) {address = 1024 : i32, sym_name = "C_L1L2_1_3"} : memref<32x32xi32> 
    %C_L1L2_2_1 = aie.buffer(%tile_2_3) {address = 1024 : i32, sym_name = "C_L1L2_2_1"} : memref<32x32xi32> 
    %C_L1L2_2_2 = aie.buffer(%tile_2_4) {address = 1024 : i32, sym_name = "C_L1L2_2_2"} : memref<32x32xi32> 
    %C_L1L2_2_3 = aie.buffer(%tile_2_5) {address = 1024 : i32, sym_name = "C_L1L2_2_3"} : memref<32x32xi32> 
    %C_L1L2_3_1 = aie.buffer(%tile_3_3) {address = 1024 : i32, sym_name = "C_L1L2_3_1"} : memref<32x32xi32> 
    %C_L1L2_3_2 = aie.buffer(%tile_3_4) {address = 1024 : i32, sym_name = "C_L1L2_3_2"} : memref<32x32xi32> 
    %C_L1L2_3_3 = aie.buffer(%tile_3_5) {address = 1024 : i32, sym_name = "C_L1L2_3_3"} : memref<32x32xi32> 
    %core_0_2 = aie.core(%tile_0_2) {
      %c4 = arith.constant 4 : index
      %c16 = arith.constant 16 : index
      %c0 = arith.constant 0 : index
      %c4294967295 = arith.constant 4294967295 : index
      %c1 = arith.constant 1 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb8
      %1 = arith.cmpi slt, %0, %c4294967295 : index
      cf.cond_br %1, ^bb2, ^bb9
    ^bb2:  // pred: ^bb1
      cf.br ^bb3(%c0 : index)
    ^bb3(%2: index):  // 2 preds: ^bb2, ^bb7
      %3 = arith.cmpi slt, %2, %c16 : index
      cf.cond_br %3, ^bb4, ^bb8
    ^bb4:  // pred: ^bb3
      aie.use_lock(%C_L1L2_0_0_prod_lock_0, AcquireGreaterEqual, 1)
      func.call @zero_scalar_i32(%C_L1L2_0_0_buff_0) : (memref<32x32xi32>) -> ()
      cf.br ^bb5(%c0 : index)
    ^bb5(%4: index):  // 2 preds: ^bb4, ^bb6
      %5 = arith.cmpi slt, %4, %c4 : index
      cf.cond_br %5, ^bb6, ^bb7
    ^bb6:  // pred: ^bb5
      aie.use_lock(%A_L2L1_0_0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%B_L2L1_0_0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      func.call @matmul_scalar_cascade_get_only_i16_i32(%A_L2L1_0_0_cons_buff_0, %B_L2L1_0_0_cons_buff_0, %C_L1L2_0_0_buff_0) : (memref<32x32xi16>, memref<32x32xi16>, memref<32x32xi32>) -> ()
      aie.use_lock(%A_L2L1_0_0_cons_prod_lock_0, Release, 1)
      aie.use_lock(%B_L2L1_0_0_cons_prod_lock_0, Release, 1)
      %6 = arith.addi %4, %c1 : index
      cf.br ^bb5(%6 : index)
    ^bb7:  // pred: ^bb5
      aie.use_lock(%C_L1L2_0_0_cons_lock_0, Release, 1)
      %7 = arith.addi %2, %c1 : index
      cf.br ^bb3(%7 : index)
    ^bb8:  // pred: ^bb3
      %8 = arith.addi %0, %c1 : index
      cf.br ^bb1(%8 : index)
    ^bb9:  // pred: ^bb1
      aie.end
    } {link_with = "mm_32x32x32.o"}
    %core_1_2 = aie.core(%tile_1_2) {
      %c4 = arith.constant 4 : index
      %c16 = arith.constant 16 : index
      %c0 = arith.constant 0 : index
      %c4294967295 = arith.constant 4294967295 : index
      %c1 = arith.constant 1 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb8
      %1 = arith.cmpi slt, %0, %c4294967295 : index
      cf.cond_br %1, ^bb2, ^bb9
    ^bb2:  // pred: ^bb1
      cf.br ^bb3(%c0 : index)
    ^bb3(%2: index):  // 2 preds: ^bb2, ^bb7
      %3 = arith.cmpi slt, %2, %c16 : index
      cf.cond_br %3, ^bb4, ^bb8
    ^bb4:  // pred: ^bb3
      aie.use_lock(%C_L1L2_1_0_prod_lock_0, AcquireGreaterEqual, 1)
      func.call @zero_scalar_i32(%C_L1L2_1_0_buff_0) : (memref<32x32xi32>) -> ()
      cf.br ^bb5(%c0 : index)
    ^bb5(%4: index):  // 2 preds: ^bb4, ^bb6
      %5 = arith.cmpi slt, %4, %c4 : index
      cf.cond_br %5, ^bb6, ^bb7
    ^bb6:  // pred: ^bb5
      aie.use_lock(%A_L2L1_0_1_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%B_L2L1_1_0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      func.call @matmul_scalar_cascade_get_only_i16_i32(%A_L2L1_0_1_cons_buff_0, %B_L2L1_1_0_cons_buff_0, %C_L1L2_1_0_buff_0) : (memref<32x32xi16>, memref<32x32xi16>, memref<32x32xi32>) -> ()
      aie.use_lock(%A_L2L1_0_1_cons_prod_lock_0, Release, 1)
      aie.use_lock(%B_L2L1_1_0_cons_prod_lock_0, Release, 1)
      %6 = arith.addi %4, %c1 : index
      cf.br ^bb5(%6 : index)
    ^bb7:  // pred: ^bb5
      aie.use_lock(%C_L1L2_1_0_cons_lock_0, Release, 1)
      %7 = arith.addi %2, %c1 : index
      cf.br ^bb3(%7 : index)
    ^bb8:  // pred: ^bb3
      %8 = arith.addi %0, %c1 : index
      cf.br ^bb1(%8 : index)
    ^bb9:  // pred: ^bb1
      aie.end
    } {link_with = "mm_32x32x32.o"}
    %core_2_2 = aie.core(%tile_2_2) {
      %c4 = arith.constant 4 : index
      %c16 = arith.constant 16 : index
      %c0 = arith.constant 0 : index
      %c4294967295 = arith.constant 4294967295 : index
      %c1 = arith.constant 1 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb8
      %1 = arith.cmpi slt, %0, %c4294967295 : index
      cf.cond_br %1, ^bb2, ^bb9
    ^bb2:  // pred: ^bb1
      cf.br ^bb3(%c0 : index)
    ^bb3(%2: index):  // 2 preds: ^bb2, ^bb7
      %3 = arith.cmpi slt, %2, %c16 : index
      cf.cond_br %3, ^bb4, ^bb8
    ^bb4:  // pred: ^bb3
      aie.use_lock(%C_L1L2_2_0_prod_lock_0, AcquireGreaterEqual, 1)
      func.call @zero_scalar_i32(%C_L1L2_2_0_buff_0) : (memref<32x32xi32>) -> ()
      cf.br ^bb5(%c0 : index)
    ^bb5(%4: index):  // 2 preds: ^bb4, ^bb6
      %5 = arith.cmpi slt, %4, %c4 : index
      cf.cond_br %5, ^bb6, ^bb7
    ^bb6:  // pred: ^bb5
      aie.use_lock(%A_L2L1_0_2_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%B_L2L1_2_0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      func.call @matmul_scalar_cascade_get_only_i16_i32(%A_L2L1_0_2_cons_buff_0, %B_L2L1_2_0_cons_buff_0, %C_L1L2_2_0_buff_0) : (memref<32x32xi16>, memref<32x32xi16>, memref<32x32xi32>) -> ()
      aie.use_lock(%A_L2L1_0_2_cons_prod_lock_0, Release, 1)
      aie.use_lock(%B_L2L1_2_0_cons_prod_lock_0, Release, 1)
      %6 = arith.addi %4, %c1 : index
      cf.br ^bb5(%6 : index)
    ^bb7:  // pred: ^bb5
      aie.use_lock(%C_L1L2_2_0_cons_lock_0, Release, 1)
      %7 = arith.addi %2, %c1 : index
      cf.br ^bb3(%7 : index)
    ^bb8:  // pred: ^bb3
      %8 = arith.addi %0, %c1 : index
      cf.br ^bb1(%8 : index)
    ^bb9:  // pred: ^bb1
      aie.end
    } {link_with = "mm_32x32x32.o"}
    %core_3_2 = aie.core(%tile_3_2) {
      %c4 = arith.constant 4 : index
      %c16 = arith.constant 16 : index
      %c0 = arith.constant 0 : index
      %c4294967295 = arith.constant 4294967295 : index
      %c1 = arith.constant 1 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb8
      %1 = arith.cmpi slt, %0, %c4294967295 : index
      cf.cond_br %1, ^bb2, ^bb9
    ^bb2:  // pred: ^bb1
      cf.br ^bb3(%c0 : index)
    ^bb3(%2: index):  // 2 preds: ^bb2, ^bb7
      %3 = arith.cmpi slt, %2, %c16 : index
      cf.cond_br %3, ^bb4, ^bb8
    ^bb4:  // pred: ^bb3
      aie.use_lock(%C_L1L2_3_0_prod_lock_0, AcquireGreaterEqual, 1)
      func.call @zero_scalar_i32(%C_L1L2_3_0_buff_0) : (memref<32x32xi32>) -> ()
      cf.br ^bb5(%c0 : index)
    ^bb5(%4: index):  // 2 preds: ^bb4, ^bb6
      %5 = arith.cmpi slt, %4, %c4 : index
      cf.cond_br %5, ^bb6, ^bb7
    ^bb6:  // pred: ^bb5
      aie.use_lock(%A_L2L1_0_3_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%B_L2L1_3_0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      func.call @matmul_scalar_cascade_get_only_i16_i32(%A_L2L1_0_3_cons_buff_0, %B_L2L1_3_0_cons_buff_0, %C_L1L2_3_0_buff_0) : (memref<32x32xi16>, memref<32x32xi16>, memref<32x32xi32>) -> ()
      aie.use_lock(%A_L2L1_0_3_cons_prod_lock_0, Release, 1)
      aie.use_lock(%B_L2L1_3_0_cons_prod_lock_0, Release, 1)
      %6 = arith.addi %4, %c1 : index
      cf.br ^bb5(%6 : index)
    ^bb7:  // pred: ^bb5
      aie.use_lock(%C_L1L2_3_0_cons_lock_0, Release, 1)
      %7 = arith.addi %2, %c1 : index
      cf.br ^bb3(%7 : index)
    ^bb8:  // pred: ^bb3
      %8 = arith.addi %0, %c1 : index
      cf.br ^bb1(%8 : index)
    ^bb9:  // pred: ^bb1
      aie.end
    } {link_with = "mm_32x32x32.o"}
    %core_0_3 = aie.core(%tile_0_3) {
      %c4 = arith.constant 4 : index
      %c16 = arith.constant 16 : index
      %c0 = arith.constant 0 : index
      %c4294967295 = arith.constant 4294967295 : index
      %c1 = arith.constant 1 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb8
      %1 = arith.cmpi slt, %0, %c4294967295 : index
      cf.cond_br %1, ^bb2, ^bb9
    ^bb2:  // pred: ^bb1
      cf.br ^bb3(%c0 : index)
    ^bb3(%2: index):  // 2 preds: ^bb2, ^bb7
      %3 = arith.cmpi slt, %2, %c16 : index
      cf.cond_br %3, ^bb4, ^bb8
    ^bb4:  // pred: ^bb3
      cf.br ^bb5(%c0 : index)
    ^bb5(%4: index):  // 2 preds: ^bb4, ^bb6
      %5 = arith.cmpi slt, %4, %c4 : index
      cf.cond_br %5, ^bb6, ^bb7
    ^bb6:  // pred: ^bb5
      aie.use_lock(%A_L2L1_1_0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%B_L2L1_0_1_cons_cons_lock_0, AcquireGreaterEqual, 1)
      func.call @matmul_scalar_cascade_put_get_i16_i32(%A_L2L1_1_0_cons_buff_0, %B_L2L1_0_1_cons_buff_0, %C_L1L2_0_1) : (memref<32x32xi16>, memref<32x32xi16>, memref<32x32xi32>) -> ()
      aie.use_lock(%A_L2L1_1_0_cons_prod_lock_0, Release, 1)
      aie.use_lock(%B_L2L1_0_1_cons_prod_lock_0, Release, 1)
      %6 = arith.addi %4, %c1 : index
      cf.br ^bb5(%6 : index)
    ^bb7:  // pred: ^bb5
      %7 = arith.addi %2, %c1 : index
      cf.br ^bb3(%7 : index)
    ^bb8:  // pred: ^bb3
      %8 = arith.addi %0, %c1 : index
      cf.br ^bb1(%8 : index)
    ^bb9:  // pred: ^bb1
      aie.end
    } {link_with = "mm_32x32x32.o"}
    %core_1_3 = aie.core(%tile_1_3) {
      %c4 = arith.constant 4 : index
      %c16 = arith.constant 16 : index
      %c0 = arith.constant 0 : index
      %c4294967295 = arith.constant 4294967295 : index
      %c1 = arith.constant 1 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb8
      %1 = arith.cmpi slt, %0, %c4294967295 : index
      cf.cond_br %1, ^bb2, ^bb9
    ^bb2:  // pred: ^bb1
      cf.br ^bb3(%c0 : index)
    ^bb3(%2: index):  // 2 preds: ^bb2, ^bb7
      %3 = arith.cmpi slt, %2, %c16 : index
      cf.cond_br %3, ^bb4, ^bb8
    ^bb4:  // pred: ^bb3
      cf.br ^bb5(%c0 : index)
    ^bb5(%4: index):  // 2 preds: ^bb4, ^bb6
      %5 = arith.cmpi slt, %4, %c4 : index
      cf.cond_br %5, ^bb6, ^bb7
    ^bb6:  // pred: ^bb5
      aie.use_lock(%A_L2L1_1_1_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%B_L2L1_1_1_cons_cons_lock_0, AcquireGreaterEqual, 1)
      func.call @matmul_scalar_cascade_put_get_i16_i32(%A_L2L1_1_1_cons_buff_0, %B_L2L1_1_1_cons_buff_0, %C_L1L2_1_1) : (memref<32x32xi16>, memref<32x32xi16>, memref<32x32xi32>) -> ()
      aie.use_lock(%A_L2L1_1_1_cons_prod_lock_0, Release, 1)
      aie.use_lock(%B_L2L1_1_1_cons_prod_lock_0, Release, 1)
      %6 = arith.addi %4, %c1 : index
      cf.br ^bb5(%6 : index)
    ^bb7:  // pred: ^bb5
      %7 = arith.addi %2, %c1 : index
      cf.br ^bb3(%7 : index)
    ^bb8:  // pred: ^bb3
      %8 = arith.addi %0, %c1 : index
      cf.br ^bb1(%8 : index)
    ^bb9:  // pred: ^bb1
      aie.end
    } {link_with = "mm_32x32x32.o"}
    %core_2_3 = aie.core(%tile_2_3) {
      %c4 = arith.constant 4 : index
      %c16 = arith.constant 16 : index
      %c0 = arith.constant 0 : index
      %c4294967295 = arith.constant 4294967295 : index
      %c1 = arith.constant 1 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb8
      %1 = arith.cmpi slt, %0, %c4294967295 : index
      cf.cond_br %1, ^bb2, ^bb9
    ^bb2:  // pred: ^bb1
      cf.br ^bb3(%c0 : index)
    ^bb3(%2: index):  // 2 preds: ^bb2, ^bb7
      %3 = arith.cmpi slt, %2, %c16 : index
      cf.cond_br %3, ^bb4, ^bb8
    ^bb4:  // pred: ^bb3
      cf.br ^bb5(%c0 : index)
    ^bb5(%4: index):  // 2 preds: ^bb4, ^bb6
      %5 = arith.cmpi slt, %4, %c4 : index
      cf.cond_br %5, ^bb6, ^bb7
    ^bb6:  // pred: ^bb5
      aie.use_lock(%A_L2L1_1_2_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%B_L2L1_2_1_cons_cons_lock_0, AcquireGreaterEqual, 1)
      func.call @matmul_scalar_cascade_put_get_i16_i32(%A_L2L1_1_2_cons_buff_0, %B_L2L1_2_1_cons_buff_0, %C_L1L2_2_1) : (memref<32x32xi16>, memref<32x32xi16>, memref<32x32xi32>) -> ()
      aie.use_lock(%A_L2L1_1_2_cons_prod_lock_0, Release, 1)
      aie.use_lock(%B_L2L1_2_1_cons_prod_lock_0, Release, 1)
      %6 = arith.addi %4, %c1 : index
      cf.br ^bb5(%6 : index)
    ^bb7:  // pred: ^bb5
      %7 = arith.addi %2, %c1 : index
      cf.br ^bb3(%7 : index)
    ^bb8:  // pred: ^bb3
      %8 = arith.addi %0, %c1 : index
      cf.br ^bb1(%8 : index)
    ^bb9:  // pred: ^bb1
      aie.end
    } {link_with = "mm_32x32x32.o"}
    %core_3_3 = aie.core(%tile_3_3) {
      %c4 = arith.constant 4 : index
      %c16 = arith.constant 16 : index
      %c0 = arith.constant 0 : index
      %c4294967295 = arith.constant 4294967295 : index
      %c1 = arith.constant 1 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb8
      %1 = arith.cmpi slt, %0, %c4294967295 : index
      cf.cond_br %1, ^bb2, ^bb9
    ^bb2:  // pred: ^bb1
      cf.br ^bb3(%c0 : index)
    ^bb3(%2: index):  // 2 preds: ^bb2, ^bb7
      %3 = arith.cmpi slt, %2, %c16 : index
      cf.cond_br %3, ^bb4, ^bb8
    ^bb4:  // pred: ^bb3
      cf.br ^bb5(%c0 : index)
    ^bb5(%4: index):  // 2 preds: ^bb4, ^bb6
      %5 = arith.cmpi slt, %4, %c4 : index
      cf.cond_br %5, ^bb6, ^bb7
    ^bb6:  // pred: ^bb5
      aie.use_lock(%A_L2L1_1_3_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%B_L2L1_3_1_cons_cons_lock_0, AcquireGreaterEqual, 1)
      func.call @matmul_scalar_cascade_put_get_i16_i32(%A_L2L1_1_3_cons_buff_0, %B_L2L1_3_1_cons_buff_0, %C_L1L2_3_1) : (memref<32x32xi16>, memref<32x32xi16>, memref<32x32xi32>) -> ()
      aie.use_lock(%A_L2L1_1_3_cons_prod_lock_0, Release, 1)
      aie.use_lock(%B_L2L1_3_1_cons_prod_lock_0, Release, 1)
      %6 = arith.addi %4, %c1 : index
      cf.br ^bb5(%6 : index)
    ^bb7:  // pred: ^bb5
      %7 = arith.addi %2, %c1 : index
      cf.br ^bb3(%7 : index)
    ^bb8:  // pred: ^bb3
      %8 = arith.addi %0, %c1 : index
      cf.br ^bb1(%8 : index)
    ^bb9:  // pred: ^bb1
      aie.end
    } {link_with = "mm_32x32x32.o"}
    %core_0_4 = aie.core(%tile_0_4) {
      %c4 = arith.constant 4 : index
      %c16 = arith.constant 16 : index
      %c0 = arith.constant 0 : index
      %c4294967295 = arith.constant 4294967295 : index
      %c1 = arith.constant 1 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb8
      %1 = arith.cmpi slt, %0, %c4294967295 : index
      cf.cond_br %1, ^bb2, ^bb9
    ^bb2:  // pred: ^bb1
      cf.br ^bb3(%c0 : index)
    ^bb3(%2: index):  // 2 preds: ^bb2, ^bb7
      %3 = arith.cmpi slt, %2, %c16 : index
      cf.cond_br %3, ^bb4, ^bb8
    ^bb4:  // pred: ^bb3
      cf.br ^bb5(%c0 : index)
    ^bb5(%4: index):  // 2 preds: ^bb4, ^bb6
      %5 = arith.cmpi slt, %4, %c4 : index
      cf.cond_br %5, ^bb6, ^bb7
    ^bb6:  // pred: ^bb5
      aie.use_lock(%A_L2L1_2_0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%B_L2L1_0_2_cons_cons_lock_0, AcquireGreaterEqual, 1)
      func.call @matmul_scalar_cascade_put_get_i16_i32(%A_L2L1_2_0_cons_buff_0, %B_L2L1_0_2_cons_buff_0, %C_L1L2_0_2) : (memref<32x32xi16>, memref<32x32xi16>, memref<32x32xi32>) -> ()
      aie.use_lock(%A_L2L1_2_0_cons_prod_lock_0, Release, 1)
      aie.use_lock(%B_L2L1_0_2_cons_prod_lock_0, Release, 1)
      %6 = arith.addi %4, %c1 : index
      cf.br ^bb5(%6 : index)
    ^bb7:  // pred: ^bb5
      %7 = arith.addi %2, %c1 : index
      cf.br ^bb3(%7 : index)
    ^bb8:  // pred: ^bb3
      %8 = arith.addi %0, %c1 : index
      cf.br ^bb1(%8 : index)
    ^bb9:  // pred: ^bb1
      aie.end
    } {link_with = "mm_32x32x32.o"}
    %core_1_4 = aie.core(%tile_1_4) {
      %c4 = arith.constant 4 : index
      %c16 = arith.constant 16 : index
      %c0 = arith.constant 0 : index
      %c4294967295 = arith.constant 4294967295 : index
      %c1 = arith.constant 1 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb8
      %1 = arith.cmpi slt, %0, %c4294967295 : index
      cf.cond_br %1, ^bb2, ^bb9
    ^bb2:  // pred: ^bb1
      cf.br ^bb3(%c0 : index)
    ^bb3(%2: index):  // 2 preds: ^bb2, ^bb7
      %3 = arith.cmpi slt, %2, %c16 : index
      cf.cond_br %3, ^bb4, ^bb8
    ^bb4:  // pred: ^bb3
      cf.br ^bb5(%c0 : index)
    ^bb5(%4: index):  // 2 preds: ^bb4, ^bb6
      %5 = arith.cmpi slt, %4, %c4 : index
      cf.cond_br %5, ^bb6, ^bb7
    ^bb6:  // pred: ^bb5
      aie.use_lock(%A_L2L1_2_1_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%B_L2L1_1_2_cons_cons_lock_0, AcquireGreaterEqual, 1)
      func.call @matmul_scalar_cascade_put_get_i16_i32(%A_L2L1_2_1_cons_buff_0, %B_L2L1_1_2_cons_buff_0, %C_L1L2_1_2) : (memref<32x32xi16>, memref<32x32xi16>, memref<32x32xi32>) -> ()
      aie.use_lock(%A_L2L1_2_1_cons_prod_lock_0, Release, 1)
      aie.use_lock(%B_L2L1_1_2_cons_prod_lock_0, Release, 1)
      %6 = arith.addi %4, %c1 : index
      cf.br ^bb5(%6 : index)
    ^bb7:  // pred: ^bb5
      %7 = arith.addi %2, %c1 : index
      cf.br ^bb3(%7 : index)
    ^bb8:  // pred: ^bb3
      %8 = arith.addi %0, %c1 : index
      cf.br ^bb1(%8 : index)
    ^bb9:  // pred: ^bb1
      aie.end
    } {link_with = "mm_32x32x32.o"}
    %core_2_4 = aie.core(%tile_2_4) {
      %c4 = arith.constant 4 : index
      %c16 = arith.constant 16 : index
      %c0 = arith.constant 0 : index
      %c4294967295 = arith.constant 4294967295 : index
      %c1 = arith.constant 1 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb8
      %1 = arith.cmpi slt, %0, %c4294967295 : index
      cf.cond_br %1, ^bb2, ^bb9
    ^bb2:  // pred: ^bb1
      cf.br ^bb3(%c0 : index)
    ^bb3(%2: index):  // 2 preds: ^bb2, ^bb7
      %3 = arith.cmpi slt, %2, %c16 : index
      cf.cond_br %3, ^bb4, ^bb8
    ^bb4:  // pred: ^bb3
      cf.br ^bb5(%c0 : index)
    ^bb5(%4: index):  // 2 preds: ^bb4, ^bb6
      %5 = arith.cmpi slt, %4, %c4 : index
      cf.cond_br %5, ^bb6, ^bb7
    ^bb6:  // pred: ^bb5
      aie.use_lock(%A_L2L1_2_2_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%B_L2L1_2_2_cons_cons_lock_0, AcquireGreaterEqual, 1)
      func.call @matmul_scalar_cascade_put_get_i16_i32(%A_L2L1_2_2_cons_buff_0, %B_L2L1_2_2_cons_buff_0, %C_L1L2_2_2) : (memref<32x32xi16>, memref<32x32xi16>, memref<32x32xi32>) -> ()
      aie.use_lock(%A_L2L1_2_2_cons_prod_lock_0, Release, 1)
      aie.use_lock(%B_L2L1_2_2_cons_prod_lock_0, Release, 1)
      %6 = arith.addi %4, %c1 : index
      cf.br ^bb5(%6 : index)
    ^bb7:  // pred: ^bb5
      %7 = arith.addi %2, %c1 : index
      cf.br ^bb3(%7 : index)
    ^bb8:  // pred: ^bb3
      %8 = arith.addi %0, %c1 : index
      cf.br ^bb1(%8 : index)
    ^bb9:  // pred: ^bb1
      aie.end
    } {link_with = "mm_32x32x32.o"}
    %core_3_4 = aie.core(%tile_3_4) {
      %c4 = arith.constant 4 : index
      %c16 = arith.constant 16 : index
      %c0 = arith.constant 0 : index
      %c4294967295 = arith.constant 4294967295 : index
      %c1 = arith.constant 1 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb8
      %1 = arith.cmpi slt, %0, %c4294967295 : index
      cf.cond_br %1, ^bb2, ^bb9
    ^bb2:  // pred: ^bb1
      cf.br ^bb3(%c0 : index)
    ^bb3(%2: index):  // 2 preds: ^bb2, ^bb7
      %3 = arith.cmpi slt, %2, %c16 : index
      cf.cond_br %3, ^bb4, ^bb8
    ^bb4:  // pred: ^bb3
      cf.br ^bb5(%c0 : index)
    ^bb5(%4: index):  // 2 preds: ^bb4, ^bb6
      %5 = arith.cmpi slt, %4, %c4 : index
      cf.cond_br %5, ^bb6, ^bb7
    ^bb6:  // pred: ^bb5
      aie.use_lock(%A_L2L1_2_3_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%B_L2L1_3_2_cons_cons_lock_0, AcquireGreaterEqual, 1)
      func.call @matmul_scalar_cascade_put_get_i16_i32(%A_L2L1_2_3_cons_buff_0, %B_L2L1_3_2_cons_buff_0, %C_L1L2_3_2) : (memref<32x32xi16>, memref<32x32xi16>, memref<32x32xi32>) -> ()
      aie.use_lock(%A_L2L1_2_3_cons_prod_lock_0, Release, 1)
      aie.use_lock(%B_L2L1_3_2_cons_prod_lock_0, Release, 1)
      %6 = arith.addi %4, %c1 : index
      cf.br ^bb5(%6 : index)
    ^bb7:  // pred: ^bb5
      %7 = arith.addi %2, %c1 : index
      cf.br ^bb3(%7 : index)
    ^bb8:  // pred: ^bb3
      %8 = arith.addi %0, %c1 : index
      cf.br ^bb1(%8 : index)
    ^bb9:  // pred: ^bb1
      aie.end
    } {link_with = "mm_32x32x32.o"}
    %core_0_5 = aie.core(%tile_0_5) {
      %c4 = arith.constant 4 : index
      %c16 = arith.constant 16 : index
      %c0 = arith.constant 0 : index
      %c4294967295 = arith.constant 4294967295 : index
      %c1 = arith.constant 1 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb8
      %1 = arith.cmpi slt, %0, %c4294967295 : index
      cf.cond_br %1, ^bb2, ^bb9
    ^bb2:  // pred: ^bb1
      cf.br ^bb3(%c0 : index)
    ^bb3(%2: index):  // 2 preds: ^bb2, ^bb7
      %3 = arith.cmpi slt, %2, %c16 : index
      cf.cond_br %3, ^bb4, ^bb8
    ^bb4:  // pred: ^bb3
      cf.br ^bb5(%c0 : index)
    ^bb5(%4: index):  // 2 preds: ^bb4, ^bb6
      %5 = arith.cmpi slt, %4, %c4 : index
      cf.cond_br %5, ^bb6, ^bb7
    ^bb6:  // pred: ^bb5
      aie.use_lock(%A_L2L1_3_0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%B_L2L1_0_3_cons_cons_lock_0, AcquireGreaterEqual, 1)
      func.call @matmul_scalar_cascade_put_only_i16_i32(%A_L2L1_3_0_cons_buff_0, %B_L2L1_0_3_cons_buff_0, %C_L1L2_0_3) : (memref<32x32xi16>, memref<32x32xi16>, memref<32x32xi32>) -> ()
      aie.use_lock(%A_L2L1_3_0_cons_prod_lock_0, Release, 1)
      aie.use_lock(%B_L2L1_0_3_cons_prod_lock_0, Release, 1)
      %6 = arith.addi %4, %c1 : index
      cf.br ^bb5(%6 : index)
    ^bb7:  // pred: ^bb5
      %7 = arith.addi %2, %c1 : index
      cf.br ^bb3(%7 : index)
    ^bb8:  // pred: ^bb3
      %8 = arith.addi %0, %c1 : index
      cf.br ^bb1(%8 : index)
    ^bb9:  // pred: ^bb1
      aie.end
    } {link_with = "mm_32x32x32.o"}
    %core_1_5 = aie.core(%tile_1_5) {
      %c4 = arith.constant 4 : index
      %c16 = arith.constant 16 : index
      %c0 = arith.constant 0 : index
      %c4294967295 = arith.constant 4294967295 : index
      %c1 = arith.constant 1 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb8
      %1 = arith.cmpi slt, %0, %c4294967295 : index
      cf.cond_br %1, ^bb2, ^bb9
    ^bb2:  // pred: ^bb1
      cf.br ^bb3(%c0 : index)
    ^bb3(%2: index):  // 2 preds: ^bb2, ^bb7
      %3 = arith.cmpi slt, %2, %c16 : index
      cf.cond_br %3, ^bb4, ^bb8
    ^bb4:  // pred: ^bb3
      cf.br ^bb5(%c0 : index)
    ^bb5(%4: index):  // 2 preds: ^bb4, ^bb6
      %5 = arith.cmpi slt, %4, %c4 : index
      cf.cond_br %5, ^bb6, ^bb7
    ^bb6:  // pred: ^bb5
      aie.use_lock(%A_L2L1_3_1_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%B_L2L1_1_3_cons_cons_lock_0, AcquireGreaterEqual, 1)
      func.call @matmul_scalar_cascade_put_only_i16_i32(%A_L2L1_3_1_cons_buff_0, %B_L2L1_1_3_cons_buff_0, %C_L1L2_1_3) : (memref<32x32xi16>, memref<32x32xi16>, memref<32x32xi32>) -> ()
      aie.use_lock(%A_L2L1_3_1_cons_prod_lock_0, Release, 1)
      aie.use_lock(%B_L2L1_1_3_cons_prod_lock_0, Release, 1)
      %6 = arith.addi %4, %c1 : index
      cf.br ^bb5(%6 : index)
    ^bb7:  // pred: ^bb5
      %7 = arith.addi %2, %c1 : index
      cf.br ^bb3(%7 : index)
    ^bb8:  // pred: ^bb3
      %8 = arith.addi %0, %c1 : index
      cf.br ^bb1(%8 : index)
    ^bb9:  // pred: ^bb1
      aie.end
    } {link_with = "mm_32x32x32.o"}
    %core_2_5 = aie.core(%tile_2_5) {
      %c4 = arith.constant 4 : index
      %c16 = arith.constant 16 : index
      %c0 = arith.constant 0 : index
      %c4294967295 = arith.constant 4294967295 : index
      %c1 = arith.constant 1 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb8
      %1 = arith.cmpi slt, %0, %c4294967295 : index
      cf.cond_br %1, ^bb2, ^bb9
    ^bb2:  // pred: ^bb1
      cf.br ^bb3(%c0 : index)
    ^bb3(%2: index):  // 2 preds: ^bb2, ^bb7
      %3 = arith.cmpi slt, %2, %c16 : index
      cf.cond_br %3, ^bb4, ^bb8
    ^bb4:  // pred: ^bb3
      cf.br ^bb5(%c0 : index)
    ^bb5(%4: index):  // 2 preds: ^bb4, ^bb6
      %5 = arith.cmpi slt, %4, %c4 : index
      cf.cond_br %5, ^bb6, ^bb7
    ^bb6:  // pred: ^bb5
      aie.use_lock(%A_L2L1_3_2_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%B_L2L1_2_3_cons_cons_lock_0, AcquireGreaterEqual, 1)
      func.call @matmul_scalar_cascade_put_only_i16_i32(%A_L2L1_3_2_cons_buff_0, %B_L2L1_2_3_cons_buff_0, %C_L1L2_2_3) : (memref<32x32xi16>, memref<32x32xi16>, memref<32x32xi32>) -> ()
      aie.use_lock(%A_L2L1_3_2_cons_prod_lock_0, Release, 1)
      aie.use_lock(%B_L2L1_2_3_cons_prod_lock_0, Release, 1)
      %6 = arith.addi %4, %c1 : index
      cf.br ^bb5(%6 : index)
    ^bb7:  // pred: ^bb5
      %7 = arith.addi %2, %c1 : index
      cf.br ^bb3(%7 : index)
    ^bb8:  // pred: ^bb3
      %8 = arith.addi %0, %c1 : index
      cf.br ^bb1(%8 : index)
    ^bb9:  // pred: ^bb1
      aie.end
    } {link_with = "mm_32x32x32.o"}
    %core_3_5 = aie.core(%tile_3_5) {
      %c4 = arith.constant 4 : index
      %c16 = arith.constant 16 : index
      %c0 = arith.constant 0 : index
      %c4294967295 = arith.constant 4294967295 : index
      %c1 = arith.constant 1 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb8
      %1 = arith.cmpi slt, %0, %c4294967295 : index
      cf.cond_br %1, ^bb2, ^bb9
    ^bb2:  // pred: ^bb1
      cf.br ^bb3(%c0 : index)
    ^bb3(%2: index):  // 2 preds: ^bb2, ^bb7
      %3 = arith.cmpi slt, %2, %c16 : index
      cf.cond_br %3, ^bb4, ^bb8
    ^bb4:  // pred: ^bb3
      cf.br ^bb5(%c0 : index)
    ^bb5(%4: index):  // 2 preds: ^bb4, ^bb6
      %5 = arith.cmpi slt, %4, %c4 : index
      cf.cond_br %5, ^bb6, ^bb7
    ^bb6:  // pred: ^bb5
      aie.use_lock(%A_L2L1_3_3_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%B_L2L1_3_3_cons_cons_lock_0, AcquireGreaterEqual, 1)
      func.call @matmul_scalar_cascade_put_only_i16_i32(%A_L2L1_3_3_cons_buff_0, %B_L2L1_3_3_cons_buff_0, %C_L1L2_3_3) : (memref<32x32xi16>, memref<32x32xi16>, memref<32x32xi32>) -> ()
      aie.use_lock(%A_L2L1_3_3_cons_prod_lock_0, Release, 1)
      aie.use_lock(%B_L2L1_3_3_cons_prod_lock_0, Release, 1)
      %6 = arith.addi %4, %c1 : index
      cf.br ^bb5(%6 : index)
    ^bb7:  // pred: ^bb5
      %7 = arith.addi %2, %c1 : index
      cf.br ^bb3(%7 : index)
    ^bb8:  // pred: ^bb3
      %8 = arith.addi %0, %c1 : index
      cf.br ^bb1(%8 : index)
    ^bb9:  // pred: ^bb1
      aie.end
    } {link_with = "mm_32x32x32.o"}
    aie.runtime_sequence(%arg0: memref<262144xi16>, %arg1: memref<262144xi16>, %arg2: memref<262144xi32>) {
      aiex.npu.dma_memcpy_nd(%arg2[0, 0, 0, 0][5, 4, 32, 32][16384, 128, 512, 1]) {id = 0 : i64, metadata = @C_L2L3_0_shim_alloc} : memref<262144xi32>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 0][4, 4, 32, 32][0, 128, 512, 1]) {id = 1 : i64, metadata = @A_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 0][4, 4, 128, 32][128, 65536, 512, 1]) {id = 2 : i64, metadata = @B_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 16384][4, 4, 32, 32][0, 128, 512, 1]) {id = 3 : i64, metadata = @A_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 0][4, 4, 128, 32][128, 65536, 512, 1]) {id = 4 : i64, metadata = @B_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 32768][4, 4, 32, 32][0, 128, 512, 1]) {id = 5 : i64, metadata = @A_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 0][4, 4, 128, 32][128, 65536, 512, 1]) {id = 6 : i64, metadata = @B_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 49152][4, 4, 32, 32][0, 128, 512, 1]) {id = 7 : i64, metadata = @A_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 0][4, 4, 128, 32][128, 65536, 512, 1]) {id = 8 : i64, metadata = @B_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 65536][4, 4, 32, 32][0, 128, 512, 1]) {id = 9 : i64, metadata = @A_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 0][4, 4, 128, 32][128, 65536, 512, 1]) {id = 10 : i64, metadata = @B_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg2[0, 0, 0, 32][5, 4, 32, 32][16384, 128, 512, 1]) {id = 0 : i64, metadata = @C_L2L3_1_shim_alloc} : memref<262144xi32>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 32][4, 4, 32, 32][0, 128, 512, 1]) {id = 1 : i64, metadata = @A_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 32][4, 4, 128, 32][128, 65536, 512, 1]) {id = 2 : i64, metadata = @B_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 16416][4, 4, 32, 32][0, 128, 512, 1]) {id = 3 : i64, metadata = @A_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 32][4, 4, 128, 32][128, 65536, 512, 1]) {id = 4 : i64, metadata = @B_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 32800][4, 4, 32, 32][0, 128, 512, 1]) {id = 5 : i64, metadata = @A_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 32][4, 4, 128, 32][128, 65536, 512, 1]) {id = 6 : i64, metadata = @B_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 49184][4, 4, 32, 32][0, 128, 512, 1]) {id = 7 : i64, metadata = @A_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 32][4, 4, 128, 32][128, 65536, 512, 1]) {id = 8 : i64, metadata = @B_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 65568][4, 4, 32, 32][0, 128, 512, 1]) {id = 9 : i64, metadata = @A_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 32][4, 4, 128, 32][128, 65536, 512, 1]) {id = 10 : i64, metadata = @B_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg2[0, 0, 0, 64][5, 4, 32, 32][16384, 128, 512, 1]) {id = 0 : i64, metadata = @C_L2L3_2_shim_alloc} : memref<262144xi32>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 64][4, 4, 32, 32][0, 128, 512, 1]) {id = 1 : i64, metadata = @A_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 64][4, 4, 128, 32][128, 65536, 512, 1]) {id = 2 : i64, metadata = @B_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 16448][4, 4, 32, 32][0, 128, 512, 1]) {id = 3 : i64, metadata = @A_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 64][4, 4, 128, 32][128, 65536, 512, 1]) {id = 4 : i64, metadata = @B_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 32832][4, 4, 32, 32][0, 128, 512, 1]) {id = 5 : i64, metadata = @A_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 64][4, 4, 128, 32][128, 65536, 512, 1]) {id = 6 : i64, metadata = @B_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 49216][4, 4, 32, 32][0, 128, 512, 1]) {id = 7 : i64, metadata = @A_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 64][4, 4, 128, 32][128, 65536, 512, 1]) {id = 8 : i64, metadata = @B_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 65600][4, 4, 32, 32][0, 128, 512, 1]) {id = 9 : i64, metadata = @A_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 64][4, 4, 128, 32][128, 65536, 512, 1]) {id = 10 : i64, metadata = @B_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg2[0, 0, 0, 96][5, 4, 32, 32][16384, 128, 512, 1]) {id = 0 : i64, metadata = @C_L2L3_3_shim_alloc} : memref<262144xi32>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 96][4, 4, 32, 32][0, 128, 512, 1]) {id = 1 : i64, metadata = @A_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 96][4, 4, 128, 32][128, 65536, 512, 1]) {id = 2 : i64, metadata = @B_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 16480][4, 4, 32, 32][0, 128, 512, 1]) {id = 3 : i64, metadata = @A_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 96][4, 4, 128, 32][128, 65536, 512, 1]) {id = 4 : i64, metadata = @B_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 32864][4, 4, 32, 32][0, 128, 512, 1]) {id = 5 : i64, metadata = @A_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 96][4, 4, 128, 32][128, 65536, 512, 1]) {id = 6 : i64, metadata = @B_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 49248][4, 4, 32, 32][0, 128, 512, 1]) {id = 7 : i64, metadata = @A_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 96][4, 4, 128, 32][128, 65536, 512, 1]) {id = 8 : i64, metadata = @B_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 65632][4, 4, 32, 32][0, 128, 512, 1]) {id = 9 : i64, metadata = @A_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 96][4, 4, 128, 32][128, 65536, 512, 1]) {id = 10 : i64, metadata = @B_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_wait {symbol = @C_L2L3_0_shim_alloc}
      aiex.npu.dma_wait {symbol = @C_L2L3_1_shim_alloc}
      aiex.npu.dma_wait {symbol = @C_L2L3_2_shim_alloc}
      aiex.npu.dma_wait {symbol = @C_L2L3_3_shim_alloc}
      aiex.npu.dma_memcpy_nd(%arg2[0, 0, 0, 81920][5, 4, 32, 32][16384, 128, 512, 1]) {id = 0 : i64, metadata = @C_L2L3_0_shim_alloc} : memref<262144xi32>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 81920][4, 4, 32, 32][0, 128, 512, 1]) {id = 1 : i64, metadata = @A_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 0][4, 4, 128, 32][128, 65536, 512, 1]) {id = 2 : i64, metadata = @B_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 98304][4, 4, 32, 32][0, 128, 512, 1]) {id = 3 : i64, metadata = @A_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 0][4, 4, 128, 32][128, 65536, 512, 1]) {id = 4 : i64, metadata = @B_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 114688][4, 4, 32, 32][0, 128, 512, 1]) {id = 5 : i64, metadata = @A_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 0][4, 4, 128, 32][128, 65536, 512, 1]) {id = 6 : i64, metadata = @B_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 131072][4, 4, 32, 32][0, 128, 512, 1]) {id = 7 : i64, metadata = @A_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 0][4, 4, 128, 32][128, 65536, 512, 1]) {id = 8 : i64, metadata = @B_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 147456][4, 4, 32, 32][0, 128, 512, 1]) {id = 9 : i64, metadata = @A_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 0][4, 4, 128, 32][128, 65536, 512, 1]) {id = 10 : i64, metadata = @B_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg2[0, 0, 0, 81952][5, 4, 32, 32][16384, 128, 512, 1]) {id = 0 : i64, metadata = @C_L2L3_1_shim_alloc} : memref<262144xi32>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 81952][4, 4, 32, 32][0, 128, 512, 1]) {id = 1 : i64, metadata = @A_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 32][4, 4, 128, 32][128, 65536, 512, 1]) {id = 2 : i64, metadata = @B_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 98336][4, 4, 32, 32][0, 128, 512, 1]) {id = 3 : i64, metadata = @A_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 32][4, 4, 128, 32][128, 65536, 512, 1]) {id = 4 : i64, metadata = @B_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 114720][4, 4, 32, 32][0, 128, 512, 1]) {id = 5 : i64, metadata = @A_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 32][4, 4, 128, 32][128, 65536, 512, 1]) {id = 6 : i64, metadata = @B_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 131104][4, 4, 32, 32][0, 128, 512, 1]) {id = 7 : i64, metadata = @A_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 32][4, 4, 128, 32][128, 65536, 512, 1]) {id = 8 : i64, metadata = @B_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 147488][4, 4, 32, 32][0, 128, 512, 1]) {id = 9 : i64, metadata = @A_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 32][4, 4, 128, 32][128, 65536, 512, 1]) {id = 10 : i64, metadata = @B_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg2[0, 0, 0, 81984][5, 4, 32, 32][16384, 128, 512, 1]) {id = 0 : i64, metadata = @C_L2L3_2_shim_alloc} : memref<262144xi32>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 81984][4, 4, 32, 32][0, 128, 512, 1]) {id = 1 : i64, metadata = @A_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 64][4, 4, 128, 32][128, 65536, 512, 1]) {id = 2 : i64, metadata = @B_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 98368][4, 4, 32, 32][0, 128, 512, 1]) {id = 3 : i64, metadata = @A_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 64][4, 4, 128, 32][128, 65536, 512, 1]) {id = 4 : i64, metadata = @B_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 114752][4, 4, 32, 32][0, 128, 512, 1]) {id = 5 : i64, metadata = @A_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 64][4, 4, 128, 32][128, 65536, 512, 1]) {id = 6 : i64, metadata = @B_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 131136][4, 4, 32, 32][0, 128, 512, 1]) {id = 7 : i64, metadata = @A_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 64][4, 4, 128, 32][128, 65536, 512, 1]) {id = 8 : i64, metadata = @B_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 147520][4, 4, 32, 32][0, 128, 512, 1]) {id = 9 : i64, metadata = @A_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 64][4, 4, 128, 32][128, 65536, 512, 1]) {id = 10 : i64, metadata = @B_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg2[0, 0, 0, 82016][5, 4, 32, 32][16384, 128, 512, 1]) {id = 0 : i64, metadata = @C_L2L3_3_shim_alloc} : memref<262144xi32>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 82016][4, 4, 32, 32][0, 128, 512, 1]) {id = 1 : i64, metadata = @A_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 96][4, 4, 128, 32][128, 65536, 512, 1]) {id = 2 : i64, metadata = @B_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 98400][4, 4, 32, 32][0, 128, 512, 1]) {id = 3 : i64, metadata = @A_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 96][4, 4, 128, 32][128, 65536, 512, 1]) {id = 4 : i64, metadata = @B_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 114784][4, 4, 32, 32][0, 128, 512, 1]) {id = 5 : i64, metadata = @A_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 96][4, 4, 128, 32][128, 65536, 512, 1]) {id = 6 : i64, metadata = @B_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 131168][4, 4, 32, 32][0, 128, 512, 1]) {id = 7 : i64, metadata = @A_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 96][4, 4, 128, 32][128, 65536, 512, 1]) {id = 8 : i64, metadata = @B_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 147552][4, 4, 32, 32][0, 128, 512, 1]) {id = 9 : i64, metadata = @A_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 96][4, 4, 128, 32][128, 65536, 512, 1]) {id = 10 : i64, metadata = @B_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_wait {symbol = @C_L2L3_0_shim_alloc}
      aiex.npu.dma_wait {symbol = @C_L2L3_1_shim_alloc}
      aiex.npu.dma_wait {symbol = @C_L2L3_2_shim_alloc}
      aiex.npu.dma_wait {symbol = @C_L2L3_3_shim_alloc}
      aiex.npu.dma_memcpy_nd(%arg2[0, 0, 0, 163840][5, 4, 32, 32][16384, 128, 512, 1]) {id = 0 : i64, metadata = @C_L2L3_0_shim_alloc} : memref<262144xi32>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 163840][4, 4, 32, 32][0, 128, 512, 1]) {id = 1 : i64, metadata = @A_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 0][4, 4, 128, 32][128, 65536, 512, 1]) {id = 2 : i64, metadata = @B_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 180224][4, 4, 32, 32][0, 128, 512, 1]) {id = 3 : i64, metadata = @A_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 0][4, 4, 128, 32][128, 65536, 512, 1]) {id = 4 : i64, metadata = @B_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 196608][4, 4, 32, 32][0, 128, 512, 1]) {id = 5 : i64, metadata = @A_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 0][4, 4, 128, 32][128, 65536, 512, 1]) {id = 6 : i64, metadata = @B_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 212992][4, 4, 32, 32][0, 128, 512, 1]) {id = 7 : i64, metadata = @A_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 0][4, 4, 128, 32][128, 65536, 512, 1]) {id = 8 : i64, metadata = @B_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 229376][4, 4, 32, 32][0, 128, 512, 1]) {id = 9 : i64, metadata = @A_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 0][4, 4, 128, 32][128, 65536, 512, 1]) {id = 10 : i64, metadata = @B_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg2[0, 0, 0, 163872][5, 4, 32, 32][16384, 128, 512, 1]) {id = 0 : i64, metadata = @C_L2L3_1_shim_alloc} : memref<262144xi32>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 163872][4, 4, 32, 32][0, 128, 512, 1]) {id = 1 : i64, metadata = @A_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 32][4, 4, 128, 32][128, 65536, 512, 1]) {id = 2 : i64, metadata = @B_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 180256][4, 4, 32, 32][0, 128, 512, 1]) {id = 3 : i64, metadata = @A_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 32][4, 4, 128, 32][128, 65536, 512, 1]) {id = 4 : i64, metadata = @B_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 196640][4, 4, 32, 32][0, 128, 512, 1]) {id = 5 : i64, metadata = @A_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 32][4, 4, 128, 32][128, 65536, 512, 1]) {id = 6 : i64, metadata = @B_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 213024][4, 4, 32, 32][0, 128, 512, 1]) {id = 7 : i64, metadata = @A_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 32][4, 4, 128, 32][128, 65536, 512, 1]) {id = 8 : i64, metadata = @B_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 229408][4, 4, 32, 32][0, 128, 512, 1]) {id = 9 : i64, metadata = @A_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 32][4, 4, 128, 32][128, 65536, 512, 1]) {id = 10 : i64, metadata = @B_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg2[0, 0, 0, 163904][5, 4, 32, 32][16384, 128, 512, 1]) {id = 0 : i64, metadata = @C_L2L3_2_shim_alloc} : memref<262144xi32>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 163904][4, 4, 32, 32][0, 128, 512, 1]) {id = 1 : i64, metadata = @A_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 64][4, 4, 128, 32][128, 65536, 512, 1]) {id = 2 : i64, metadata = @B_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 180288][4, 4, 32, 32][0, 128, 512, 1]) {id = 3 : i64, metadata = @A_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 64][4, 4, 128, 32][128, 65536, 512, 1]) {id = 4 : i64, metadata = @B_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 196672][4, 4, 32, 32][0, 128, 512, 1]) {id = 5 : i64, metadata = @A_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 64][4, 4, 128, 32][128, 65536, 512, 1]) {id = 6 : i64, metadata = @B_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 213056][4, 4, 32, 32][0, 128, 512, 1]) {id = 7 : i64, metadata = @A_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 64][4, 4, 128, 32][128, 65536, 512, 1]) {id = 8 : i64, metadata = @B_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 229440][4, 4, 32, 32][0, 128, 512, 1]) {id = 9 : i64, metadata = @A_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 64][4, 4, 128, 32][128, 65536, 512, 1]) {id = 10 : i64, metadata = @B_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg2[0, 0, 0, 163936][5, 4, 32, 32][16384, 128, 512, 1]) {id = 0 : i64, metadata = @C_L2L3_3_shim_alloc} : memref<262144xi32>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 163936][4, 4, 32, 32][0, 128, 512, 1]) {id = 1 : i64, metadata = @A_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 96][4, 4, 128, 32][128, 65536, 512, 1]) {id = 2 : i64, metadata = @B_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 180320][4, 4, 32, 32][0, 128, 512, 1]) {id = 3 : i64, metadata = @A_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 96][4, 4, 128, 32][128, 65536, 512, 1]) {id = 4 : i64, metadata = @B_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 196704][4, 4, 32, 32][0, 128, 512, 1]) {id = 5 : i64, metadata = @A_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 96][4, 4, 128, 32][128, 65536, 512, 1]) {id = 6 : i64, metadata = @B_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 213088][4, 4, 32, 32][0, 128, 512, 1]) {id = 7 : i64, metadata = @A_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 96][4, 4, 128, 32][128, 65536, 512, 1]) {id = 8 : i64, metadata = @B_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 229472][4, 4, 32, 32][0, 128, 512, 1]) {id = 9 : i64, metadata = @A_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 96][4, 4, 128, 32][128, 65536, 512, 1]) {id = 10 : i64, metadata = @B_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_wait {symbol = @C_L2L3_0_shim_alloc}
      aiex.npu.dma_wait {symbol = @C_L2L3_1_shim_alloc}
      aiex.npu.dma_wait {symbol = @C_L2L3_2_shim_alloc}
      aiex.npu.dma_wait {symbol = @C_L2L3_3_shim_alloc}
      aiex.npu.dma_memcpy_nd(%arg2[0, 0, 0, 245760][1, 4, 32, 32][16384, 128, 512, 1]) {id = 0 : i64, metadata = @C_L2L3_0_shim_alloc} : memref<262144xi32>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 245760][4, 4, 32, 32][0, 128, 512, 1]) {id = 1 : i64, metadata = @A_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 0][4, 4, 128, 32][128, 65536, 512, 1]) {id = 2 : i64, metadata = @B_L3L2_0_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg2[0, 0, 0, 245792][1, 4, 32, 32][16384, 128, 512, 1]) {id = 0 : i64, metadata = @C_L2L3_1_shim_alloc} : memref<262144xi32>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 245792][4, 4, 32, 32][0, 128, 512, 1]) {id = 1 : i64, metadata = @A_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 32][4, 4, 128, 32][128, 65536, 512, 1]) {id = 2 : i64, metadata = @B_L3L2_1_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg2[0, 0, 0, 245824][1, 4, 32, 32][16384, 128, 512, 1]) {id = 0 : i64, metadata = @C_L2L3_2_shim_alloc} : memref<262144xi32>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 245824][4, 4, 32, 32][0, 128, 512, 1]) {id = 1 : i64, metadata = @A_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 64][4, 4, 128, 32][128, 65536, 512, 1]) {id = 2 : i64, metadata = @B_L3L2_2_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg2[0, 0, 0, 245856][1, 4, 32, 32][16384, 128, 512, 1]) {id = 0 : i64, metadata = @C_L2L3_3_shim_alloc} : memref<262144xi32>
      aiex.npu.dma_memcpy_nd(%arg0[0, 0, 0, 245856][4, 4, 32, 32][0, 128, 512, 1]) {id = 1 : i64, metadata = @A_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_memcpy_nd(%arg1[0, 0, 0, 96][4, 4, 128, 32][128, 65536, 512, 1]) {id = 2 : i64, metadata = @B_L3L2_3_shim_alloc} : memref<262144xi16>
      aiex.npu.dma_wait {symbol = @C_L2L3_0_shim_alloc}
      aiex.npu.dma_wait {symbol = @C_L2L3_1_shim_alloc}
      aiex.npu.dma_wait {symbol = @C_L2L3_2_shim_alloc}
      aiex.npu.dma_wait {symbol = @C_L2L3_3_shim_alloc}
    }
    %memtile_dma_0_1 = aie.memtile_dma(%mem_tile_0_1) {
      %0 = aie.dma_start(MM2S, 0, ^bb1, ^bb2)
    ^bb1:  // 2 preds: ^bb0, ^bb1
      aie.use_lock(%A_L3L2_0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L3L2_0_cons_buff_0 : memref<1024xi16>, 0, 1024, [<size = 32, stride = 32>, <size = 32, stride = 1>, <size = 1, stride = 32>, <size = 1, stride = 1>]) {bd_id = 0 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%A_L3L2_0_cons_prod_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb2:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 0, ^bb3, ^bb4)
    ^bb3:  // 2 preds: ^bb2, ^bb3
      aie.use_lock(%A_L3L2_0_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L3L2_0_cons_buff_0 : memref<1024xi16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%A_L3L2_0_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb3
    ^bb4:  // pred: ^bb2
      %2 = aie.dma_start(S2MM, 1, ^bb5, ^bb9)
    ^bb5:  // 2 preds: ^bb4, ^bb8
      aie.use_lock(%B_L3L2_0_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_0_cons_buff_0 : memref<4096xi16>, 0, 1024) {bd_id = 24 : i32, next_bd_id = 25 : i32}
      aie.use_lock(%B_L3L2_0_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb6
    ^bb6:  // pred: ^bb5
      aie.use_lock(%B_L3L2_0_cons_prod_lock_1, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_0_cons_buff_0 : memref<4096xi16>, 1024, 1024) {bd_id = 25 : i32, next_bd_id = 26 : i32}
      aie.use_lock(%B_L3L2_0_cons_cons_lock_1, Release, 1)
      aie.next_bd ^bb7
    ^bb7:  // pred: ^bb6
      aie.use_lock(%B_L3L2_0_cons_prod_lock_2, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_0_cons_buff_0 : memref<4096xi16>, 2048, 1024) {bd_id = 26 : i32, next_bd_id = 27 : i32}
      aie.use_lock(%B_L3L2_0_cons_cons_lock_2, Release, 1)
      aie.next_bd ^bb8
    ^bb8:  // pred: ^bb7
      aie.use_lock(%B_L3L2_0_cons_prod_lock_3, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_0_cons_buff_0 : memref<4096xi16>, 3072, 1024) {bd_id = 27 : i32, next_bd_id = 24 : i32}
      aie.use_lock(%B_L3L2_0_cons_cons_lock_3, Release, 1)
      aie.next_bd ^bb5
    ^bb9:  // pred: ^bb4
      %3 = aie.dma_start(MM2S, 1, ^bb10, ^bb11)
    ^bb10:  // 2 preds: ^bb9, ^bb10
      aie.use_lock(%B_L3L2_0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_0_cons_buff_0 : memref<4096xi16>, 0, 1024, [<size = 32, stride = 32>, <size = 32, stride = 1>, <size = 1, stride = 32>, <size = 1, stride = 1>]) {bd_id = 28 : i32, next_bd_id = 28 : i32}
      aie.use_lock(%B_L3L2_0_cons_prod_lock_0, Release, 1)
      aie.next_bd ^bb10
    ^bb11:  // pred: ^bb9
      %4 = aie.dma_start(MM2S, 2, ^bb12, ^bb13)
    ^bb12:  // 2 preds: ^bb11, ^bb12
      aie.use_lock(%B_L3L2_0_cons_cons_lock_1, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_0_cons_buff_0 : memref<4096xi16>, 1024, 1024, [<size = 32, stride = 32>, <size = 32, stride = 1>, <size = 1, stride = 32>, <size = 1, stride = 1>]) {bd_id = 2 : i32, next_bd_id = 2 : i32}
      aie.use_lock(%B_L3L2_0_cons_prod_lock_1, Release, 1)
      aie.next_bd ^bb12
    ^bb13:  // pred: ^bb11
      %5 = aie.dma_start(MM2S, 3, ^bb14, ^bb15)
    ^bb14:  // 2 preds: ^bb13, ^bb14
      aie.use_lock(%B_L3L2_0_cons_cons_lock_2, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_0_cons_buff_0 : memref<4096xi16>, 2048, 1024, [<size = 32, stride = 32>, <size = 32, stride = 1>, <size = 1, stride = 32>, <size = 1, stride = 1>]) {bd_id = 29 : i32, next_bd_id = 29 : i32}
      aie.use_lock(%B_L3L2_0_cons_prod_lock_2, Release, 1)
      aie.next_bd ^bb14
    ^bb15:  // pred: ^bb13
      %6 = aie.dma_start(MM2S, 4, ^bb16, ^bb17)
    ^bb16:  // 2 preds: ^bb15, ^bb16
      aie.use_lock(%B_L3L2_0_cons_cons_lock_3, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_0_cons_buff_0 : memref<4096xi16>, 3072, 1024, [<size = 32, stride = 32>, <size = 32, stride = 1>, <size = 1, stride = 32>, <size = 1, stride = 1>]) {bd_id = 3 : i32, next_bd_id = 3 : i32}
      aie.use_lock(%B_L3L2_0_cons_prod_lock_3, Release, 1)
      aie.next_bd ^bb16
    ^bb17:  // pred: ^bb15
      %7 = aie.dma_start(S2MM, 2, ^bb18, ^bb19)
    ^bb18:  // 2 preds: ^bb17, ^bb18
      aie.use_lock(%C_L1L2_0_0_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%C_L1L2_0_0_cons_buff_0 : memref<32x32xi32>, 0, 1024) {bd_id = 4 : i32, next_bd_id = 4 : i32}
      aie.use_lock(%C_L1L2_0_0_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb18
    ^bb19:  // pred: ^bb17
      %8 = aie.dma_start(MM2S, 5, ^bb20, ^bb21)
    ^bb20:  // 2 preds: ^bb19, ^bb20
      aie.use_lock(%C_L1L2_0_0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%C_L1L2_0_0_cons_buff_0 : memref<32x32xi32>, 0, 1024, [<size = 32, stride = 32>, <size = 1, stride = 1>, <size = 32, stride = 1>, <size = 1, stride = 1>]) {bd_id = 30 : i32, next_bd_id = 30 : i32}
      aie.use_lock(%C_L1L2_0_0_cons_prod_lock_0, Release, 1)
      aie.next_bd ^bb20
    ^bb21:  // pred: ^bb19
      aie.end
    }
    %mem_0_2 = aie.mem(%tile_0_2) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb2)
    ^bb1:  // 2 preds: ^bb0, ^bb1
      aie.use_lock(%A_L2L1_0_0_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L2L1_0_0_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%A_L2L1_0_0_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb2:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 1, ^bb3, ^bb4)
    ^bb3:  // 2 preds: ^bb2, ^bb3
      aie.use_lock(%B_L2L1_0_0_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L2L1_0_0_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%B_L2L1_0_0_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb3
    ^bb4:  // pred: ^bb2
      %2 = aie.dma_start(MM2S, 0, ^bb5, ^bb6)
    ^bb5:  // 2 preds: ^bb4, ^bb5
      aie.use_lock(%C_L1L2_0_0_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%C_L1L2_0_0_buff_0 : memref<32x32xi32>, 0, 1024) {bd_id = 2 : i32, next_bd_id = 2 : i32}
      aie.use_lock(%C_L1L2_0_0_prod_lock_0, Release, 1)
      aie.next_bd ^bb5
    ^bb6:  // pred: ^bb4
      aie.end
    }
    %mem_1_2 = aie.mem(%tile_1_2) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb2)
    ^bb1:  // 2 preds: ^bb0, ^bb1
      aie.use_lock(%A_L2L1_0_1_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L2L1_0_1_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%A_L2L1_0_1_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb2:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 1, ^bb3, ^bb4)
    ^bb3:  // 2 preds: ^bb2, ^bb3
      aie.use_lock(%B_L2L1_1_0_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L2L1_1_0_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%B_L2L1_1_0_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb3
    ^bb4:  // pred: ^bb2
      %2 = aie.dma_start(MM2S, 0, ^bb5, ^bb6)
    ^bb5:  // 2 preds: ^bb4, ^bb5
      aie.use_lock(%C_L1L2_1_0_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%C_L1L2_1_0_buff_0 : memref<32x32xi32>, 0, 1024) {bd_id = 2 : i32, next_bd_id = 2 : i32}
      aie.use_lock(%C_L1L2_1_0_prod_lock_0, Release, 1)
      aie.next_bd ^bb5
    ^bb6:  // pred: ^bb4
      aie.end
    }
    %mem_2_2 = aie.mem(%tile_2_2) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb2)
    ^bb1:  // 2 preds: ^bb0, ^bb1
      aie.use_lock(%A_L2L1_0_2_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L2L1_0_2_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%A_L2L1_0_2_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb2:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 1, ^bb3, ^bb4)
    ^bb3:  // 2 preds: ^bb2, ^bb3
      aie.use_lock(%B_L2L1_2_0_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L2L1_2_0_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%B_L2L1_2_0_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb3
    ^bb4:  // pred: ^bb2
      %2 = aie.dma_start(MM2S, 0, ^bb5, ^bb6)
    ^bb5:  // 2 preds: ^bb4, ^bb5
      aie.use_lock(%C_L1L2_2_0_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%C_L1L2_2_0_buff_0 : memref<32x32xi32>, 0, 1024) {bd_id = 2 : i32, next_bd_id = 2 : i32}
      aie.use_lock(%C_L1L2_2_0_prod_lock_0, Release, 1)
      aie.next_bd ^bb5
    ^bb6:  // pred: ^bb4
      aie.end
    }
    %mem_3_2 = aie.mem(%tile_3_2) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb2)
    ^bb1:  // 2 preds: ^bb0, ^bb1
      aie.use_lock(%A_L2L1_0_3_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L2L1_0_3_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%A_L2L1_0_3_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb2:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 1, ^bb3, ^bb4)
    ^bb3:  // 2 preds: ^bb2, ^bb3
      aie.use_lock(%B_L2L1_3_0_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L2L1_3_0_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%B_L2L1_3_0_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb3
    ^bb4:  // pred: ^bb2
      %2 = aie.dma_start(MM2S, 0, ^bb5, ^bb6)
    ^bb5:  // 2 preds: ^bb4, ^bb5
      aie.use_lock(%C_L1L2_3_0_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%C_L1L2_3_0_buff_0 : memref<32x32xi32>, 0, 1024) {bd_id = 2 : i32, next_bd_id = 2 : i32}
      aie.use_lock(%C_L1L2_3_0_prod_lock_0, Release, 1)
      aie.next_bd ^bb5
    ^bb6:  // pred: ^bb4
      aie.end
    }
    %memtile_dma_1_1 = aie.memtile_dma(%mem_tile_1_1) {
      %0 = aie.dma_start(MM2S, 0, ^bb1, ^bb2)
    ^bb1:  // 2 preds: ^bb0, ^bb1
      aie.use_lock(%A_L3L2_1_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L3L2_1_cons_buff_0 : memref<1024xi16>, 0, 1024, [<size = 32, stride = 32>, <size = 32, stride = 1>, <size = 1, stride = 32>, <size = 1, stride = 1>]) {bd_id = 0 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%A_L3L2_1_cons_prod_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb2:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 0, ^bb3, ^bb4)
    ^bb3:  // 2 preds: ^bb2, ^bb3
      aie.use_lock(%A_L3L2_1_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L3L2_1_cons_buff_0 : memref<1024xi16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%A_L3L2_1_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb3
    ^bb4:  // pred: ^bb2
      %2 = aie.dma_start(S2MM, 1, ^bb5, ^bb9)
    ^bb5:  // 2 preds: ^bb4, ^bb8
      aie.use_lock(%B_L3L2_1_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_1_cons_buff_0 : memref<4096xi16>, 0, 1024) {bd_id = 24 : i32, next_bd_id = 25 : i32}
      aie.use_lock(%B_L3L2_1_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb6
    ^bb6:  // pred: ^bb5
      aie.use_lock(%B_L3L2_1_cons_prod_lock_1, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_1_cons_buff_0 : memref<4096xi16>, 1024, 1024) {bd_id = 25 : i32, next_bd_id = 26 : i32}
      aie.use_lock(%B_L3L2_1_cons_cons_lock_1, Release, 1)
      aie.next_bd ^bb7
    ^bb7:  // pred: ^bb6
      aie.use_lock(%B_L3L2_1_cons_prod_lock_2, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_1_cons_buff_0 : memref<4096xi16>, 2048, 1024) {bd_id = 26 : i32, next_bd_id = 27 : i32}
      aie.use_lock(%B_L3L2_1_cons_cons_lock_2, Release, 1)
      aie.next_bd ^bb8
    ^bb8:  // pred: ^bb7
      aie.use_lock(%B_L3L2_1_cons_prod_lock_3, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_1_cons_buff_0 : memref<4096xi16>, 3072, 1024) {bd_id = 27 : i32, next_bd_id = 24 : i32}
      aie.use_lock(%B_L3L2_1_cons_cons_lock_3, Release, 1)
      aie.next_bd ^bb5
    ^bb9:  // pred: ^bb4
      %3 = aie.dma_start(MM2S, 1, ^bb10, ^bb11)
    ^bb10:  // 2 preds: ^bb9, ^bb10
      aie.use_lock(%B_L3L2_1_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_1_cons_buff_0 : memref<4096xi16>, 0, 1024, [<size = 32, stride = 32>, <size = 32, stride = 1>, <size = 1, stride = 32>, <size = 1, stride = 1>]) {bd_id = 28 : i32, next_bd_id = 28 : i32}
      aie.use_lock(%B_L3L2_1_cons_prod_lock_0, Release, 1)
      aie.next_bd ^bb10
    ^bb11:  // pred: ^bb9
      %4 = aie.dma_start(MM2S, 2, ^bb12, ^bb13)
    ^bb12:  // 2 preds: ^bb11, ^bb12
      aie.use_lock(%B_L3L2_1_cons_cons_lock_1, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_1_cons_buff_0 : memref<4096xi16>, 1024, 1024, [<size = 32, stride = 32>, <size = 32, stride = 1>, <size = 1, stride = 32>, <size = 1, stride = 1>]) {bd_id = 2 : i32, next_bd_id = 2 : i32}
      aie.use_lock(%B_L3L2_1_cons_prod_lock_1, Release, 1)
      aie.next_bd ^bb12
    ^bb13:  // pred: ^bb11
      %5 = aie.dma_start(MM2S, 3, ^bb14, ^bb15)
    ^bb14:  // 2 preds: ^bb13, ^bb14
      aie.use_lock(%B_L3L2_1_cons_cons_lock_2, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_1_cons_buff_0 : memref<4096xi16>, 2048, 1024, [<size = 32, stride = 32>, <size = 32, stride = 1>, <size = 1, stride = 32>, <size = 1, stride = 1>]) {bd_id = 29 : i32, next_bd_id = 29 : i32}
      aie.use_lock(%B_L3L2_1_cons_prod_lock_2, Release, 1)
      aie.next_bd ^bb14
    ^bb15:  // pred: ^bb13
      %6 = aie.dma_start(MM2S, 4, ^bb16, ^bb17)
    ^bb16:  // 2 preds: ^bb15, ^bb16
      aie.use_lock(%B_L3L2_1_cons_cons_lock_3, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_1_cons_buff_0 : memref<4096xi16>, 3072, 1024, [<size = 32, stride = 32>, <size = 32, stride = 1>, <size = 1, stride = 32>, <size = 1, stride = 1>]) {bd_id = 3 : i32, next_bd_id = 3 : i32}
      aie.use_lock(%B_L3L2_1_cons_prod_lock_3, Release, 1)
      aie.next_bd ^bb16
    ^bb17:  // pred: ^bb15
      %7 = aie.dma_start(S2MM, 2, ^bb18, ^bb19)
    ^bb18:  // 2 preds: ^bb17, ^bb18
      aie.use_lock(%C_L1L2_1_0_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%C_L1L2_1_0_cons_buff_0 : memref<32x32xi32>, 0, 1024) {bd_id = 4 : i32, next_bd_id = 4 : i32}
      aie.use_lock(%C_L1L2_1_0_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb18
    ^bb19:  // pred: ^bb17
      %8 = aie.dma_start(MM2S, 5, ^bb20, ^bb21)
    ^bb20:  // 2 preds: ^bb19, ^bb20
      aie.use_lock(%C_L1L2_1_0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%C_L1L2_1_0_cons_buff_0 : memref<32x32xi32>, 0, 1024, [<size = 32, stride = 32>, <size = 1, stride = 1>, <size = 32, stride = 1>, <size = 1, stride = 1>]) {bd_id = 30 : i32, next_bd_id = 30 : i32}
      aie.use_lock(%C_L1L2_1_0_cons_prod_lock_0, Release, 1)
      aie.next_bd ^bb20
    ^bb21:  // pred: ^bb19
      aie.end
    }
    %mem_0_3 = aie.mem(%tile_0_3) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb2)
    ^bb1:  // 2 preds: ^bb0, ^bb1
      aie.use_lock(%A_L2L1_1_0_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L2L1_1_0_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%A_L2L1_1_0_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb2:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 1, ^bb3, ^bb4)
    ^bb3:  // 2 preds: ^bb2, ^bb3
      aie.use_lock(%B_L2L1_0_1_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L2L1_0_1_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%B_L2L1_0_1_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb3
    ^bb4:  // pred: ^bb2
      aie.end
    }
    %mem_1_3 = aie.mem(%tile_1_3) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb2)
    ^bb1:  // 2 preds: ^bb0, ^bb1
      aie.use_lock(%A_L2L1_1_1_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L2L1_1_1_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%A_L2L1_1_1_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb2:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 1, ^bb3, ^bb4)
    ^bb3:  // 2 preds: ^bb2, ^bb3
      aie.use_lock(%B_L2L1_1_1_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L2L1_1_1_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%B_L2L1_1_1_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb3
    ^bb4:  // pred: ^bb2
      aie.end
    }
    %mem_2_3 = aie.mem(%tile_2_3) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb2)
    ^bb1:  // 2 preds: ^bb0, ^bb1
      aie.use_lock(%A_L2L1_1_2_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L2L1_1_2_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%A_L2L1_1_2_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb2:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 1, ^bb3, ^bb4)
    ^bb3:  // 2 preds: ^bb2, ^bb3
      aie.use_lock(%B_L2L1_2_1_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L2L1_2_1_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%B_L2L1_2_1_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb3
    ^bb4:  // pred: ^bb2
      aie.end
    }
    %mem_3_3 = aie.mem(%tile_3_3) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb2)
    ^bb1:  // 2 preds: ^bb0, ^bb1
      aie.use_lock(%A_L2L1_1_3_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L2L1_1_3_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%A_L2L1_1_3_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb2:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 1, ^bb3, ^bb4)
    ^bb3:  // 2 preds: ^bb2, ^bb3
      aie.use_lock(%B_L2L1_3_1_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L2L1_3_1_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%B_L2L1_3_1_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb3
    ^bb4:  // pred: ^bb2
      aie.end
    }
    %memtile_dma_2_1 = aie.memtile_dma(%mem_tile_2_1) {
      %0 = aie.dma_start(MM2S, 0, ^bb1, ^bb2)
    ^bb1:  // 2 preds: ^bb0, ^bb1
      aie.use_lock(%A_L3L2_2_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L3L2_2_cons_buff_0 : memref<1024xi16>, 0, 1024, [<size = 32, stride = 32>, <size = 32, stride = 1>, <size = 1, stride = 32>, <size = 1, stride = 1>]) {bd_id = 0 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%A_L3L2_2_cons_prod_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb2:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 0, ^bb3, ^bb4)
    ^bb3:  // 2 preds: ^bb2, ^bb3
      aie.use_lock(%A_L3L2_2_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L3L2_2_cons_buff_0 : memref<1024xi16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%A_L3L2_2_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb3
    ^bb4:  // pred: ^bb2
      %2 = aie.dma_start(S2MM, 1, ^bb5, ^bb9)
    ^bb5:  // 2 preds: ^bb4, ^bb8
      aie.use_lock(%B_L3L2_2_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_2_cons_buff_0 : memref<4096xi16>, 0, 1024) {bd_id = 24 : i32, next_bd_id = 25 : i32}
      aie.use_lock(%B_L3L2_2_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb6
    ^bb6:  // pred: ^bb5
      aie.use_lock(%B_L3L2_2_cons_prod_lock_1, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_2_cons_buff_0 : memref<4096xi16>, 1024, 1024) {bd_id = 25 : i32, next_bd_id = 26 : i32}
      aie.use_lock(%B_L3L2_2_cons_cons_lock_1, Release, 1)
      aie.next_bd ^bb7
    ^bb7:  // pred: ^bb6
      aie.use_lock(%B_L3L2_2_cons_prod_lock_2, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_2_cons_buff_0 : memref<4096xi16>, 2048, 1024) {bd_id = 26 : i32, next_bd_id = 27 : i32}
      aie.use_lock(%B_L3L2_2_cons_cons_lock_2, Release, 1)
      aie.next_bd ^bb8
    ^bb8:  // pred: ^bb7
      aie.use_lock(%B_L3L2_2_cons_prod_lock_3, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_2_cons_buff_0 : memref<4096xi16>, 3072, 1024) {bd_id = 27 : i32, next_bd_id = 24 : i32}
      aie.use_lock(%B_L3L2_2_cons_cons_lock_3, Release, 1)
      aie.next_bd ^bb5
    ^bb9:  // pred: ^bb4
      %3 = aie.dma_start(MM2S, 1, ^bb10, ^bb11)
    ^bb10:  // 2 preds: ^bb9, ^bb10
      aie.use_lock(%B_L3L2_2_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_2_cons_buff_0 : memref<4096xi16>, 0, 1024, [<size = 32, stride = 32>, <size = 32, stride = 1>, <size = 1, stride = 32>, <size = 1, stride = 1>]) {bd_id = 28 : i32, next_bd_id = 28 : i32}
      aie.use_lock(%B_L3L2_2_cons_prod_lock_0, Release, 1)
      aie.next_bd ^bb10
    ^bb11:  // pred: ^bb9
      %4 = aie.dma_start(MM2S, 2, ^bb12, ^bb13)
    ^bb12:  // 2 preds: ^bb11, ^bb12
      aie.use_lock(%B_L3L2_2_cons_cons_lock_1, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_2_cons_buff_0 : memref<4096xi16>, 1024, 1024, [<size = 32, stride = 32>, <size = 32, stride = 1>, <size = 1, stride = 32>, <size = 1, stride = 1>]) {bd_id = 2 : i32, next_bd_id = 2 : i32}
      aie.use_lock(%B_L3L2_2_cons_prod_lock_1, Release, 1)
      aie.next_bd ^bb12
    ^bb13:  // pred: ^bb11
      %5 = aie.dma_start(MM2S, 3, ^bb14, ^bb15)
    ^bb14:  // 2 preds: ^bb13, ^bb14
      aie.use_lock(%B_L3L2_2_cons_cons_lock_2, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_2_cons_buff_0 : memref<4096xi16>, 2048, 1024, [<size = 32, stride = 32>, <size = 32, stride = 1>, <size = 1, stride = 32>, <size = 1, stride = 1>]) {bd_id = 29 : i32, next_bd_id = 29 : i32}
      aie.use_lock(%B_L3L2_2_cons_prod_lock_2, Release, 1)
      aie.next_bd ^bb14
    ^bb15:  // pred: ^bb13
      %6 = aie.dma_start(MM2S, 4, ^bb16, ^bb17)
    ^bb16:  // 2 preds: ^bb15, ^bb16
      aie.use_lock(%B_L3L2_2_cons_cons_lock_3, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_2_cons_buff_0 : memref<4096xi16>, 3072, 1024, [<size = 32, stride = 32>, <size = 32, stride = 1>, <size = 1, stride = 32>, <size = 1, stride = 1>]) {bd_id = 3 : i32, next_bd_id = 3 : i32}
      aie.use_lock(%B_L3L2_2_cons_prod_lock_3, Release, 1)
      aie.next_bd ^bb16
    ^bb17:  // pred: ^bb15
      %7 = aie.dma_start(S2MM, 2, ^bb18, ^bb19)
    ^bb18:  // 2 preds: ^bb17, ^bb18
      aie.use_lock(%C_L1L2_2_0_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%C_L1L2_2_0_cons_buff_0 : memref<32x32xi32>, 0, 1024) {bd_id = 4 : i32, next_bd_id = 4 : i32}
      aie.use_lock(%C_L1L2_2_0_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb18
    ^bb19:  // pred: ^bb17
      %8 = aie.dma_start(MM2S, 5, ^bb20, ^bb21)
    ^bb20:  // 2 preds: ^bb19, ^bb20
      aie.use_lock(%C_L1L2_2_0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%C_L1L2_2_0_cons_buff_0 : memref<32x32xi32>, 0, 1024, [<size = 32, stride = 32>, <size = 1, stride = 1>, <size = 32, stride = 1>, <size = 1, stride = 1>]) {bd_id = 30 : i32, next_bd_id = 30 : i32}
      aie.use_lock(%C_L1L2_2_0_cons_prod_lock_0, Release, 1)
      aie.next_bd ^bb20
    ^bb21:  // pred: ^bb19
      aie.end
    }
    %mem_0_4 = aie.mem(%tile_0_4) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb2)
    ^bb1:  // 2 preds: ^bb0, ^bb1
      aie.use_lock(%A_L2L1_2_0_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L2L1_2_0_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%A_L2L1_2_0_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb2:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 1, ^bb3, ^bb4)
    ^bb3:  // 2 preds: ^bb2, ^bb3
      aie.use_lock(%B_L2L1_0_2_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L2L1_0_2_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%B_L2L1_0_2_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb3
    ^bb4:  // pred: ^bb2
      aie.end
    }
    %mem_1_4 = aie.mem(%tile_1_4) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb2)
    ^bb1:  // 2 preds: ^bb0, ^bb1
      aie.use_lock(%A_L2L1_2_1_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L2L1_2_1_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%A_L2L1_2_1_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb2:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 1, ^bb3, ^bb4)
    ^bb3:  // 2 preds: ^bb2, ^bb3
      aie.use_lock(%B_L2L1_1_2_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L2L1_1_2_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%B_L2L1_1_2_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb3
    ^bb4:  // pred: ^bb2
      aie.end
    }
    %mem_2_4 = aie.mem(%tile_2_4) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb2)
    ^bb1:  // 2 preds: ^bb0, ^bb1
      aie.use_lock(%A_L2L1_2_2_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L2L1_2_2_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%A_L2L1_2_2_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb2:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 1, ^bb3, ^bb4)
    ^bb3:  // 2 preds: ^bb2, ^bb3
      aie.use_lock(%B_L2L1_2_2_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L2L1_2_2_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%B_L2L1_2_2_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb3
    ^bb4:  // pred: ^bb2
      aie.end
    }
    %mem_3_4 = aie.mem(%tile_3_4) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb2)
    ^bb1:  // 2 preds: ^bb0, ^bb1
      aie.use_lock(%A_L2L1_2_3_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L2L1_2_3_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%A_L2L1_2_3_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb2:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 1, ^bb3, ^bb4)
    ^bb3:  // 2 preds: ^bb2, ^bb3
      aie.use_lock(%B_L2L1_3_2_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L2L1_3_2_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%B_L2L1_3_2_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb3
    ^bb4:  // pred: ^bb2
      aie.end
    }
    %memtile_dma_3_1 = aie.memtile_dma(%mem_tile_3_1) {
      %0 = aie.dma_start(MM2S, 0, ^bb1, ^bb2)
    ^bb1:  // 2 preds: ^bb0, ^bb1
      aie.use_lock(%A_L3L2_3_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L3L2_3_cons_buff_0 : memref<1024xi16>, 0, 1024, [<size = 32, stride = 32>, <size = 32, stride = 1>, <size = 1, stride = 32>, <size = 1, stride = 1>]) {bd_id = 0 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%A_L3L2_3_cons_prod_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb2:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 0, ^bb3, ^bb4)
    ^bb3:  // 2 preds: ^bb2, ^bb3
      aie.use_lock(%A_L3L2_3_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L3L2_3_cons_buff_0 : memref<1024xi16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%A_L3L2_3_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb3
    ^bb4:  // pred: ^bb2
      %2 = aie.dma_start(S2MM, 1, ^bb5, ^bb9)
    ^bb5:  // 2 preds: ^bb4, ^bb8
      aie.use_lock(%B_L3L2_3_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_3_cons_buff_0 : memref<4096xi16>, 0, 1024) {bd_id = 24 : i32, next_bd_id = 25 : i32}
      aie.use_lock(%B_L3L2_3_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb6
    ^bb6:  // pred: ^bb5
      aie.use_lock(%B_L3L2_3_cons_prod_lock_1, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_3_cons_buff_0 : memref<4096xi16>, 1024, 1024) {bd_id = 25 : i32, next_bd_id = 26 : i32}
      aie.use_lock(%B_L3L2_3_cons_cons_lock_1, Release, 1)
      aie.next_bd ^bb7
    ^bb7:  // pred: ^bb6
      aie.use_lock(%B_L3L2_3_cons_prod_lock_2, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_3_cons_buff_0 : memref<4096xi16>, 2048, 1024) {bd_id = 26 : i32, next_bd_id = 27 : i32}
      aie.use_lock(%B_L3L2_3_cons_cons_lock_2, Release, 1)
      aie.next_bd ^bb8
    ^bb8:  // pred: ^bb7
      aie.use_lock(%B_L3L2_3_cons_prod_lock_3, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_3_cons_buff_0 : memref<4096xi16>, 3072, 1024) {bd_id = 27 : i32, next_bd_id = 24 : i32}
      aie.use_lock(%B_L3L2_3_cons_cons_lock_3, Release, 1)
      aie.next_bd ^bb5
    ^bb9:  // pred: ^bb4
      %3 = aie.dma_start(MM2S, 1, ^bb10, ^bb11)
    ^bb10:  // 2 preds: ^bb9, ^bb10
      aie.use_lock(%B_L3L2_3_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_3_cons_buff_0 : memref<4096xi16>, 0, 1024, [<size = 32, stride = 32>, <size = 32, stride = 1>, <size = 1, stride = 32>, <size = 1, stride = 1>]) {bd_id = 28 : i32, next_bd_id = 28 : i32}
      aie.use_lock(%B_L3L2_3_cons_prod_lock_0, Release, 1)
      aie.next_bd ^bb10
    ^bb11:  // pred: ^bb9
      %4 = aie.dma_start(MM2S, 2, ^bb12, ^bb13)
    ^bb12:  // 2 preds: ^bb11, ^bb12
      aie.use_lock(%B_L3L2_3_cons_cons_lock_1, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_3_cons_buff_0 : memref<4096xi16>, 1024, 1024, [<size = 32, stride = 32>, <size = 32, stride = 1>, <size = 1, stride = 32>, <size = 1, stride = 1>]) {bd_id = 2 : i32, next_bd_id = 2 : i32}
      aie.use_lock(%B_L3L2_3_cons_prod_lock_1, Release, 1)
      aie.next_bd ^bb12
    ^bb13:  // pred: ^bb11
      %5 = aie.dma_start(MM2S, 3, ^bb14, ^bb15)
    ^bb14:  // 2 preds: ^bb13, ^bb14
      aie.use_lock(%B_L3L2_3_cons_cons_lock_2, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_3_cons_buff_0 : memref<4096xi16>, 2048, 1024, [<size = 32, stride = 32>, <size = 32, stride = 1>, <size = 1, stride = 32>, <size = 1, stride = 1>]) {bd_id = 29 : i32, next_bd_id = 29 : i32}
      aie.use_lock(%B_L3L2_3_cons_prod_lock_2, Release, 1)
      aie.next_bd ^bb14
    ^bb15:  // pred: ^bb13
      %6 = aie.dma_start(MM2S, 4, ^bb16, ^bb17)
    ^bb16:  // 2 preds: ^bb15, ^bb16
      aie.use_lock(%B_L3L2_3_cons_cons_lock_3, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L3L2_3_cons_buff_0 : memref<4096xi16>, 3072, 1024, [<size = 32, stride = 32>, <size = 32, stride = 1>, <size = 1, stride = 32>, <size = 1, stride = 1>]) {bd_id = 3 : i32, next_bd_id = 3 : i32}
      aie.use_lock(%B_L3L2_3_cons_prod_lock_3, Release, 1)
      aie.next_bd ^bb16
    ^bb17:  // pred: ^bb15
      %7 = aie.dma_start(S2MM, 2, ^bb18, ^bb19)
    ^bb18:  // 2 preds: ^bb17, ^bb18
      aie.use_lock(%C_L1L2_3_0_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%C_L1L2_3_0_cons_buff_0 : memref<32x32xi32>, 0, 1024) {bd_id = 4 : i32, next_bd_id = 4 : i32}
      aie.use_lock(%C_L1L2_3_0_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb18
    ^bb19:  // pred: ^bb17
      %8 = aie.dma_start(MM2S, 5, ^bb20, ^bb21)
    ^bb20:  // 2 preds: ^bb19, ^bb20
      aie.use_lock(%C_L1L2_3_0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%C_L1L2_3_0_cons_buff_0 : memref<32x32xi32>, 0, 1024, [<size = 32, stride = 32>, <size = 1, stride = 1>, <size = 32, stride = 1>, <size = 1, stride = 1>]) {bd_id = 30 : i32, next_bd_id = 30 : i32}
      aie.use_lock(%C_L1L2_3_0_cons_prod_lock_0, Release, 1)
      aie.next_bd ^bb20
    ^bb21:  // pred: ^bb19
      aie.end
    }
    %mem_0_5 = aie.mem(%tile_0_5) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb2)
    ^bb1:  // 2 preds: ^bb0, ^bb1
      aie.use_lock(%A_L2L1_3_0_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L2L1_3_0_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%A_L2L1_3_0_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb2:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 1, ^bb3, ^bb4)
    ^bb3:  // 2 preds: ^bb2, ^bb3
      aie.use_lock(%B_L2L1_0_3_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L2L1_0_3_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%B_L2L1_0_3_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb3
    ^bb4:  // pred: ^bb2
      aie.end
    }
    %mem_1_5 = aie.mem(%tile_1_5) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb2)
    ^bb1:  // 2 preds: ^bb0, ^bb1
      aie.use_lock(%A_L2L1_3_1_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L2L1_3_1_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%A_L2L1_3_1_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb2:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 1, ^bb3, ^bb4)
    ^bb3:  // 2 preds: ^bb2, ^bb3
      aie.use_lock(%B_L2L1_1_3_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L2L1_1_3_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%B_L2L1_1_3_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb3
    ^bb4:  // pred: ^bb2
      aie.end
    }
    %mem_2_5 = aie.mem(%tile_2_5) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb2)
    ^bb1:  // 2 preds: ^bb0, ^bb1
      aie.use_lock(%A_L2L1_3_2_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L2L1_3_2_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%A_L2L1_3_2_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb2:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 1, ^bb3, ^bb4)
    ^bb3:  // 2 preds: ^bb2, ^bb3
      aie.use_lock(%B_L2L1_2_3_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L2L1_2_3_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%B_L2L1_2_3_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb3
    ^bb4:  // pred: ^bb2
      aie.end
    }
    %mem_3_5 = aie.mem(%tile_3_5) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb2)
    ^bb1:  // 2 preds: ^bb0, ^bb1
      aie.use_lock(%A_L2L1_3_3_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%A_L2L1_3_3_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%A_L2L1_3_3_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb2:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 1, ^bb3, ^bb4)
    ^bb3:  // 2 preds: ^bb2, ^bb3
      aie.use_lock(%B_L2L1_3_3_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%B_L2L1_3_3_cons_buff_0 : memref<32x32xi16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%B_L2L1_3_3_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb3
    ^bb4:  // pred: ^bb2
      aie.end
    }
    aie.shim_dma_allocation @A_L3L2_0_shim_alloc(%shim_noc_tile_0_0, MM2S, 0)
    aie.shim_dma_allocation @A_L3L2_1_shim_alloc(%shim_noc_tile_1_0, MM2S, 0)
    aie.shim_dma_allocation @A_L3L2_2_shim_alloc(%shim_noc_tile_2_0, MM2S, 0)
    aie.shim_dma_allocation @A_L3L2_3_shim_alloc(%shim_noc_tile_3_0, MM2S, 0)
    aie.shim_dma_allocation @B_L3L2_0_shim_alloc(%shim_noc_tile_0_0, MM2S, 1)
    aie.shim_dma_allocation @B_L3L2_1_shim_alloc(%shim_noc_tile_1_0, MM2S, 1)
    aie.shim_dma_allocation @B_L3L2_2_shim_alloc(%shim_noc_tile_2_0, MM2S, 1)
    aie.shim_dma_allocation @B_L3L2_3_shim_alloc(%shim_noc_tile_3_0, MM2S, 1)
    aie.shim_dma_allocation @C_L2L3_0_shim_alloc(%shim_noc_tile_0_0, S2MM, 0)
    aie.shim_dma_allocation @C_L2L3_1_shim_alloc(%shim_noc_tile_1_0, S2MM, 0)
    aie.shim_dma_allocation @C_L2L3_2_shim_alloc(%shim_noc_tile_2_0, S2MM, 0)
    aie.shim_dma_allocation @C_L2L3_3_shim_alloc(%shim_noc_tile_3_0, S2MM, 0)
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
    %switchbox_0_1 = aie.switchbox(%mem_tile_0_1) {
      aie.connect<DMA : 0, North : 1>
      aie.connect<South : 3, DMA : 0>
      aie.connect<South : 5, DMA : 1>
      aie.connect<DMA : 1, North : 5>
      aie.connect<DMA : 2, North : 0>
      aie.connect<DMA : 3, North : 3>
      aie.connect<DMA : 4, North : 2>
      aie.connect<North : 1, DMA : 2>
      aie.connect<DMA : 5, South : 2>
    }
    %switchbox_0_2 = aie.switchbox(%tile_0_2) {
      aie.connect<South : 1, East : 2>
      aie.connect<South : 1, DMA : 0>
      aie.connect<East : 3, North : 5>
      aie.connect<South : 5, DMA : 1>
      aie.connect<South : 0, North : 4>
      aie.connect<South : 3, North : 2>
      aie.connect<South : 2, North : 1>
      aie.connect<DMA : 0, South : 1>
    }
    %switchbox_1_2 = aie.switchbox(%tile_1_2) {
      aie.connect<West : 2, East : 1>
      aie.connect<West : 2, DMA : 0>
      aie.connect<South : 1, East : 2>
      aie.connect<South : 1, North : 3>
      aie.connect<South : 1, West : 3>
      aie.connect<South : 5, DMA : 1>
      aie.connect<South : 0, North : 2>
      aie.connect<South : 3, North : 1>
      aie.connect<South : 2, North : 0>
      aie.connect<DMA : 0, South : 1>
    }
    %switchbox_2_2 = aie.switchbox(%tile_2_2) {
      aie.connect<West : 1, East : 2>
      aie.connect<West : 1, DMA : 0>
      aie.connect<West : 2, North : 3>
      aie.connect<South : 1, North : 5>
      aie.connect<South : 5, DMA : 1>
      aie.connect<South : 0, North : 2>
      aie.connect<South : 3, North : 1>
      aie.connect<South : 2, North : 0>
      aie.connect<DMA : 0, South : 1>
    }
    %switchbox_3_2 = aie.switchbox(%tile_3_2) {
      aie.connect<West : 2, DMA : 0>
      aie.connect<South : 1, North : 3>
      aie.connect<South : 5, DMA : 1>
      aie.connect<South : 0, North : 2>
      aie.connect<South : 3, North : 1>
      aie.connect<South : 2, North : 0>
      aie.connect<DMA : 0, South : 1>
    }
    %switchbox_0_3 = aie.switchbox(%tile_0_3) {
      aie.connect<South : 5, DMA : 0>
      aie.connect<East : 2, North : 1>
      aie.connect<South : 4, DMA : 1>
      aie.connect<South : 2, North : 0>
      aie.connect<South : 1, North : 3>
    }
    %switchbox_1_1 = aie.switchbox(%mem_tile_1_1) {
      aie.connect<DMA : 0, North : 1>
      aie.connect<South : 1, DMA : 0>
      aie.connect<South : 5, DMA : 1>
      aie.connect<DMA : 1, North : 5>
      aie.connect<DMA : 2, North : 0>
      aie.connect<DMA : 3, North : 3>
      aie.connect<DMA : 4, North : 2>
      aie.connect<North : 1, DMA : 2>
      aie.connect<DMA : 5, South : 2>
    }
    %switchbox_1_3 = aie.switchbox(%tile_1_3) {
      aie.connect<South : 3, DMA : 0>
      aie.connect<East : 3, West : 2>
      aie.connect<South : 2, DMA : 1>
      aie.connect<South : 1, North : 0>
      aie.connect<South : 0, North : 5>
    }
    %switchbox_2_3 = aie.switchbox(%tile_2_3) {
      aie.connect<South : 3, East : 3>
      aie.connect<South : 3, DMA : 0>
      aie.connect<South : 5, North : 5>
      aie.connect<South : 5, West : 3>
      aie.connect<South : 2, DMA : 1>
      aie.connect<South : 1, North : 2>
      aie.connect<South : 0, North : 1>
    }
    %switchbox_3_3 = aie.switchbox(%tile_3_3) {
      aie.connect<West : 3, DMA : 0>
      aie.connect<South : 3, North : 0>
      aie.connect<South : 2, DMA : 1>
      aie.connect<South : 1, North : 1>
      aie.connect<South : 0, North : 2>
    }
    %switchbox_0_4 = aie.switchbox(%tile_0_4) {
      aie.connect<South : 1, DMA : 0>
      aie.connect<East : 2, North : 0>
      aie.connect<South : 0, DMA : 1>
      aie.connect<South : 3, North : 4>
    }
    %switchbox_1_4 = aie.switchbox(%tile_1_4) {
      aie.connect<East : 0, DMA : 0>
      aie.connect<East : 3, West : 2>
      aie.connect<South : 0, DMA : 1>
      aie.connect<South : 5, North : 3>
    }
    %switchbox_2_1 = aie.switchbox(%mem_tile_2_1) {
      aie.connect<DMA : 0, North : 1>
      aie.connect<South : 1, DMA : 0>
      aie.connect<South : 5, DMA : 1>
      aie.connect<DMA : 1, North : 5>
      aie.connect<DMA : 2, North : 0>
      aie.connect<DMA : 3, North : 3>
      aie.connect<DMA : 4, North : 2>
      aie.connect<North : 1, DMA : 2>
      aie.connect<DMA : 5, South : 2>
    }
    %switchbox_2_4 = aie.switchbox(%tile_2_4) {
      aie.connect<South : 5, East : 0>
      aie.connect<South : 5, DMA : 0>
      aie.connect<South : 5, West : 0>
      aie.connect<East : 1, West : 3>
      aie.connect<South : 2, DMA : 1>
      aie.connect<South : 1, North : 1>
    }
    %switchbox_3_4 = aie.switchbox(%tile_3_4) {
      aie.connect<West : 0, DMA : 0>
      aie.connect<South : 0, North : 5>
      aie.connect<South : 0, West : 1>
      aie.connect<South : 1, DMA : 1>
      aie.connect<South : 2, North : 0>
    }
    %switchbox_0_5 = aie.switchbox(%tile_0_5) {
      aie.connect<South : 0, DMA : 0>
      aie.connect<South : 4, DMA : 1>
    }
    %switchbox_1_5 = aie.switchbox(%tile_1_5) {
      aie.connect<East : 3, DMA : 0>
      aie.connect<South : 3, DMA : 1>
    }
    %switchbox_2_5 = aie.switchbox(%tile_2_5) {
      aie.connect<East : 1, DMA : 0>
      aie.connect<East : 1, West : 3>
      aie.connect<South : 1, DMA : 1>
    }
    %switchbox_3_1 = aie.switchbox(%mem_tile_3_1) {
      aie.connect<DMA : 0, North : 1>
      aie.connect<South : 1, DMA : 0>
      aie.connect<South : 5, DMA : 1>
      aie.connect<DMA : 1, North : 5>
      aie.connect<DMA : 2, North : 0>
      aie.connect<DMA : 3, North : 3>
      aie.connect<DMA : 4, North : 2>
      aie.connect<North : 1, DMA : 2>
      aie.connect<DMA : 5, South : 2>
    }
    %switchbox_3_5 = aie.switchbox(%tile_3_5) {
      aie.connect<South : 5, DMA : 0>
      aie.connect<South : 5, West : 1>
      aie.connect<South : 0, DMA : 1>
    }
    %switchbox_0_0 = aie.switchbox(%shim_noc_tile_0_0) {
      aie.connect<South : 3, North : 3>
      aie.connect<South : 7, North : 5>
      aie.connect<North : 2, South : 2>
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
    }
    %switchbox_1_0 = aie.switchbox(%shim_noc_tile_1_0) {
      aie.connect<South : 3, North : 1>
      aie.connect<South : 7, North : 5>
      aie.connect<North : 2, South : 2>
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
    }
    %switchbox_2_0 = aie.switchbox(%shim_noc_tile_2_0) {
      aie.connect<South : 3, North : 1>
      aie.connect<South : 7, North : 5>
      aie.connect<North : 2, South : 2>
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
    }
    %switchbox_3_0 = aie.switchbox(%shim_noc_tile_3_0) {
      aie.connect<South : 3, North : 1>
      aie.connect<South : 7, North : 5>
      aie.connect<North : 2, South : 2>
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
    aie.wire(%switchbox_2_4 : East, %switchbox_3_4 : West)
    aie.wire(%tile_3_4 : Core, %switchbox_3_4 : Core)
    aie.wire(%tile_3_4 : DMA, %switchbox_3_4 : DMA)
    aie.wire(%switchbox_3_3 : North, %switchbox_3_4 : South)
    aie.wire(%switchbox_2_5 : East, %switchbox_3_5 : West)
    aie.wire(%tile_3_5 : Core, %switchbox_3_5 : Core)
    aie.wire(%tile_3_5 : DMA, %switchbox_3_5 : DMA)
    aie.wire(%switchbox_3_4 : North, %switchbox_3_5 : South)
  }
}
