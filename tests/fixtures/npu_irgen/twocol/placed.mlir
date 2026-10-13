module {
  aie.device(npu2) {
    %t0 = aie.tile(0, 2)
    %s0 = aie.tile(0, 0)
    %t1 = aie.tile(2, 3)
    %s1 = aie.tile(2, 0)
    aie.objectfifo @a(%s0, {%t0}, 2 : i32) : !aie.objectfifo<memref<64xi32>>
    aie.objectfifo @b(%t0, {%s0}, 2 : i32) : !aie.objectfifo<memref<64xi32>>
    aie.objectfifo @c(%s1, {%t1}, 2 : i32) : !aie.objectfifo<memref<64xi32>>
    aie.objectfifo @d(%t1, {%s1}, 2 : i32) : !aie.objectfifo<memref<64xi32>>
    %c0 = aie.core(%t0) {
      aie.end
    }
    %c1 = aie.core(%t1) {
      aie.end
    }
    aie.runtime_sequence(%arg0: memref<256xi32>, %arg1: memref<256xi32>, %arg2: memref<256xi32>) {
    }
  }
}

