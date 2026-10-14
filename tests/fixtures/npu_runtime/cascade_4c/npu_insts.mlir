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
      aie.end
    } {elf_file = "main_core_0_2.elf", link_with = "mm_32x32x32.o"}
    %core_1_2 = aie.core(%tile_1_2) {
      aie.end
    } {elf_file = "main_core_1_2.elf", link_with = "mm_32x32x32.o"}
    %core_2_2 = aie.core(%tile_2_2) {
      aie.end
    } {elf_file = "main_core_2_2.elf", link_with = "mm_32x32x32.o"}
    %core_3_2 = aie.core(%tile_3_2) {
      aie.end
    } {elf_file = "main_core_3_2.elf", link_with = "mm_32x32x32.o"}
    %core_0_3 = aie.core(%tile_0_3) {
      aie.end
    } {elf_file = "main_core_0_3.elf", link_with = "mm_32x32x32.o"}
    %core_1_3 = aie.core(%tile_1_3) {
      aie.end
    } {elf_file = "main_core_1_3.elf", link_with = "mm_32x32x32.o"}
    %core_2_3 = aie.core(%tile_2_3) {
      aie.end
    } {elf_file = "main_core_2_3.elf", link_with = "mm_32x32x32.o"}
    %core_3_3 = aie.core(%tile_3_3) {
      aie.end
    } {elf_file = "main_core_3_3.elf", link_with = "mm_32x32x32.o"}
    %core_0_4 = aie.core(%tile_0_4) {
      aie.end
    } {elf_file = "main_core_0_4.elf", link_with = "mm_32x32x32.o"}
    %core_1_4 = aie.core(%tile_1_4) {
      aie.end
    } {elf_file = "main_core_1_4.elf", link_with = "mm_32x32x32.o"}
    %core_2_4 = aie.core(%tile_2_4) {
      aie.end
    } {elf_file = "main_core_2_4.elf", link_with = "mm_32x32x32.o"}
    %core_3_4 = aie.core(%tile_3_4) {
      aie.end
    } {elf_file = "main_core_3_4.elf", link_with = "mm_32x32x32.o"}
    %core_0_5 = aie.core(%tile_0_5) {
      aie.end
    } {elf_file = "main_core_0_5.elf", link_with = "mm_32x32x32.o"}
    %core_1_5 = aie.core(%tile_1_5) {
      aie.end
    } {elf_file = "main_core_1_5.elf", link_with = "mm_32x32x32.o"}
    %core_2_5 = aie.core(%tile_2_5) {
      aie.end
    } {elf_file = "main_core_2_5.elf", link_with = "mm_32x32x32.o"}
    %core_3_5 = aie.core(%tile_3_5) {
      aie.end
    } {elf_file = "main_core_3_5.elf", link_with = "mm_32x32x32.o"}
    memref.global "private" constant @blockwrite_data_0 : memref<8xi32> = dense<[4096, 0, 0, 33554432, -1040186881, 33554559, 4210687, 33554432]>
    memref.global "private" constant @blockwrite_data_1 : memref<8xi32> = dense<[2048, 0, 0, 16777216, -1040187137, 33554495, 0, 33554432]>
    memref.global "private" constant @blockwrite_data_2 : memref<8xi32> = dense<[8192, 0, 0, 16777216, -939523841, 33587199, 3145791, 33554432]>
    memref.global "private" constant @blockwrite_data_3 : memref<8xi32> = dense<[4096, 0, 0, 33554432, -1040186881, 33554559, 0, 33554432]>
    aie.runtime_sequence(%arg0: memref<262144xi16>, %arg1: memref<262144xi16>, %arg2: memref<262144xi32>) {
      %0 = memref.get_global @blockwrite_data_0 : memref<8xi32>
      aiex.npu.blockwrite(%0) {address = 118784 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118788 : ui32, arg_idx = 2 : i32, arg_plus = 0 : i32}
      aiex.npu.maskwrite32 {address = 119296 : ui32, mask = 7936 : ui32, value = 3840 : ui32}
      aiex.npu.write32 {address = 119300 : ui32, value = 2147745792 : ui32}
      %1 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%1) {address = 118816 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118820 : ui32, arg_idx = 0 : i32, arg_plus = 0 : i32}
      aiex.npu.write32 {address = 119316 : ui32, value = 196609 : ui32}
      %2 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%2) {address = 118848 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118852 : ui32, arg_idx = 1 : i32, arg_plus = 0 : i32}
      aiex.npu.write32 {address = 119324 : ui32, value = 196610 : ui32}
      %3 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%3) {address = 118880 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118884 : ui32, arg_idx = 0 : i32, arg_plus = 32768 : i32}
      aiex.npu.write32 {address = 119316 : ui32, value = 196611 : ui32}
      %4 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%4) {address = 118912 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118916 : ui32, arg_idx = 1 : i32, arg_plus = 0 : i32}
      aiex.npu.write32 {address = 119324 : ui32, value = 196612 : ui32}
      %5 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%5) {address = 118944 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118948 : ui32, arg_idx = 0 : i32, arg_plus = 65536 : i32}
      aiex.npu.write32 {address = 119316 : ui32, value = 196613 : ui32}
      %6 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%6) {address = 118976 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118980 : ui32, arg_idx = 1 : i32, arg_plus = 0 : i32}
      aiex.npu.write32 {address = 119324 : ui32, value = 196614 : ui32}
      %7 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%7) {address = 119008 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 119012 : ui32, arg_idx = 0 : i32, arg_plus = 98304 : i32}
      aiex.npu.write32 {address = 119316 : ui32, value = 196615 : ui32}
      %8 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%8) {address = 119040 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 119044 : ui32, arg_idx = 1 : i32, arg_plus = 0 : i32}
      aiex.npu.write32 {address = 119324 : ui32, value = 196616 : ui32}
      %9 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%9) {address = 119072 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 119076 : ui32, arg_idx = 0 : i32, arg_plus = 131072 : i32}
      aiex.npu.write32 {address = 119316 : ui32, value = 196617 : ui32}
      %10 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%10) {address = 119104 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 119108 : ui32, arg_idx = 1 : i32, arg_plus = 0 : i32}
      aiex.npu.write32 {address = 119324 : ui32, value = 196618 : ui32}
      %11 = memref.get_global @blockwrite_data_0 : memref<8xi32>
      aiex.npu.blockwrite(%11) {address = 33673216 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673220 : ui32, arg_idx = 2 : i32, arg_plus = 128 : i32}
      aiex.npu.maskwrite32 {address = 33673728 : ui32, mask = 7936 : ui32, value = 3840 : ui32}
      aiex.npu.write32 {address = 33673732 : ui32, value = 2147745792 : ui32}
      %12 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%12) {address = 33673248 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673252 : ui32, arg_idx = 0 : i32, arg_plus = 64 : i32}
      aiex.npu.write32 {address = 33673748 : ui32, value = 196609 : ui32}
      %13 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%13) {address = 33673280 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673284 : ui32, arg_idx = 1 : i32, arg_plus = 64 : i32}
      aiex.npu.write32 {address = 33673756 : ui32, value = 196610 : ui32}
      %14 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%14) {address = 33673312 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673316 : ui32, arg_idx = 0 : i32, arg_plus = 32832 : i32}
      aiex.npu.write32 {address = 33673748 : ui32, value = 196611 : ui32}
      %15 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%15) {address = 33673344 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673348 : ui32, arg_idx = 1 : i32, arg_plus = 64 : i32}
      aiex.npu.write32 {address = 33673756 : ui32, value = 196612 : ui32}
      %16 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%16) {address = 33673376 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673380 : ui32, arg_idx = 0 : i32, arg_plus = 65600 : i32}
      aiex.npu.write32 {address = 33673748 : ui32, value = 196613 : ui32}
      %17 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%17) {address = 33673408 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673412 : ui32, arg_idx = 1 : i32, arg_plus = 64 : i32}
      aiex.npu.write32 {address = 33673756 : ui32, value = 196614 : ui32}
      %18 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%18) {address = 33673440 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673444 : ui32, arg_idx = 0 : i32, arg_plus = 98368 : i32}
      aiex.npu.write32 {address = 33673748 : ui32, value = 196615 : ui32}
      %19 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%19) {address = 33673472 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673476 : ui32, arg_idx = 1 : i32, arg_plus = 64 : i32}
      aiex.npu.write32 {address = 33673756 : ui32, value = 196616 : ui32}
      %20 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%20) {address = 33673504 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673508 : ui32, arg_idx = 0 : i32, arg_plus = 131136 : i32}
      aiex.npu.write32 {address = 33673748 : ui32, value = 196617 : ui32}
      %21 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%21) {address = 33673536 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673540 : ui32, arg_idx = 1 : i32, arg_plus = 64 : i32}
      aiex.npu.write32 {address = 33673756 : ui32, value = 196618 : ui32}
      %22 = memref.get_global @blockwrite_data_0 : memref<8xi32>
      aiex.npu.blockwrite(%22) {address = 67227648 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227652 : ui32, arg_idx = 2 : i32, arg_plus = 256 : i32}
      aiex.npu.maskwrite32 {address = 67228160 : ui32, mask = 7936 : ui32, value = 3840 : ui32}
      aiex.npu.write32 {address = 67228164 : ui32, value = 2147745792 : ui32}
      %23 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%23) {address = 67227680 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227684 : ui32, arg_idx = 0 : i32, arg_plus = 128 : i32}
      aiex.npu.write32 {address = 67228180 : ui32, value = 196609 : ui32}
      %24 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%24) {address = 67227712 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227716 : ui32, arg_idx = 1 : i32, arg_plus = 128 : i32}
      aiex.npu.write32 {address = 67228188 : ui32, value = 196610 : ui32}
      %25 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%25) {address = 67227744 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227748 : ui32, arg_idx = 0 : i32, arg_plus = 32896 : i32}
      aiex.npu.write32 {address = 67228180 : ui32, value = 196611 : ui32}
      %26 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%26) {address = 67227776 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227780 : ui32, arg_idx = 1 : i32, arg_plus = 128 : i32}
      aiex.npu.write32 {address = 67228188 : ui32, value = 196612 : ui32}
      %27 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%27) {address = 67227808 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227812 : ui32, arg_idx = 0 : i32, arg_plus = 65664 : i32}
      aiex.npu.write32 {address = 67228180 : ui32, value = 196613 : ui32}
      %28 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%28) {address = 67227840 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227844 : ui32, arg_idx = 1 : i32, arg_plus = 128 : i32}
      aiex.npu.write32 {address = 67228188 : ui32, value = 196614 : ui32}
      %29 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%29) {address = 67227872 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227876 : ui32, arg_idx = 0 : i32, arg_plus = 98432 : i32}
      aiex.npu.write32 {address = 67228180 : ui32, value = 196615 : ui32}
      %30 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%30) {address = 67227904 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227908 : ui32, arg_idx = 1 : i32, arg_plus = 128 : i32}
      aiex.npu.write32 {address = 67228188 : ui32, value = 196616 : ui32}
      %31 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%31) {address = 67227936 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227940 : ui32, arg_idx = 0 : i32, arg_plus = 131200 : i32}
      aiex.npu.write32 {address = 67228180 : ui32, value = 196617 : ui32}
      %32 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%32) {address = 67227968 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227972 : ui32, arg_idx = 1 : i32, arg_plus = 128 : i32}
      aiex.npu.write32 {address = 67228188 : ui32, value = 196618 : ui32}
      %33 = memref.get_global @blockwrite_data_0 : memref<8xi32>
      aiex.npu.blockwrite(%33) {address = 100782080 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782084 : ui32, arg_idx = 2 : i32, arg_plus = 384 : i32}
      aiex.npu.maskwrite32 {address = 100782592 : ui32, mask = 7936 : ui32, value = 3840 : ui32}
      aiex.npu.write32 {address = 100782596 : ui32, value = 2147745792 : ui32}
      %34 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%34) {address = 100782112 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782116 : ui32, arg_idx = 0 : i32, arg_plus = 192 : i32}
      aiex.npu.write32 {address = 100782612 : ui32, value = 196609 : ui32}
      %35 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%35) {address = 100782144 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782148 : ui32, arg_idx = 1 : i32, arg_plus = 192 : i32}
      aiex.npu.write32 {address = 100782620 : ui32, value = 196610 : ui32}
      %36 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%36) {address = 100782176 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782180 : ui32, arg_idx = 0 : i32, arg_plus = 32960 : i32}
      aiex.npu.write32 {address = 100782612 : ui32, value = 196611 : ui32}
      %37 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%37) {address = 100782208 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782212 : ui32, arg_idx = 1 : i32, arg_plus = 192 : i32}
      aiex.npu.write32 {address = 100782620 : ui32, value = 196612 : ui32}
      %38 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%38) {address = 100782240 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782244 : ui32, arg_idx = 0 : i32, arg_plus = 65728 : i32}
      aiex.npu.write32 {address = 100782612 : ui32, value = 196613 : ui32}
      %39 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%39) {address = 100782272 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782276 : ui32, arg_idx = 1 : i32, arg_plus = 192 : i32}
      aiex.npu.write32 {address = 100782620 : ui32, value = 196614 : ui32}
      %40 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%40) {address = 100782304 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782308 : ui32, arg_idx = 0 : i32, arg_plus = 98496 : i32}
      aiex.npu.write32 {address = 100782612 : ui32, value = 196615 : ui32}
      %41 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%41) {address = 100782336 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782340 : ui32, arg_idx = 1 : i32, arg_plus = 192 : i32}
      aiex.npu.write32 {address = 100782620 : ui32, value = 196616 : ui32}
      %42 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%42) {address = 100782368 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782372 : ui32, arg_idx = 0 : i32, arg_plus = 131264 : i32}
      aiex.npu.write32 {address = 100782612 : ui32, value = 196617 : ui32}
      %43 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%43) {address = 100782400 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782404 : ui32, arg_idx = 1 : i32, arg_plus = 192 : i32}
      aiex.npu.write32 {address = 100782620 : ui32, value = 196618 : ui32}
      aiex.npu.sync {channel = 0 : i32, column = 0 : i32, column_num = 1 : i32, direction = 0 : i32, row = 0 : i32, row_num = 1 : i32}
      aiex.npu.sync {channel = 0 : i32, column = 1 : i32, column_num = 1 : i32, direction = 0 : i32, row = 0 : i32, row_num = 1 : i32}
      aiex.npu.sync {channel = 0 : i32, column = 2 : i32, column_num = 1 : i32, direction = 0 : i32, row = 0 : i32, row_num = 1 : i32}
      aiex.npu.sync {channel = 0 : i32, column = 3 : i32, column_num = 1 : i32, direction = 0 : i32, row = 0 : i32, row_num = 1 : i32}
      %44 = memref.get_global @blockwrite_data_0 : memref<8xi32>
      aiex.npu.blockwrite(%44) {address = 118784 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118788 : ui32, arg_idx = 2 : i32, arg_plus = 327680 : i32}
      aiex.npu.maskwrite32 {address = 119296 : ui32, mask = 7936 : ui32, value = 3840 : ui32}
      aiex.npu.write32 {address = 119300 : ui32, value = 2147745792 : ui32}
      %45 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%45) {address = 118816 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118820 : ui32, arg_idx = 0 : i32, arg_plus = 163840 : i32}
      aiex.npu.write32 {address = 119316 : ui32, value = 196609 : ui32}
      %46 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%46) {address = 118848 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118852 : ui32, arg_idx = 1 : i32, arg_plus = 0 : i32}
      aiex.npu.write32 {address = 119324 : ui32, value = 196610 : ui32}
      %47 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%47) {address = 118880 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118884 : ui32, arg_idx = 0 : i32, arg_plus = 196608 : i32}
      aiex.npu.write32 {address = 119316 : ui32, value = 196611 : ui32}
      %48 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%48) {address = 118912 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118916 : ui32, arg_idx = 1 : i32, arg_plus = 0 : i32}
      aiex.npu.write32 {address = 119324 : ui32, value = 196612 : ui32}
      %49 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%49) {address = 118944 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118948 : ui32, arg_idx = 0 : i32, arg_plus = 229376 : i32}
      aiex.npu.write32 {address = 119316 : ui32, value = 196613 : ui32}
      %50 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%50) {address = 118976 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118980 : ui32, arg_idx = 1 : i32, arg_plus = 0 : i32}
      aiex.npu.write32 {address = 119324 : ui32, value = 196614 : ui32}
      %51 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%51) {address = 119008 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 119012 : ui32, arg_idx = 0 : i32, arg_plus = 262144 : i32}
      aiex.npu.write32 {address = 119316 : ui32, value = 196615 : ui32}
      %52 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%52) {address = 119040 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 119044 : ui32, arg_idx = 1 : i32, arg_plus = 0 : i32}
      aiex.npu.write32 {address = 119324 : ui32, value = 196616 : ui32}
      %53 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%53) {address = 119072 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 119076 : ui32, arg_idx = 0 : i32, arg_plus = 294912 : i32}
      aiex.npu.write32 {address = 119316 : ui32, value = 196617 : ui32}
      %54 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%54) {address = 119104 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 119108 : ui32, arg_idx = 1 : i32, arg_plus = 0 : i32}
      aiex.npu.write32 {address = 119324 : ui32, value = 196618 : ui32}
      %55 = memref.get_global @blockwrite_data_0 : memref<8xi32>
      aiex.npu.blockwrite(%55) {address = 33673216 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673220 : ui32, arg_idx = 2 : i32, arg_plus = 327808 : i32}
      aiex.npu.maskwrite32 {address = 33673728 : ui32, mask = 7936 : ui32, value = 3840 : ui32}
      aiex.npu.write32 {address = 33673732 : ui32, value = 2147745792 : ui32}
      %56 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%56) {address = 33673248 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673252 : ui32, arg_idx = 0 : i32, arg_plus = 163904 : i32}
      aiex.npu.write32 {address = 33673748 : ui32, value = 196609 : ui32}
      %57 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%57) {address = 33673280 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673284 : ui32, arg_idx = 1 : i32, arg_plus = 64 : i32}
      aiex.npu.write32 {address = 33673756 : ui32, value = 196610 : ui32}
      %58 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%58) {address = 33673312 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673316 : ui32, arg_idx = 0 : i32, arg_plus = 196672 : i32}
      aiex.npu.write32 {address = 33673748 : ui32, value = 196611 : ui32}
      %59 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%59) {address = 33673344 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673348 : ui32, arg_idx = 1 : i32, arg_plus = 64 : i32}
      aiex.npu.write32 {address = 33673756 : ui32, value = 196612 : ui32}
      %60 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%60) {address = 33673376 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673380 : ui32, arg_idx = 0 : i32, arg_plus = 229440 : i32}
      aiex.npu.write32 {address = 33673748 : ui32, value = 196613 : ui32}
      %61 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%61) {address = 33673408 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673412 : ui32, arg_idx = 1 : i32, arg_plus = 64 : i32}
      aiex.npu.write32 {address = 33673756 : ui32, value = 196614 : ui32}
      %62 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%62) {address = 33673440 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673444 : ui32, arg_idx = 0 : i32, arg_plus = 262208 : i32}
      aiex.npu.write32 {address = 33673748 : ui32, value = 196615 : ui32}
      %63 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%63) {address = 33673472 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673476 : ui32, arg_idx = 1 : i32, arg_plus = 64 : i32}
      aiex.npu.write32 {address = 33673756 : ui32, value = 196616 : ui32}
      %64 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%64) {address = 33673504 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673508 : ui32, arg_idx = 0 : i32, arg_plus = 294976 : i32}
      aiex.npu.write32 {address = 33673748 : ui32, value = 196617 : ui32}
      %65 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%65) {address = 33673536 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673540 : ui32, arg_idx = 1 : i32, arg_plus = 64 : i32}
      aiex.npu.write32 {address = 33673756 : ui32, value = 196618 : ui32}
      %66 = memref.get_global @blockwrite_data_0 : memref<8xi32>
      aiex.npu.blockwrite(%66) {address = 67227648 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227652 : ui32, arg_idx = 2 : i32, arg_plus = 327936 : i32}
      aiex.npu.maskwrite32 {address = 67228160 : ui32, mask = 7936 : ui32, value = 3840 : ui32}
      aiex.npu.write32 {address = 67228164 : ui32, value = 2147745792 : ui32}
      %67 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%67) {address = 67227680 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227684 : ui32, arg_idx = 0 : i32, arg_plus = 163968 : i32}
      aiex.npu.write32 {address = 67228180 : ui32, value = 196609 : ui32}
      %68 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%68) {address = 67227712 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227716 : ui32, arg_idx = 1 : i32, arg_plus = 128 : i32}
      aiex.npu.write32 {address = 67228188 : ui32, value = 196610 : ui32}
      %69 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%69) {address = 67227744 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227748 : ui32, arg_idx = 0 : i32, arg_plus = 196736 : i32}
      aiex.npu.write32 {address = 67228180 : ui32, value = 196611 : ui32}
      %70 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%70) {address = 67227776 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227780 : ui32, arg_idx = 1 : i32, arg_plus = 128 : i32}
      aiex.npu.write32 {address = 67228188 : ui32, value = 196612 : ui32}
      %71 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%71) {address = 67227808 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227812 : ui32, arg_idx = 0 : i32, arg_plus = 229504 : i32}
      aiex.npu.write32 {address = 67228180 : ui32, value = 196613 : ui32}
      %72 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%72) {address = 67227840 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227844 : ui32, arg_idx = 1 : i32, arg_plus = 128 : i32}
      aiex.npu.write32 {address = 67228188 : ui32, value = 196614 : ui32}
      %73 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%73) {address = 67227872 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227876 : ui32, arg_idx = 0 : i32, arg_plus = 262272 : i32}
      aiex.npu.write32 {address = 67228180 : ui32, value = 196615 : ui32}
      %74 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%74) {address = 67227904 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227908 : ui32, arg_idx = 1 : i32, arg_plus = 128 : i32}
      aiex.npu.write32 {address = 67228188 : ui32, value = 196616 : ui32}
      %75 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%75) {address = 67227936 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227940 : ui32, arg_idx = 0 : i32, arg_plus = 295040 : i32}
      aiex.npu.write32 {address = 67228180 : ui32, value = 196617 : ui32}
      %76 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%76) {address = 67227968 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227972 : ui32, arg_idx = 1 : i32, arg_plus = 128 : i32}
      aiex.npu.write32 {address = 67228188 : ui32, value = 196618 : ui32}
      %77 = memref.get_global @blockwrite_data_0 : memref<8xi32>
      aiex.npu.blockwrite(%77) {address = 100782080 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782084 : ui32, arg_idx = 2 : i32, arg_plus = 328064 : i32}
      aiex.npu.maskwrite32 {address = 100782592 : ui32, mask = 7936 : ui32, value = 3840 : ui32}
      aiex.npu.write32 {address = 100782596 : ui32, value = 2147745792 : ui32}
      %78 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%78) {address = 100782112 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782116 : ui32, arg_idx = 0 : i32, arg_plus = 164032 : i32}
      aiex.npu.write32 {address = 100782612 : ui32, value = 196609 : ui32}
      %79 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%79) {address = 100782144 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782148 : ui32, arg_idx = 1 : i32, arg_plus = 192 : i32}
      aiex.npu.write32 {address = 100782620 : ui32, value = 196610 : ui32}
      %80 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%80) {address = 100782176 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782180 : ui32, arg_idx = 0 : i32, arg_plus = 196800 : i32}
      aiex.npu.write32 {address = 100782612 : ui32, value = 196611 : ui32}
      %81 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%81) {address = 100782208 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782212 : ui32, arg_idx = 1 : i32, arg_plus = 192 : i32}
      aiex.npu.write32 {address = 100782620 : ui32, value = 196612 : ui32}
      %82 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%82) {address = 100782240 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782244 : ui32, arg_idx = 0 : i32, arg_plus = 229568 : i32}
      aiex.npu.write32 {address = 100782612 : ui32, value = 196613 : ui32}
      %83 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%83) {address = 100782272 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782276 : ui32, arg_idx = 1 : i32, arg_plus = 192 : i32}
      aiex.npu.write32 {address = 100782620 : ui32, value = 196614 : ui32}
      %84 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%84) {address = 100782304 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782308 : ui32, arg_idx = 0 : i32, arg_plus = 262336 : i32}
      aiex.npu.write32 {address = 100782612 : ui32, value = 196615 : ui32}
      %85 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%85) {address = 100782336 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782340 : ui32, arg_idx = 1 : i32, arg_plus = 192 : i32}
      aiex.npu.write32 {address = 100782620 : ui32, value = 196616 : ui32}
      %86 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%86) {address = 100782368 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782372 : ui32, arg_idx = 0 : i32, arg_plus = 295104 : i32}
      aiex.npu.write32 {address = 100782612 : ui32, value = 196617 : ui32}
      %87 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%87) {address = 100782400 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782404 : ui32, arg_idx = 1 : i32, arg_plus = 192 : i32}
      aiex.npu.write32 {address = 100782620 : ui32, value = 196618 : ui32}
      aiex.npu.sync {channel = 0 : i32, column = 0 : i32, column_num = 1 : i32, direction = 0 : i32, row = 0 : i32, row_num = 1 : i32}
      aiex.npu.sync {channel = 0 : i32, column = 1 : i32, column_num = 1 : i32, direction = 0 : i32, row = 0 : i32, row_num = 1 : i32}
      aiex.npu.sync {channel = 0 : i32, column = 2 : i32, column_num = 1 : i32, direction = 0 : i32, row = 0 : i32, row_num = 1 : i32}
      aiex.npu.sync {channel = 0 : i32, column = 3 : i32, column_num = 1 : i32, direction = 0 : i32, row = 0 : i32, row_num = 1 : i32}
      %88 = memref.get_global @blockwrite_data_0 : memref<8xi32>
      aiex.npu.blockwrite(%88) {address = 118784 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118788 : ui32, arg_idx = 2 : i32, arg_plus = 655360 : i32}
      aiex.npu.maskwrite32 {address = 119296 : ui32, mask = 7936 : ui32, value = 3840 : ui32}
      aiex.npu.write32 {address = 119300 : ui32, value = 2147745792 : ui32}
      %89 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%89) {address = 118816 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118820 : ui32, arg_idx = 0 : i32, arg_plus = 327680 : i32}
      aiex.npu.write32 {address = 119316 : ui32, value = 196609 : ui32}
      %90 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%90) {address = 118848 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118852 : ui32, arg_idx = 1 : i32, arg_plus = 0 : i32}
      aiex.npu.write32 {address = 119324 : ui32, value = 196610 : ui32}
      %91 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%91) {address = 118880 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118884 : ui32, arg_idx = 0 : i32, arg_plus = 360448 : i32}
      aiex.npu.write32 {address = 119316 : ui32, value = 196611 : ui32}
      %92 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%92) {address = 118912 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118916 : ui32, arg_idx = 1 : i32, arg_plus = 0 : i32}
      aiex.npu.write32 {address = 119324 : ui32, value = 196612 : ui32}
      %93 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%93) {address = 118944 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118948 : ui32, arg_idx = 0 : i32, arg_plus = 393216 : i32}
      aiex.npu.write32 {address = 119316 : ui32, value = 196613 : ui32}
      %94 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%94) {address = 118976 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118980 : ui32, arg_idx = 1 : i32, arg_plus = 0 : i32}
      aiex.npu.write32 {address = 119324 : ui32, value = 196614 : ui32}
      %95 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%95) {address = 119008 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 119012 : ui32, arg_idx = 0 : i32, arg_plus = 425984 : i32}
      aiex.npu.write32 {address = 119316 : ui32, value = 196615 : ui32}
      %96 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%96) {address = 119040 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 119044 : ui32, arg_idx = 1 : i32, arg_plus = 0 : i32}
      aiex.npu.write32 {address = 119324 : ui32, value = 196616 : ui32}
      %97 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%97) {address = 119072 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 119076 : ui32, arg_idx = 0 : i32, arg_plus = 458752 : i32}
      aiex.npu.write32 {address = 119316 : ui32, value = 196617 : ui32}
      %98 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%98) {address = 119104 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 119108 : ui32, arg_idx = 1 : i32, arg_plus = 0 : i32}
      aiex.npu.write32 {address = 119324 : ui32, value = 196618 : ui32}
      %99 = memref.get_global @blockwrite_data_0 : memref<8xi32>
      aiex.npu.blockwrite(%99) {address = 33673216 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673220 : ui32, arg_idx = 2 : i32, arg_plus = 655488 : i32}
      aiex.npu.maskwrite32 {address = 33673728 : ui32, mask = 7936 : ui32, value = 3840 : ui32}
      aiex.npu.write32 {address = 33673732 : ui32, value = 2147745792 : ui32}
      %100 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%100) {address = 33673248 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673252 : ui32, arg_idx = 0 : i32, arg_plus = 327744 : i32}
      aiex.npu.write32 {address = 33673748 : ui32, value = 196609 : ui32}
      %101 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%101) {address = 33673280 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673284 : ui32, arg_idx = 1 : i32, arg_plus = 64 : i32}
      aiex.npu.write32 {address = 33673756 : ui32, value = 196610 : ui32}
      %102 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%102) {address = 33673312 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673316 : ui32, arg_idx = 0 : i32, arg_plus = 360512 : i32}
      aiex.npu.write32 {address = 33673748 : ui32, value = 196611 : ui32}
      %103 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%103) {address = 33673344 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673348 : ui32, arg_idx = 1 : i32, arg_plus = 64 : i32}
      aiex.npu.write32 {address = 33673756 : ui32, value = 196612 : ui32}
      %104 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%104) {address = 33673376 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673380 : ui32, arg_idx = 0 : i32, arg_plus = 393280 : i32}
      aiex.npu.write32 {address = 33673748 : ui32, value = 196613 : ui32}
      %105 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%105) {address = 33673408 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673412 : ui32, arg_idx = 1 : i32, arg_plus = 64 : i32}
      aiex.npu.write32 {address = 33673756 : ui32, value = 196614 : ui32}
      %106 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%106) {address = 33673440 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673444 : ui32, arg_idx = 0 : i32, arg_plus = 426048 : i32}
      aiex.npu.write32 {address = 33673748 : ui32, value = 196615 : ui32}
      %107 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%107) {address = 33673472 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673476 : ui32, arg_idx = 1 : i32, arg_plus = 64 : i32}
      aiex.npu.write32 {address = 33673756 : ui32, value = 196616 : ui32}
      %108 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%108) {address = 33673504 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673508 : ui32, arg_idx = 0 : i32, arg_plus = 458816 : i32}
      aiex.npu.write32 {address = 33673748 : ui32, value = 196617 : ui32}
      %109 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%109) {address = 33673536 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673540 : ui32, arg_idx = 1 : i32, arg_plus = 64 : i32}
      aiex.npu.write32 {address = 33673756 : ui32, value = 196618 : ui32}
      %110 = memref.get_global @blockwrite_data_0 : memref<8xi32>
      aiex.npu.blockwrite(%110) {address = 67227648 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227652 : ui32, arg_idx = 2 : i32, arg_plus = 655616 : i32}
      aiex.npu.maskwrite32 {address = 67228160 : ui32, mask = 7936 : ui32, value = 3840 : ui32}
      aiex.npu.write32 {address = 67228164 : ui32, value = 2147745792 : ui32}
      %111 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%111) {address = 67227680 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227684 : ui32, arg_idx = 0 : i32, arg_plus = 327808 : i32}
      aiex.npu.write32 {address = 67228180 : ui32, value = 196609 : ui32}
      %112 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%112) {address = 67227712 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227716 : ui32, arg_idx = 1 : i32, arg_plus = 128 : i32}
      aiex.npu.write32 {address = 67228188 : ui32, value = 196610 : ui32}
      %113 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%113) {address = 67227744 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227748 : ui32, arg_idx = 0 : i32, arg_plus = 360576 : i32}
      aiex.npu.write32 {address = 67228180 : ui32, value = 196611 : ui32}
      %114 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%114) {address = 67227776 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227780 : ui32, arg_idx = 1 : i32, arg_plus = 128 : i32}
      aiex.npu.write32 {address = 67228188 : ui32, value = 196612 : ui32}
      %115 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%115) {address = 67227808 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227812 : ui32, arg_idx = 0 : i32, arg_plus = 393344 : i32}
      aiex.npu.write32 {address = 67228180 : ui32, value = 196613 : ui32}
      %116 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%116) {address = 67227840 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227844 : ui32, arg_idx = 1 : i32, arg_plus = 128 : i32}
      aiex.npu.write32 {address = 67228188 : ui32, value = 196614 : ui32}
      %117 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%117) {address = 67227872 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227876 : ui32, arg_idx = 0 : i32, arg_plus = 426112 : i32}
      aiex.npu.write32 {address = 67228180 : ui32, value = 196615 : ui32}
      %118 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%118) {address = 67227904 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227908 : ui32, arg_idx = 1 : i32, arg_plus = 128 : i32}
      aiex.npu.write32 {address = 67228188 : ui32, value = 196616 : ui32}
      %119 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%119) {address = 67227936 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227940 : ui32, arg_idx = 0 : i32, arg_plus = 458880 : i32}
      aiex.npu.write32 {address = 67228180 : ui32, value = 196617 : ui32}
      %120 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%120) {address = 67227968 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227972 : ui32, arg_idx = 1 : i32, arg_plus = 128 : i32}
      aiex.npu.write32 {address = 67228188 : ui32, value = 196618 : ui32}
      %121 = memref.get_global @blockwrite_data_0 : memref<8xi32>
      aiex.npu.blockwrite(%121) {address = 100782080 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782084 : ui32, arg_idx = 2 : i32, arg_plus = 655744 : i32}
      aiex.npu.maskwrite32 {address = 100782592 : ui32, mask = 7936 : ui32, value = 3840 : ui32}
      aiex.npu.write32 {address = 100782596 : ui32, value = 2147745792 : ui32}
      %122 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%122) {address = 100782112 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782116 : ui32, arg_idx = 0 : i32, arg_plus = 327872 : i32}
      aiex.npu.write32 {address = 100782612 : ui32, value = 196609 : ui32}
      %123 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%123) {address = 100782144 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782148 : ui32, arg_idx = 1 : i32, arg_plus = 192 : i32}
      aiex.npu.write32 {address = 100782620 : ui32, value = 196610 : ui32}
      %124 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%124) {address = 100782176 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782180 : ui32, arg_idx = 0 : i32, arg_plus = 360640 : i32}
      aiex.npu.write32 {address = 100782612 : ui32, value = 196611 : ui32}
      %125 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%125) {address = 100782208 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782212 : ui32, arg_idx = 1 : i32, arg_plus = 192 : i32}
      aiex.npu.write32 {address = 100782620 : ui32, value = 196612 : ui32}
      %126 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%126) {address = 100782240 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782244 : ui32, arg_idx = 0 : i32, arg_plus = 393408 : i32}
      aiex.npu.write32 {address = 100782612 : ui32, value = 196613 : ui32}
      %127 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%127) {address = 100782272 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782276 : ui32, arg_idx = 1 : i32, arg_plus = 192 : i32}
      aiex.npu.write32 {address = 100782620 : ui32, value = 196614 : ui32}
      %128 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%128) {address = 100782304 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782308 : ui32, arg_idx = 0 : i32, arg_plus = 426176 : i32}
      aiex.npu.write32 {address = 100782612 : ui32, value = 196615 : ui32}
      %129 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%129) {address = 100782336 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782340 : ui32, arg_idx = 1 : i32, arg_plus = 192 : i32}
      aiex.npu.write32 {address = 100782620 : ui32, value = 196616 : ui32}
      %130 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%130) {address = 100782368 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782372 : ui32, arg_idx = 0 : i32, arg_plus = 458944 : i32}
      aiex.npu.write32 {address = 100782612 : ui32, value = 196617 : ui32}
      %131 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%131) {address = 100782400 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782404 : ui32, arg_idx = 1 : i32, arg_plus = 192 : i32}
      aiex.npu.write32 {address = 100782620 : ui32, value = 196618 : ui32}
      aiex.npu.sync {channel = 0 : i32, column = 0 : i32, column_num = 1 : i32, direction = 0 : i32, row = 0 : i32, row_num = 1 : i32}
      aiex.npu.sync {channel = 0 : i32, column = 1 : i32, column_num = 1 : i32, direction = 0 : i32, row = 0 : i32, row_num = 1 : i32}
      aiex.npu.sync {channel = 0 : i32, column = 2 : i32, column_num = 1 : i32, direction = 0 : i32, row = 0 : i32, row_num = 1 : i32}
      aiex.npu.sync {channel = 0 : i32, column = 3 : i32, column_num = 1 : i32, direction = 0 : i32, row = 0 : i32, row_num = 1 : i32}
      %132 = memref.get_global @blockwrite_data_3 : memref<8xi32>
      aiex.npu.blockwrite(%132) {address = 118784 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118788 : ui32, arg_idx = 2 : i32, arg_plus = 983040 : i32}
      aiex.npu.maskwrite32 {address = 119296 : ui32, mask = 7936 : ui32, value = 3840 : ui32}
      aiex.npu.write32 {address = 119300 : ui32, value = 2147483648 : ui32}
      %133 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%133) {address = 118816 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118820 : ui32, arg_idx = 0 : i32, arg_plus = 491520 : i32}
      aiex.npu.write32 {address = 119316 : ui32, value = 196609 : ui32}
      %134 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%134) {address = 118848 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 118852 : ui32, arg_idx = 1 : i32, arg_plus = 0 : i32}
      aiex.npu.write32 {address = 119324 : ui32, value = 196610 : ui32}
      %135 = memref.get_global @blockwrite_data_3 : memref<8xi32>
      aiex.npu.blockwrite(%135) {address = 33673216 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673220 : ui32, arg_idx = 2 : i32, arg_plus = 983168 : i32}
      aiex.npu.maskwrite32 {address = 33673728 : ui32, mask = 7936 : ui32, value = 3840 : ui32}
      aiex.npu.write32 {address = 33673732 : ui32, value = 2147483648 : ui32}
      %136 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%136) {address = 33673248 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673252 : ui32, arg_idx = 0 : i32, arg_plus = 491584 : i32}
      aiex.npu.write32 {address = 33673748 : ui32, value = 196609 : ui32}
      %137 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%137) {address = 33673280 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 33673284 : ui32, arg_idx = 1 : i32, arg_plus = 64 : i32}
      aiex.npu.write32 {address = 33673756 : ui32, value = 196610 : ui32}
      %138 = memref.get_global @blockwrite_data_3 : memref<8xi32>
      aiex.npu.blockwrite(%138) {address = 67227648 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227652 : ui32, arg_idx = 2 : i32, arg_plus = 983296 : i32}
      aiex.npu.maskwrite32 {address = 67228160 : ui32, mask = 7936 : ui32, value = 3840 : ui32}
      aiex.npu.write32 {address = 67228164 : ui32, value = 2147483648 : ui32}
      %139 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%139) {address = 67227680 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227684 : ui32, arg_idx = 0 : i32, arg_plus = 491648 : i32}
      aiex.npu.write32 {address = 67228180 : ui32, value = 196609 : ui32}
      %140 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%140) {address = 67227712 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 67227716 : ui32, arg_idx = 1 : i32, arg_plus = 128 : i32}
      aiex.npu.write32 {address = 67228188 : ui32, value = 196610 : ui32}
      %141 = memref.get_global @blockwrite_data_3 : memref<8xi32>
      aiex.npu.blockwrite(%141) {address = 100782080 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782084 : ui32, arg_idx = 2 : i32, arg_plus = 983424 : i32}
      aiex.npu.maskwrite32 {address = 100782592 : ui32, mask = 7936 : ui32, value = 3840 : ui32}
      aiex.npu.write32 {address = 100782596 : ui32, value = 2147483648 : ui32}
      %142 = memref.get_global @blockwrite_data_1 : memref<8xi32>
      aiex.npu.blockwrite(%142) {address = 100782112 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782116 : ui32, arg_idx = 0 : i32, arg_plus = 491712 : i32}
      aiex.npu.write32 {address = 100782612 : ui32, value = 196609 : ui32}
      %143 = memref.get_global @blockwrite_data_2 : memref<8xi32>
      aiex.npu.blockwrite(%143) {address = 100782144 : ui32} : memref<8xi32>
      aiex.npu.address_patch {addr = 100782148 : ui32, arg_idx = 1 : i32, arg_plus = 192 : i32}
      aiex.npu.write32 {address = 100782620 : ui32, value = 196610 : ui32}
      aiex.npu.sync {channel = 0 : i32, column = 0 : i32, column_num = 1 : i32, direction = 0 : i32, row = 0 : i32, row_num = 1 : i32}
      aiex.npu.sync {channel = 0 : i32, column = 1 : i32, column_num = 1 : i32, direction = 0 : i32, row = 0 : i32, row_num = 1 : i32}
      aiex.npu.sync {channel = 0 : i32, column = 2 : i32, column_num = 1 : i32, direction = 0 : i32, row = 0 : i32, row_num = 1 : i32}
      aiex.npu.sync {channel = 0 : i32, column = 3 : i32, column_num = 1 : i32, direction = 0 : i32, row = 0 : i32, row_num = 1 : i32}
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
