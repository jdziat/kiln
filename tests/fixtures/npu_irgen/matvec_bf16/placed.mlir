module {
  aie.device(npu2_1col) {
    %tile_0_2 = aie.tile(0, 2)
    %shim_noc_tile_0_0 = aie.tile(0, 0)
    aie.objectfifo @x(%shim_noc_tile_0_0, {%tile_0_2}, 1 : i32) : !aie.objectfifo<memref<64xbf16>>
    aie.objectfifo @w(%shim_noc_tile_0_0, {%tile_0_2}, 2 : i32) : !aie.objectfifo<memref<2048xbf16>>
    aie.objectfifo @y(%tile_0_2, {%shim_noc_tile_0_0}, 2 : i32) : !aie.objectfifo<memref<32xbf16>>
    %core_0_2 = aie.core(%tile_0_2) {
      aie.end
    }
    aie.runtime_sequence(%arg0: memref<64xbf16>, %arg1: memref<16384xbf16>, %arg2: memref<256xbf16>) {
      %0 = aiex.dma_configure_task_for @x {
        aie.dma_bd(%arg0 : memref<64xbf16>, 0, 64, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 64, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%0)
      %1 = aiex.dma_configure_task_for @w {
        aie.dma_bd(%arg1 : memref<16384xbf16>, 0, 16384, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 16384, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      }
      aiex.dma_start_task(%1)
      %2 = aiex.dma_configure_task_for @y {
        aie.dma_bd(%arg2 : memref<256xbf16>, 0, 256, [<size = 1, stride = 0>, <size = 1, stride = 0>, <size = 1, stride = 0>, <size = 256, stride = 1>]) {burst_length = 0 : i32}
        aie.end
      } {issue_token = true}
      aiex.dma_start_task(%2)
      aiex.dma_await_task(%2)
      aiex.dma_free_task(%0)
      aiex.dma_free_task(%1)
    }
  }
}
