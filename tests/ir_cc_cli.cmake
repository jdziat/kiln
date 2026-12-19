# End-to-end CLI smoke test for amdoss-cc (GFX11 + AIE2P + error handling).
file(MAKE_DIRECTORY "${OUT}")

file(WRITE "${OUT}/vadd.k"
"kernel vadd(global const f32* a, global const f32* b, global f32* c, uniform u32 n) workgroup(64) {\n"
"  lane u32 i = workgroup_id.x * 64u + lane_id.x;\n"
"  if (i < n) { c[i] = a[i] + b[i]; }\n"
"}\n")

file(WRITE "${OUT}/npu_sq.k"
"kernel npu_sq(global const i32* x[1024 : tile 32 : depth 2], global i32* y[1024 : tile 32 : depth 2]) {\n"
"  lane i32 v = x[lane_id.x];\n"
"  y[lane_id.x] = v * v + 7;\n"
"}\n")

execute_process(COMMAND "${CC}" --emit-ir "${OUT}/vadd.k" RESULT_VARIABLE rc OUTPUT_VARIABLE ir_out)
if(NOT rc EQUAL 0 OR NOT ir_out MATCHES "kernel @vadd")
  message(FATAL_ERROR "amdoss-cc --emit-ir failed: rc=${rc}")
endif()

execute_process(COMMAND "${CC}" --emit-asm "${OUT}/vadd.k" RESULT_VARIABLE rc OUTPUT_VARIABLE asm_out)
if(NOT rc EQUAL 0 OR NOT asm_out MATCHES "v_add_f32")
  message(FATAL_ERROR "amdoss-cc --emit-asm failed: rc=${rc}")
endif()

execute_process(COMMAND "${CC}" --target gfx1151 -o "${OUT}/vadd.co" "${OUT}/vadd.k" RESULT_VARIABLE rc)
if(NOT rc EQUAL 0 OR NOT EXISTS "${OUT}/vadd.co")
  message(FATAL_ERROR "amdoss-cc GFX11 compile failed: rc=${rc}")
endif()

execute_process(COMMAND "${CC}" --target aie2p --pdi "${OUT}/npu.pdi" --insts "${OUT}/npu.insts.bin" "${OUT}/npu_sq.k" RESULT_VARIABLE rc)
if(NOT rc EQUAL 0 OR NOT EXISTS "${OUT}/npu.pdi" OR NOT EXISTS "${OUT}/npu.insts.bin")
  message(FATAL_ERROR "amdoss-cc AIE2P compile failed: rc=${rc}")
endif()

execute_process(COMMAND "${CC}" --target aie2p --emit-mlir "${OUT}/npu_sq.k" RESULT_VARIABLE rc OUTPUT_VARIABLE mlir_out)
if(NOT rc EQUAL 0 OR NOT mlir_out MATCHES "aie.device\\(npu2_1col\\)")
  message(FATAL_ERROR "amdoss-cc --emit-mlir failed: rc=${rc}")
endif()

execute_process(COMMAND "${CC}" --bogus "${OUT}/vadd.k" RESULT_VARIABLE rc ERROR_VARIABLE err_out)
if(NOT rc EQUAL 2)
  message(FATAL_ERROR "amdoss-cc --bogus should exit 2, got ${rc}")
endif()
