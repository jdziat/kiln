module {
  aie.device(npu2) {
    %t = aie.tile(0, 2)
    %s = aie.tile(0, 0)
    aie.objectfifo @a(%s, {%t}, 2 : i32) : !aie.objectfifo<memref<2048xi32>>
    aie.objectfifo @b(%t, {%s}, 2 : i32) : !aie.objectfifo<memref<1024xi32>>
    aie.objectfifo @c(%s, {%t}, 1 : i32) : !aie.objectfifo<memref<3000xi32>>
    %core = aie.core(%t) {
      aie.end
    }
    aie.runtime_sequence(%arg0: memref<256xi32>, %arg1: memref<256xi32>, %arg2: memref<256xi32>) {
    }
  }
}

