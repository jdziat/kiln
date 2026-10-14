module {
  aie.device(npu2) {
    %tile_0_2 = aie.tile(0, 2) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 27>}
    %tile_0_3 = aie.tile(0, 3) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 29>}
    %tile_0_4 = aie.tile(0, 4) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 30>}
    %tile_0_5 = aie.tile(0, 5) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 31>}
    %shim_noc_tile_0_0 = aie.tile(0, 0) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 15>}
    %shim_noc_tile_1_0 = aie.tile(1, 0) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 15>}
    %shim_noc_tile_2_0 = aie.tile(2, 0) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 15>}
    %shim_noc_tile_3_0 = aie.tile(3, 0) {controller_id = #aie.packet_info<pkt_type = 0, pkt_id = 15>}
    %rope_out_3_cons_prod_lock_0 = aie.lock(%shim_noc_tile_1_0, 6) {init = 0 : i32, sym_name = "rope_out_3_cons_prod_lock_0"}
    %rope_out_3_cons_cons_lock_0 = aie.lock(%shim_noc_tile_1_0, 7) {init = 0 : i32, sym_name = "rope_out_3_cons_cons_lock_0"}
    %rope_out_3_buff_0 = aie.buffer(%tile_0_5) {address = 1024 : i32, sym_name = "rope_out_3_buff_0"} : memref<1024xbf16> 
    %rope_out_3_buff_1 = aie.buffer(%tile_0_5) {address = 3072 : i32, sym_name = "rope_out_3_buff_1"} : memref<1024xbf16> 
    %rope_out_3_prod_lock_0 = aie.lock(%tile_0_5, 4) {init = 2 : i32, sym_name = "rope_out_3_prod_lock_0"}
    %rope_out_3_cons_lock_0 = aie.lock(%tile_0_5, 5) {init = 0 : i32, sym_name = "rope_out_3_cons_lock_0"}
    %rope_out_2_cons_prod_lock_0 = aie.lock(%shim_noc_tile_1_0, 4) {init = 0 : i32, sym_name = "rope_out_2_cons_prod_lock_0"}
    %rope_out_2_cons_cons_lock_0 = aie.lock(%shim_noc_tile_1_0, 5) {init = 0 : i32, sym_name = "rope_out_2_cons_cons_lock_0"}
    %rope_out_2_buff_0 = aie.buffer(%tile_0_4) {address = 1024 : i32, sym_name = "rope_out_2_buff_0"} : memref<1024xbf16> 
    %rope_out_2_buff_1 = aie.buffer(%tile_0_4) {address = 3072 : i32, sym_name = "rope_out_2_buff_1"} : memref<1024xbf16> 
    %rope_out_2_prod_lock_0 = aie.lock(%tile_0_4, 4) {init = 2 : i32, sym_name = "rope_out_2_prod_lock_0"}
    %rope_out_2_cons_lock_0 = aie.lock(%tile_0_4, 5) {init = 0 : i32, sym_name = "rope_out_2_cons_lock_0"}
    %rope_out_1_cons_prod_lock_0 = aie.lock(%shim_noc_tile_0_0, 6) {init = 0 : i32, sym_name = "rope_out_1_cons_prod_lock_0"}
    %rope_out_1_cons_cons_lock_0 = aie.lock(%shim_noc_tile_0_0, 7) {init = 0 : i32, sym_name = "rope_out_1_cons_cons_lock_0"}
    %rope_out_1_buff_0 = aie.buffer(%tile_0_3) {address = 1024 : i32, sym_name = "rope_out_1_buff_0"} : memref<1024xbf16> 
    %rope_out_1_buff_1 = aie.buffer(%tile_0_3) {address = 3072 : i32, sym_name = "rope_out_1_buff_1"} : memref<1024xbf16> 
    %rope_out_1_prod_lock_0 = aie.lock(%tile_0_3, 4) {init = 2 : i32, sym_name = "rope_out_1_prod_lock_0"}
    %rope_out_1_cons_lock_0 = aie.lock(%tile_0_3, 5) {init = 0 : i32, sym_name = "rope_out_1_cons_lock_0"}
    %rope_out_0_cons_prod_lock_0 = aie.lock(%shim_noc_tile_0_0, 4) {init = 0 : i32, sym_name = "rope_out_0_cons_prod_lock_0"}
    %rope_out_0_cons_cons_lock_0 = aie.lock(%shim_noc_tile_0_0, 5) {init = 0 : i32, sym_name = "rope_out_0_cons_cons_lock_0"}
    %rope_out_0_buff_0 = aie.buffer(%tile_0_2) {address = 1024 : i32, sym_name = "rope_out_0_buff_0"} : memref<1024xbf16> 
    %rope_out_0_buff_1 = aie.buffer(%tile_0_2) {address = 3072 : i32, sym_name = "rope_out_0_buff_1"} : memref<1024xbf16> 
    %rope_out_0_prod_lock_0 = aie.lock(%tile_0_2, 4) {init = 2 : i32, sym_name = "rope_out_0_prod_lock_0"}
    %rope_out_0_cons_lock_0 = aie.lock(%tile_0_2, 5) {init = 0 : i32, sym_name = "rope_out_0_cons_lock_0"}
    %rope_lut_3_cons_buff_0 = aie.buffer(%tile_0_5) {address = 5120 : i32, sym_name = "rope_lut_3_cons_buff_0"} : memref<1024xbf16> 
    %rope_lut_3_cons_buff_1 = aie.buffer(%tile_0_5) {address = 7168 : i32, sym_name = "rope_lut_3_cons_buff_1"} : memref<1024xbf16> 
    %rope_lut_3_cons_prod_lock_0 = aie.lock(%tile_0_5, 2) {init = 2 : i32, sym_name = "rope_lut_3_cons_prod_lock_0"}
    %rope_lut_3_cons_cons_lock_0 = aie.lock(%tile_0_5, 3) {init = 0 : i32, sym_name = "rope_lut_3_cons_cons_lock_0"}
    %rope_lut_3_prod_lock_0 = aie.lock(%shim_noc_tile_3_0, 2) {init = 0 : i32, sym_name = "rope_lut_3_prod_lock_0"}
    %rope_lut_3_cons_lock_0 = aie.lock(%shim_noc_tile_3_0, 3) {init = 0 : i32, sym_name = "rope_lut_3_cons_lock_0"}
    %rope_lut_2_cons_buff_0 = aie.buffer(%tile_0_4) {address = 5120 : i32, sym_name = "rope_lut_2_cons_buff_0"} : memref<1024xbf16> 
    %rope_lut_2_cons_buff_1 = aie.buffer(%tile_0_4) {address = 7168 : i32, sym_name = "rope_lut_2_cons_buff_1"} : memref<1024xbf16> 
    %rope_lut_2_cons_prod_lock_0 = aie.lock(%tile_0_4, 2) {init = 2 : i32, sym_name = "rope_lut_2_cons_prod_lock_0"}
    %rope_lut_2_cons_cons_lock_0 = aie.lock(%tile_0_4, 3) {init = 0 : i32, sym_name = "rope_lut_2_cons_cons_lock_0"}
    %rope_lut_2_prod_lock_0 = aie.lock(%shim_noc_tile_3_0, 0) {init = 0 : i32, sym_name = "rope_lut_2_prod_lock_0"}
    %rope_lut_2_cons_lock_0 = aie.lock(%shim_noc_tile_3_0, 1) {init = 0 : i32, sym_name = "rope_lut_2_cons_lock_0"}
    %rope_lut_1_cons_buff_0 = aie.buffer(%tile_0_3) {address = 5120 : i32, sym_name = "rope_lut_1_cons_buff_0"} : memref<1024xbf16> 
    %rope_lut_1_cons_buff_1 = aie.buffer(%tile_0_3) {address = 7168 : i32, sym_name = "rope_lut_1_cons_buff_1"} : memref<1024xbf16> 
    %rope_lut_1_cons_prod_lock_0 = aie.lock(%tile_0_3, 2) {init = 2 : i32, sym_name = "rope_lut_1_cons_prod_lock_0"}
    %rope_lut_1_cons_cons_lock_0 = aie.lock(%tile_0_3, 3) {init = 0 : i32, sym_name = "rope_lut_1_cons_cons_lock_0"}
    %rope_lut_1_prod_lock_0 = aie.lock(%shim_noc_tile_2_0, 2) {init = 0 : i32, sym_name = "rope_lut_1_prod_lock_0"}
    %rope_lut_1_cons_lock_0 = aie.lock(%shim_noc_tile_2_0, 3) {init = 0 : i32, sym_name = "rope_lut_1_cons_lock_0"}
    %rope_lut_0_cons_buff_0 = aie.buffer(%tile_0_2) {address = 5120 : i32, sym_name = "rope_lut_0_cons_buff_0"} : memref<1024xbf16> 
    %rope_lut_0_cons_buff_1 = aie.buffer(%tile_0_2) {address = 7168 : i32, sym_name = "rope_lut_0_cons_buff_1"} : memref<1024xbf16> 
    %rope_lut_0_cons_prod_lock_0 = aie.lock(%tile_0_2, 2) {init = 2 : i32, sym_name = "rope_lut_0_cons_prod_lock_0"}
    %rope_lut_0_cons_cons_lock_0 = aie.lock(%tile_0_2, 3) {init = 0 : i32, sym_name = "rope_lut_0_cons_cons_lock_0"}
    %rope_lut_0_prod_lock_0 = aie.lock(%shim_noc_tile_2_0, 0) {init = 0 : i32, sym_name = "rope_lut_0_prod_lock_0"}
    %rope_lut_0_cons_lock_0 = aie.lock(%shim_noc_tile_2_0, 1) {init = 0 : i32, sym_name = "rope_lut_0_cons_lock_0"}
    %rope_in_3_cons_buff_0 = aie.buffer(%tile_0_5) {address = 9216 : i32, sym_name = "rope_in_3_cons_buff_0"} : memref<1024xbf16> 
    %rope_in_3_cons_buff_1 = aie.buffer(%tile_0_5) {address = 11264 : i32, sym_name = "rope_in_3_cons_buff_1"} : memref<1024xbf16> 
    %rope_in_3_cons_prod_lock_0 = aie.lock(%tile_0_5, 0) {init = 2 : i32, sym_name = "rope_in_3_cons_prod_lock_0"}
    %rope_in_3_cons_cons_lock_0 = aie.lock(%tile_0_5, 1) {init = 0 : i32, sym_name = "rope_in_3_cons_cons_lock_0"}
    %rope_in_3_prod_lock_0 = aie.lock(%shim_noc_tile_1_0, 2) {init = 0 : i32, sym_name = "rope_in_3_prod_lock_0"}
    %rope_in_3_cons_lock_0 = aie.lock(%shim_noc_tile_1_0, 3) {init = 0 : i32, sym_name = "rope_in_3_cons_lock_0"}
    %rope_in_2_cons_buff_0 = aie.buffer(%tile_0_4) {address = 9216 : i32, sym_name = "rope_in_2_cons_buff_0"} : memref<1024xbf16> 
    %rope_in_2_cons_buff_1 = aie.buffer(%tile_0_4) {address = 11264 : i32, sym_name = "rope_in_2_cons_buff_1"} : memref<1024xbf16> 
    %rope_in_2_cons_prod_lock_0 = aie.lock(%tile_0_4, 0) {init = 2 : i32, sym_name = "rope_in_2_cons_prod_lock_0"}
    %rope_in_2_cons_cons_lock_0 = aie.lock(%tile_0_4, 1) {init = 0 : i32, sym_name = "rope_in_2_cons_cons_lock_0"}
    %rope_in_2_prod_lock_0 = aie.lock(%shim_noc_tile_1_0, 0) {init = 0 : i32, sym_name = "rope_in_2_prod_lock_0"}
    %rope_in_2_cons_lock_0 = aie.lock(%shim_noc_tile_1_0, 1) {init = 0 : i32, sym_name = "rope_in_2_cons_lock_0"}
    %rope_in_1_cons_buff_0 = aie.buffer(%tile_0_3) {address = 9216 : i32, sym_name = "rope_in_1_cons_buff_0"} : memref<1024xbf16> 
    %rope_in_1_cons_buff_1 = aie.buffer(%tile_0_3) {address = 11264 : i32, sym_name = "rope_in_1_cons_buff_1"} : memref<1024xbf16> 
    %rope_in_1_cons_prod_lock_0 = aie.lock(%tile_0_3, 0) {init = 2 : i32, sym_name = "rope_in_1_cons_prod_lock_0"}
    %rope_in_1_cons_cons_lock_0 = aie.lock(%tile_0_3, 1) {init = 0 : i32, sym_name = "rope_in_1_cons_cons_lock_0"}
    %rope_in_1_prod_lock_0 = aie.lock(%shim_noc_tile_0_0, 2) {init = 0 : i32, sym_name = "rope_in_1_prod_lock_0"}
    %rope_in_1_cons_lock_0 = aie.lock(%shim_noc_tile_0_0, 3) {init = 0 : i32, sym_name = "rope_in_1_cons_lock_0"}
    %rope_in_0_cons_buff_0 = aie.buffer(%tile_0_2) {address = 9216 : i32, sym_name = "rope_in_0_cons_buff_0"} : memref<1024xbf16> 
    %rope_in_0_cons_buff_1 = aie.buffer(%tile_0_2) {address = 11264 : i32, sym_name = "rope_in_0_cons_buff_1"} : memref<1024xbf16> 
    %rope_in_0_cons_prod_lock_0 = aie.lock(%tile_0_2, 0) {init = 2 : i32, sym_name = "rope_in_0_cons_prod_lock_0"}
    %rope_in_0_cons_cons_lock_0 = aie.lock(%tile_0_2, 1) {init = 0 : i32, sym_name = "rope_in_0_cons_cons_lock_0"}
    %rope_in_0_prod_lock_0 = aie.lock(%shim_noc_tile_0_0, 0) {init = 0 : i32, sym_name = "rope_in_0_prod_lock_0"}
    %rope_in_0_cons_lock_0 = aie.lock(%shim_noc_tile_0_0, 1) {init = 0 : i32, sym_name = "rope_in_0_cons_lock_0"}
    func.func private @rope(memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, i32)
    %core_0_2 = aie.core(%tile_0_2) {
      %c2 = arith.constant 2 : index
      %c1024_i32 = arith.constant 1024 : i32
      %c32 = arith.constant 32 : index
      %c0 = arith.constant 0 : index
      %c9223372036854775807 = arith.constant 9223372036854775807 : index
      %c1 = arith.constant 1 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb5
      %1 = arith.cmpi slt, %0, %c9223372036854775807 : index
      cf.cond_br %1, ^bb2, ^bb6
    ^bb2:  // pred: ^bb1
      cf.br ^bb3(%c0 : index)
    ^bb3(%2: index):  // 2 preds: ^bb2, ^bb4
      %3 = arith.cmpi slt, %2, %c32 : index
      cf.cond_br %3, ^bb4, ^bb5
    ^bb4:  // pred: ^bb3
      aie.use_lock(%rope_in_0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%rope_lut_0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%rope_out_0_prod_lock_0, AcquireGreaterEqual, 1)
      func.call @rope(%rope_in_0_cons_buff_0, %rope_lut_0_cons_buff_0, %rope_out_0_buff_0, %c1024_i32) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, i32) -> ()
      aie.use_lock(%rope_in_0_cons_prod_lock_0, Release, 1)
      aie.use_lock(%rope_lut_0_cons_prod_lock_0, Release, 1)
      aie.use_lock(%rope_out_0_cons_lock_0, Release, 1)
      aie.use_lock(%rope_in_0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%rope_lut_0_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%rope_out_0_prod_lock_0, AcquireGreaterEqual, 1)
      func.call @rope(%rope_in_0_cons_buff_1, %rope_lut_0_cons_buff_1, %rope_out_0_buff_1, %c1024_i32) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, i32) -> ()
      aie.use_lock(%rope_in_0_cons_prod_lock_0, Release, 1)
      aie.use_lock(%rope_lut_0_cons_prod_lock_0, Release, 1)
      aie.use_lock(%rope_out_0_cons_lock_0, Release, 1)
      %4 = arith.addi %2, %c2 : index
      cf.br ^bb3(%4 : index)
    ^bb5:  // pred: ^bb3
      %5 = arith.addi %0, %c1 : index
      cf.br ^bb1(%5 : index)
    ^bb6:  // pred: ^bb1
      aie.end
    } {link_with = "rope.o"}
    %core_0_3 = aie.core(%tile_0_3) {
      %c2 = arith.constant 2 : index
      %c1024_i32 = arith.constant 1024 : i32
      %c32 = arith.constant 32 : index
      %c0 = arith.constant 0 : index
      %c9223372036854775807 = arith.constant 9223372036854775807 : index
      %c1 = arith.constant 1 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb5
      %1 = arith.cmpi slt, %0, %c9223372036854775807 : index
      cf.cond_br %1, ^bb2, ^bb6
    ^bb2:  // pred: ^bb1
      cf.br ^bb3(%c0 : index)
    ^bb3(%2: index):  // 2 preds: ^bb2, ^bb4
      %3 = arith.cmpi slt, %2, %c32 : index
      cf.cond_br %3, ^bb4, ^bb5
    ^bb4:  // pred: ^bb3
      aie.use_lock(%rope_in_1_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%rope_lut_1_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%rope_out_1_prod_lock_0, AcquireGreaterEqual, 1)
      func.call @rope(%rope_in_1_cons_buff_0, %rope_lut_1_cons_buff_0, %rope_out_1_buff_0, %c1024_i32) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, i32) -> ()
      aie.use_lock(%rope_in_1_cons_prod_lock_0, Release, 1)
      aie.use_lock(%rope_lut_1_cons_prod_lock_0, Release, 1)
      aie.use_lock(%rope_out_1_cons_lock_0, Release, 1)
      aie.use_lock(%rope_in_1_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%rope_lut_1_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%rope_out_1_prod_lock_0, AcquireGreaterEqual, 1)
      func.call @rope(%rope_in_1_cons_buff_1, %rope_lut_1_cons_buff_1, %rope_out_1_buff_1, %c1024_i32) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, i32) -> ()
      aie.use_lock(%rope_in_1_cons_prod_lock_0, Release, 1)
      aie.use_lock(%rope_lut_1_cons_prod_lock_0, Release, 1)
      aie.use_lock(%rope_out_1_cons_lock_0, Release, 1)
      %4 = arith.addi %2, %c2 : index
      cf.br ^bb3(%4 : index)
    ^bb5:  // pred: ^bb3
      %5 = arith.addi %0, %c1 : index
      cf.br ^bb1(%5 : index)
    ^bb6:  // pred: ^bb1
      aie.end
    } {link_with = "rope.o"}
    %core_0_4 = aie.core(%tile_0_4) {
      %c2 = arith.constant 2 : index
      %c1024_i32 = arith.constant 1024 : i32
      %c32 = arith.constant 32 : index
      %c0 = arith.constant 0 : index
      %c9223372036854775807 = arith.constant 9223372036854775807 : index
      %c1 = arith.constant 1 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb5
      %1 = arith.cmpi slt, %0, %c9223372036854775807 : index
      cf.cond_br %1, ^bb2, ^bb6
    ^bb2:  // pred: ^bb1
      cf.br ^bb3(%c0 : index)
    ^bb3(%2: index):  // 2 preds: ^bb2, ^bb4
      %3 = arith.cmpi slt, %2, %c32 : index
      cf.cond_br %3, ^bb4, ^bb5
    ^bb4:  // pred: ^bb3
      aie.use_lock(%rope_in_2_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%rope_lut_2_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%rope_out_2_prod_lock_0, AcquireGreaterEqual, 1)
      func.call @rope(%rope_in_2_cons_buff_0, %rope_lut_2_cons_buff_0, %rope_out_2_buff_0, %c1024_i32) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, i32) -> ()
      aie.use_lock(%rope_in_2_cons_prod_lock_0, Release, 1)
      aie.use_lock(%rope_lut_2_cons_prod_lock_0, Release, 1)
      aie.use_lock(%rope_out_2_cons_lock_0, Release, 1)
      aie.use_lock(%rope_in_2_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%rope_lut_2_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%rope_out_2_prod_lock_0, AcquireGreaterEqual, 1)
      func.call @rope(%rope_in_2_cons_buff_1, %rope_lut_2_cons_buff_1, %rope_out_2_buff_1, %c1024_i32) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, i32) -> ()
      aie.use_lock(%rope_in_2_cons_prod_lock_0, Release, 1)
      aie.use_lock(%rope_lut_2_cons_prod_lock_0, Release, 1)
      aie.use_lock(%rope_out_2_cons_lock_0, Release, 1)
      %4 = arith.addi %2, %c2 : index
      cf.br ^bb3(%4 : index)
    ^bb5:  // pred: ^bb3
      %5 = arith.addi %0, %c1 : index
      cf.br ^bb1(%5 : index)
    ^bb6:  // pred: ^bb1
      aie.end
    } {link_with = "rope.o"}
    %core_0_5 = aie.core(%tile_0_5) {
      %c2 = arith.constant 2 : index
      %c1024_i32 = arith.constant 1024 : i32
      %c32 = arith.constant 32 : index
      %c0 = arith.constant 0 : index
      %c9223372036854775807 = arith.constant 9223372036854775807 : index
      %c1 = arith.constant 1 : index
      cf.br ^bb1(%c0 : index)
    ^bb1(%0: index):  // 2 preds: ^bb0, ^bb5
      %1 = arith.cmpi slt, %0, %c9223372036854775807 : index
      cf.cond_br %1, ^bb2, ^bb6
    ^bb2:  // pred: ^bb1
      cf.br ^bb3(%c0 : index)
    ^bb3(%2: index):  // 2 preds: ^bb2, ^bb4
      %3 = arith.cmpi slt, %2, %c32 : index
      cf.cond_br %3, ^bb4, ^bb5
    ^bb4:  // pred: ^bb3
      aie.use_lock(%rope_in_3_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%rope_lut_3_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%rope_out_3_prod_lock_0, AcquireGreaterEqual, 1)
      func.call @rope(%rope_in_3_cons_buff_0, %rope_lut_3_cons_buff_0, %rope_out_3_buff_0, %c1024_i32) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, i32) -> ()
      aie.use_lock(%rope_in_3_cons_prod_lock_0, Release, 1)
      aie.use_lock(%rope_lut_3_cons_prod_lock_0, Release, 1)
      aie.use_lock(%rope_out_3_cons_lock_0, Release, 1)
      aie.use_lock(%rope_in_3_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%rope_lut_3_cons_cons_lock_0, AcquireGreaterEqual, 1)
      aie.use_lock(%rope_out_3_prod_lock_0, AcquireGreaterEqual, 1)
      func.call @rope(%rope_in_3_cons_buff_1, %rope_lut_3_cons_buff_1, %rope_out_3_buff_1, %c1024_i32) : (memref<1024xbf16>, memref<1024xbf16>, memref<1024xbf16>, i32) -> ()
      aie.use_lock(%rope_in_3_cons_prod_lock_0, Release, 1)
      aie.use_lock(%rope_lut_3_cons_prod_lock_0, Release, 1)
      aie.use_lock(%rope_out_3_cons_lock_0, Release, 1)
      %4 = arith.addi %2, %c2 : index
      cf.br ^bb3(%4 : index)
    ^bb5:  // pred: ^bb3
      %5 = arith.addi %0, %c1 : index
      cf.br ^bb1(%5 : index)
    ^bb6:  // pred: ^bb1
      aie.end
    } {link_with = "rope.o"}
    aie.runtime_sequence(%arg0: memref<131072xbf16>, %arg1: memref<131072xbf16>, %arg2: memref<131072xbf16>) {
      %0 = aiex.dma_configure_task_for @rope_in_0_shim_alloc {
        aie.dma_bd(%arg0 : memref<131072xbf16>, 0, 32768, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 32768, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%0)
      %1 = aiex.dma_configure_task_for @rope_lut_0_shim_alloc {
        aie.dma_bd(%arg1 : memref<131072xbf16>, 0, 32768, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 32768, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%1)
      %2 = aiex.dma_configure_task_for @rope_in_1_shim_alloc {
        aie.dma_bd(%arg0 : memref<131072xbf16>, 32768, 32768, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 32768, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%2)
      %3 = aiex.dma_configure_task_for @rope_lut_1_shim_alloc {
        aie.dma_bd(%arg1 : memref<131072xbf16>, 32768, 32768, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 32768, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%3)
      %4 = aiex.dma_configure_task_for @rope_in_2_shim_alloc {
        aie.dma_bd(%arg0 : memref<131072xbf16>, 65536, 32768, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 32768, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%4)
      %5 = aiex.dma_configure_task_for @rope_lut_2_shim_alloc {
        aie.dma_bd(%arg1 : memref<131072xbf16>, 65536, 32768, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 32768, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%5)
      %6 = aiex.dma_configure_task_for @rope_in_3_shim_alloc {
        aie.dma_bd(%arg0 : memref<131072xbf16>, 98304, 32768, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 32768, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%6)
      %7 = aiex.dma_configure_task_for @rope_lut_3_shim_alloc {
        aie.dma_bd(%arg1 : memref<131072xbf16>, 98304, 32768, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 32768, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%7)
      %8 = aiex.dma_configure_task_for @rope_out_0_shim_alloc {
        aie.dma_bd(%arg2 : memref<131072xbf16>, 0, 32768, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 32768, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      } {issue_token = true}
      aiex.dma_start_task(%8)
      %9 = aiex.dma_configure_task_for @rope_out_1_shim_alloc {
        aie.dma_bd(%arg2 : memref<131072xbf16>, 32768, 32768, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 32768, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      } {issue_token = true}
      aiex.dma_start_task(%9)
      %10 = aiex.dma_configure_task_for @rope_out_2_shim_alloc {
        aie.dma_bd(%arg2 : memref<131072xbf16>, 65536, 32768, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 32768, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      } {issue_token = true}
      aiex.dma_start_task(%10)
      %11 = aiex.dma_configure_task_for @rope_out_3_shim_alloc {
        aie.dma_bd(%arg2 : memref<131072xbf16>, 98304, 32768, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 32768, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      } {issue_token = true}
      aiex.dma_start_task(%11)
      aiex.dma_await_task(%8)
      aiex.dma_await_task(%9)
      aiex.dma_await_task(%10)
      aiex.dma_await_task(%11)
      aiex.dma_free_task(%0)
      aiex.dma_free_task(%1)
      aiex.dma_free_task(%2)
      aiex.dma_free_task(%3)
      aiex.dma_free_task(%4)
      aiex.dma_free_task(%5)
      aiex.dma_free_task(%6)
      aiex.dma_free_task(%7)
    }
    aie.shim_dma_allocation @rope_in_0_shim_alloc(%shim_noc_tile_0_0, MM2S, 0)
    %mem_0_2 = aie.mem(%tile_0_2) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb3)
    ^bb1:  // 2 preds: ^bb0, ^bb2
      aie.use_lock(%rope_in_0_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_in_0_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%rope_in_0_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb2
    ^bb2:  // pred: ^bb1
      aie.use_lock(%rope_in_0_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_in_0_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%rope_in_0_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb3:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 1, ^bb4, ^bb6)
    ^bb4:  // 2 preds: ^bb3, ^bb5
      aie.use_lock(%rope_lut_0_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_lut_0_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 2 : i32, next_bd_id = 3 : i32}
      aie.use_lock(%rope_lut_0_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb5
    ^bb5:  // pred: ^bb4
      aie.use_lock(%rope_lut_0_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_lut_0_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 3 : i32, next_bd_id = 2 : i32}
      aie.use_lock(%rope_lut_0_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb4
    ^bb6:  // pred: ^bb3
      %2 = aie.dma_start(MM2S, 0, ^bb7, ^bb9)
    ^bb7:  // 2 preds: ^bb6, ^bb8
      aie.use_lock(%rope_out_0_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_out_0_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 4 : i32, next_bd_id = 5 : i32}
      aie.use_lock(%rope_out_0_prod_lock_0, Release, 1)
      aie.next_bd ^bb8
    ^bb8:  // pred: ^bb7
      aie.use_lock(%rope_out_0_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_out_0_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 5 : i32, next_bd_id = 4 : i32}
      aie.use_lock(%rope_out_0_prod_lock_0, Release, 1)
      aie.next_bd ^bb7
    ^bb9:  // pred: ^bb6
      aie.end
    }
    aie.shim_dma_allocation @rope_in_1_shim_alloc(%shim_noc_tile_0_0, MM2S, 1)
    %mem_0_3 = aie.mem(%tile_0_3) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb3)
    ^bb1:  // 2 preds: ^bb0, ^bb2
      aie.use_lock(%rope_in_1_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_in_1_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%rope_in_1_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb2
    ^bb2:  // pred: ^bb1
      aie.use_lock(%rope_in_1_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_in_1_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%rope_in_1_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb3:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 1, ^bb4, ^bb6)
    ^bb4:  // 2 preds: ^bb3, ^bb5
      aie.use_lock(%rope_lut_1_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_lut_1_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 2 : i32, next_bd_id = 3 : i32}
      aie.use_lock(%rope_lut_1_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb5
    ^bb5:  // pred: ^bb4
      aie.use_lock(%rope_lut_1_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_lut_1_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 3 : i32, next_bd_id = 2 : i32}
      aie.use_lock(%rope_lut_1_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb4
    ^bb6:  // pred: ^bb3
      %2 = aie.dma_start(MM2S, 0, ^bb7, ^bb9)
    ^bb7:  // 2 preds: ^bb6, ^bb8
      aie.use_lock(%rope_out_1_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_out_1_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 4 : i32, next_bd_id = 5 : i32}
      aie.use_lock(%rope_out_1_prod_lock_0, Release, 1)
      aie.next_bd ^bb8
    ^bb8:  // pred: ^bb7
      aie.use_lock(%rope_out_1_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_out_1_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 5 : i32, next_bd_id = 4 : i32}
      aie.use_lock(%rope_out_1_prod_lock_0, Release, 1)
      aie.next_bd ^bb7
    ^bb9:  // pred: ^bb6
      aie.end
    }
    aie.shim_dma_allocation @rope_in_2_shim_alloc(%shim_noc_tile_1_0, MM2S, 0)
    %mem_0_4 = aie.mem(%tile_0_4) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb3)
    ^bb1:  // 2 preds: ^bb0, ^bb2
      aie.use_lock(%rope_in_2_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_in_2_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%rope_in_2_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb2
    ^bb2:  // pred: ^bb1
      aie.use_lock(%rope_in_2_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_in_2_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%rope_in_2_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb3:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 1, ^bb4, ^bb6)
    ^bb4:  // 2 preds: ^bb3, ^bb5
      aie.use_lock(%rope_lut_2_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_lut_2_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 2 : i32, next_bd_id = 3 : i32}
      aie.use_lock(%rope_lut_2_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb5
    ^bb5:  // pred: ^bb4
      aie.use_lock(%rope_lut_2_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_lut_2_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 3 : i32, next_bd_id = 2 : i32}
      aie.use_lock(%rope_lut_2_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb4
    ^bb6:  // pred: ^bb3
      %2 = aie.dma_start(MM2S, 0, ^bb7, ^bb9)
    ^bb7:  // 2 preds: ^bb6, ^bb8
      aie.use_lock(%rope_out_2_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_out_2_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 4 : i32, next_bd_id = 5 : i32}
      aie.use_lock(%rope_out_2_prod_lock_0, Release, 1)
      aie.next_bd ^bb8
    ^bb8:  // pred: ^bb7
      aie.use_lock(%rope_out_2_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_out_2_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 5 : i32, next_bd_id = 4 : i32}
      aie.use_lock(%rope_out_2_prod_lock_0, Release, 1)
      aie.next_bd ^bb7
    ^bb9:  // pred: ^bb6
      aie.end
    }
    aie.shim_dma_allocation @rope_in_3_shim_alloc(%shim_noc_tile_1_0, MM2S, 1)
    %mem_0_5 = aie.mem(%tile_0_5) {
      %0 = aie.dma_start(S2MM, 0, ^bb1, ^bb3)
    ^bb1:  // 2 preds: ^bb0, ^bb2
      aie.use_lock(%rope_in_3_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_in_3_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 0 : i32, next_bd_id = 1 : i32}
      aie.use_lock(%rope_in_3_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb2
    ^bb2:  // pred: ^bb1
      aie.use_lock(%rope_in_3_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_in_3_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 1 : i32, next_bd_id = 0 : i32}
      aie.use_lock(%rope_in_3_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb1
    ^bb3:  // pred: ^bb0
      %1 = aie.dma_start(S2MM, 1, ^bb4, ^bb6)
    ^bb4:  // 2 preds: ^bb3, ^bb5
      aie.use_lock(%rope_lut_3_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_lut_3_cons_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 2 : i32, next_bd_id = 3 : i32}
      aie.use_lock(%rope_lut_3_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb5
    ^bb5:  // pred: ^bb4
      aie.use_lock(%rope_lut_3_cons_prod_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_lut_3_cons_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 3 : i32, next_bd_id = 2 : i32}
      aie.use_lock(%rope_lut_3_cons_cons_lock_0, Release, 1)
      aie.next_bd ^bb4
    ^bb6:  // pred: ^bb3
      %2 = aie.dma_start(MM2S, 0, ^bb7, ^bb9)
    ^bb7:  // 2 preds: ^bb6, ^bb8
      aie.use_lock(%rope_out_3_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_out_3_buff_0 : memref<1024xbf16>, 0, 1024) {bd_id = 4 : i32, next_bd_id = 5 : i32}
      aie.use_lock(%rope_out_3_prod_lock_0, Release, 1)
      aie.next_bd ^bb8
    ^bb8:  // pred: ^bb7
      aie.use_lock(%rope_out_3_cons_lock_0, AcquireGreaterEqual, 1)
      aie.dma_bd(%rope_out_3_buff_1 : memref<1024xbf16>, 0, 1024) {bd_id = 5 : i32, next_bd_id = 4 : i32}
      aie.use_lock(%rope_out_3_prod_lock_0, Release, 1)
      aie.next_bd ^bb7
    ^bb9:  // pred: ^bb6
      aie.end
    }
    aie.shim_dma_allocation @rope_lut_0_shim_alloc(%shim_noc_tile_2_0, MM2S, 0)
    aie.shim_dma_allocation @rope_lut_1_shim_alloc(%shim_noc_tile_2_0, MM2S, 1)
    aie.shim_dma_allocation @rope_lut_2_shim_alloc(%shim_noc_tile_3_0, MM2S, 0)
    aie.shim_dma_allocation @rope_lut_3_shim_alloc(%shim_noc_tile_3_0, MM2S, 1)
    aie.shim_dma_allocation @rope_out_0_shim_alloc(%shim_noc_tile_0_0, S2MM, 0)
    aie.shim_dma_allocation @rope_out_1_shim_alloc(%shim_noc_tile_0_0, S2MM, 1)
    aie.shim_dma_allocation @rope_out_2_shim_alloc(%shim_noc_tile_1_0, S2MM, 0)
    aie.shim_dma_allocation @rope_out_3_shim_alloc(%shim_noc_tile_1_0, S2MM, 1)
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
    %switchbox_0_0 = aie.switchbox(%shim_noc_tile_0_0) {
      aie.connect<South : 3, North : 1>
      aie.connect<South : 7, North : 2>
      aie.connect<East : 0, North : 5>
      aie.connect<East : 3, North : 4>
      aie.connect<North : 1, South : 2>
      aie.connect<North : 2, South : 3>
      aie.connect<North : 3, East : 2>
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
      aie.connect<South : 5, North : 5>
      aie.connect<South : 4, North : 4>
      aie.connect<North : 1, South : 1>
      aie.connect<North : 2, South : 2>
      aie.connect<North : 3, South : 3>
    }
    %switchbox_0_2 = aie.switchbox(%tile_0_2) {
      aie.connect<South : 1, DMA : 0>
      aie.connect<South : 2, North : 0>
      aie.connect<East : 0, North : 5>
      aie.connect<South : 5, DMA : 1>
      aie.connect<South : 4, North : 3>
      aie.connect<DMA : 0, South : 1>
      aie.connect<North : 1, South : 2>
      aie.connect<North : 0, East : 1>
      aie.connect<North : 3, South : 3>
    }
    %switchbox_0_3 = aie.switchbox(%tile_0_3) {
      aie.connect<South : 0, DMA : 0>
      aie.connect<South : 5, North : 4>
      aie.connect<East : 3, DMA : 1>
      aie.connect<East : 1, North : 5>
      aie.connect<South : 3, North : 3>
      aie.connect<DMA : 0, South : 1>
      aie.connect<North : 1, South : 0>
      aie.connect<North : 0, South : 3>
    }
    %switchbox_0_4 = aie.switchbox(%tile_0_4) {
      aie.connect<South : 4, DMA : 0>
      aie.connect<South : 5, DMA : 1>
      aie.connect<South : 3, North : 3>
      aie.connect<DMA : 0, South : 1>
      aie.connect<North : 0, South : 0>
    }
    %switchbox_1_0 = aie.switchbox(%shim_noc_tile_1_0) {
      aie.connect<South : 3, North : 1>
      aie.connect<South : 7, North : 5>
      aie.connect<East : 2, West : 0>
      aie.connect<East : 1, North : 0>
      aie.connect<East : 0, North : 2>
      aie.connect<East : 3, West : 3>
      aie.connect<North : 2, South : 2>
      aie.connect<West : 2, South : 3>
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
      aie.connect<South : 0, North : 0>
      aie.connect<South : 2, North : 2>
      aie.connect<North : 2, South : 2>
    }
    %tile_1_2 = aie.tile(1, 2)
    %switchbox_1_2 = aie.switchbox(%tile_1_2) {
      aie.connect<South : 1, West : 0>
      aie.connect<South : 5, North : 3>
      aie.connect<South : 0, North : 1>
      aie.connect<South : 2, North : 0>
      aie.connect<West : 1, South : 2>
    }
    %switchbox_0_5 = aie.switchbox(%tile_0_5) {
      aie.connect<East : 0, DMA : 0>
      aie.connect<South : 3, DMA : 1>
      aie.connect<DMA : 0, South : 0>
    }
    %tile_1_3 = aie.tile(1, 3)
    %switchbox_1_3 = aie.switchbox(%tile_1_3) {
      aie.connect<South : 3, North : 5>
      aie.connect<South : 1, West : 3>
      aie.connect<South : 0, West : 1>
    }
    %tile_1_4 = aie.tile(1, 4)
    %switchbox_1_4 = aie.switchbox(%tile_1_4) {
      aie.connect<South : 5, North : 5>
    }
    %tile_1_5 = aie.tile(1, 5)
    %switchbox_1_5 = aie.switchbox(%tile_1_5) {
      aie.connect<South : 5, West : 0>
    }
    %switchbox_2_0 = aie.switchbox(%shim_noc_tile_2_0) {
      aie.connect<South : 3, West : 2>
      aie.connect<South : 7, West : 1>
      aie.connect<East : 2, West : 0>
      aie.connect<East : 1, West : 3>
      %0 = aie.amsel<5> (3)
      %1 = aie.masterset(South : 0, %0) {keep_pkt_header = true}
      aie.packet_rules(TileControl : 0) {
        aie.rule(31, 15, %0)
      }
    }
    %shim_mux_2_0 = aie.shim_mux(%shim_noc_tile_2_0) {
      aie.connect<DMA : 0, North : 3>
      aie.connect<DMA : 1, North : 7>
    }
    %switchbox_3_0 = aie.switchbox(%shim_noc_tile_3_0) {
      aie.connect<South : 3, West : 2>
      aie.connect<South : 7, West : 1>
      %0 = aie.amsel<5> (3)
      %1 = aie.masterset(South : 0, %0) {keep_pkt_header = true}
      aie.packet_rules(TileControl : 0) {
        aie.rule(31, 15, %0)
      }
    }
    %shim_mux_3_0 = aie.shim_mux(%shim_noc_tile_3_0) {
      aie.connect<DMA : 0, North : 3>
      aie.connect<DMA : 1, North : 7>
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
    aie.wire(%switchbox_2_0 : East, %switchbox_3_0 : West)
    aie.wire(%shim_mux_3_0 : North, %switchbox_3_0 : South)
    aie.wire(%shim_noc_tile_3_0 : DMA, %shim_mux_3_0 : DMA)
  }
}
