module {
  aie.device(npu2) {
    %t = aie.tile(1, 2)
    %s = aie.tile(1, 0)
    aie.objectfifo @a(%s, {%t}, 2 : i32) : !aie.objectfifo<memref<64xi32>>
    aie.objectfifo @b(%s, {%t}, 2 : i32) : !aie.objectfifo<memref<64xi32>>
    aie.objectfifo @c(%t, {%s}, 1 : i32) : !aie.objectfifo<memref<64xi32>>
    %core = aie.core(%t) {
      aie.end
    }
    aie.runtime_sequence(%arg0: memref<256xi32>, %arg1: memref<256xi32>, %arg2: memref<256xi32>) {
    }
  }
}

