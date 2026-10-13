module {
  aie.device(npu2) {
    %t = aie.tile(0, 2)
    %s = aie.tile(0, 0)
    %m = aie.tile(0, 1)
    aie.objectfifo @a(%s, {%m}, 2 : i32) : !aie.objectfifo<memref<64xi32>>
    aie.objectfifo @a2(%m, {%t}, 2 : i32) : !aie.objectfifo<memref<64xi32>>
    aie.objectfifo.link [@a] -> [@a2]([] [0])
    aie.objectfifo @b(%t, {%m}, 2 : i32) : !aie.objectfifo<memref<64xi32>>
    aie.objectfifo @b2(%m, {%s}, 2 : i32) : !aie.objectfifo<memref<64xi32>>
    aie.objectfifo.link [@b] -> [@b2]([] [0])
    aie.objectfifo @c(%s, {%m}, 2 : i32) : !aie.objectfifo<memref<64xi32>>
    aie.objectfifo @c2(%m, {%t}, 2 : i32) : !aie.objectfifo<memref<64xi32>>
    aie.objectfifo.link [@c] -> [@c2]([] [0])
    %core = aie.core(%t) {
      aie.end
    }
    aie.runtime_sequence(%arg0: memref<256xi32>, %arg1: memref<256xi32>, %arg2: memref<256xi32>) {
    }
  }
}

