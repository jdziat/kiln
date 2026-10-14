module {
  aie.device(npu2) {
    %t = aie.tile(1, 3)
    %n = aie.tile(1, 4)
    %s = aie.tile(1, 2)
    %e = aie.tile(2, 3)
    %w = aie.tile(0, 3)
    %shim = aie.tile(1, 0)
    aie.objectfifo @in(%shim, {%t}, 2 : i32) : !aie.objectfifo<memref<32xi32>>
    aie.objectfifo @toN(%t, {%n}, 2 : i32) : !aie.objectfifo<memref<32xi32>>
    aie.objectfifo @toS(%t, {%s}, 2 : i32) : !aie.objectfifo<memref<32xi32>>
    aie.objectfifo @toE(%t, {%e}, 2 : i32) : !aie.objectfifo<memref<32xi32>>
    aie.objectfifo @toW(%t, {%w}, 2 : i32) : !aie.objectfifo<memref<32xi32>>
    aie.objectfifo @out(%e, {%shim}, 2 : i32) : !aie.objectfifo<memref<32xi32>>
    %coreN = aie.core(%n) {
      aie.end
    }
    %coreS = aie.core(%s) {
      aie.end
    }
    %coreE = aie.core(%e) {
      aie.end
    }
    %coreW = aie.core(%w) {
      aie.end
    }
    %coreT = aie.core(%t) {
      aie.end
    }
    aie.runtime_sequence(%arg0: memref<1024xi32>, %arg1: memref<1024xi32>) {
    }
  }
}
