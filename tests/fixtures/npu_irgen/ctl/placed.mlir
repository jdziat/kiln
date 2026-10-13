module {
  aie.device(npu2) {
    %t2 = aie.tile(0, 2)
    %t3 = aie.tile(1, 3)
    %t4 = aie.tile(2, 4)
    %t5 = aie.tile(3, 5)
    %s0 = aie.tile(0, 0)
    %m0 = aie.tile(0, 1)
    %s1 = aie.tile(1, 0)
    %m1 = aie.tile(1, 1)
    %s2 = aie.tile(2, 0)
    %m2 = aie.tile(2, 1)
    %s3 = aie.tile(3, 0)
    %m3 = aie.tile(3, 1)
    aie.objectfifo @f2(%s0, {%t2}, 2 : i32) : !aie.objectfifo<memref<64xi32>>
    aie.objectfifo @f3(%s1, {%t3}, 2 : i32) : !aie.objectfifo<memref<64xi32>>
    aie.objectfifo @f4(%s2, {%t4}, 2 : i32) : !aie.objectfifo<memref<64xi32>>
    aie.objectfifo @f5(%s3, {%t5}, 2 : i32) : !aie.objectfifo<memref<64xi32>>
    %c2 = aie.core(%t2) {
      aie.end
    }
    %c3 = aie.core(%t3) {
      aie.end
    }
    %c4 = aie.core(%t4) {
      aie.end
    }
    %c5 = aie.core(%t5) {
      aie.end
    }
    aie.runtime_sequence(%arg0: memref<256xi32>, %arg1: memref<256xi32>, %arg2: memref<256xi32>) {
    }
  }
}

