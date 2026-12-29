cmake_minimum_required(VERSION 3.20)
project(kiln VERSION 1.0.0 LANGUAGES C)
enable_testing()

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
# Installed toolchain executables find the shared libraries installed beside
# them without LD_LIBRARY_PATH.
if(NOT DEFINED CMAKE_INSTALL_RPATH)
  file(RELATIVE_PATH KILN_BIN_TO_LIB
       "${CMAKE_INSTALL_FULL_BINDIR}" "${CMAKE_INSTALL_FULL_LIBDIR}")
  set(CMAKE_INSTALL_RPATH "$ORIGIN/${KILN_BIN_TO_LIB}")
endif()
# kiln_add_gpu_kernel()/kiln_add_npu_kernel(), also installed for consumers.
include(cmake/kilnKernel.cmake)
option(KILN_ENABLE_HANG_RECOVERY_TEST
       "Register the NPU recovery test, which deliberately hangs a hardware queue" OFF)

if(APPLE)
  enable_language(OBJC)

  add_library(kiln_apple src/gpu_apple.m src/codeobj_apple.c)
  add_library(kiln::apple ALIAS kiln_apple)
  set_target_properties(kiln_apple PROPERTIES EXPORT_NAME apple)
  target_include_directories(kiln_apple PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
  target_compile_features(kiln_apple PUBLIC c_std_11)
  target_compile_options(kiln_apple PRIVATE -Wall -Wextra -Werror -Wno-deprecated-declarations)
  target_link_libraries(kiln_apple PUBLIC "-framework Metal" "-framework Foundation" m pthread)

  add_library(kiln_gpu src/gpu_apple_bridge.c)
  add_library(kiln::gpu ALIAS kiln_gpu)
  set_target_properties(kiln_gpu PROPERTIES EXPORT_NAME gpu)
  target_include_directories(kiln_gpu PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
  target_compile_features(kiln_gpu PUBLIC c_std_11)
  target_compile_options(kiln_gpu PRIVATE -Wall -Wextra -Wpedantic -Werror)
  target_link_libraries(kiln_gpu PUBLIC kiln_apple)

  add_library(kiln_asm src/asm.c src/asm_gfx9.c src/asm_gfx12.c src/codeobj.c)
  add_library(kiln::asm ALIAS kiln_asm)
  set_target_properties(kiln_asm PROPERTIES EXPORT_NAME asm)
  target_include_directories(kiln_asm PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
  target_compile_features(kiln_asm PUBLIC c_std_11)
  target_compile_options(kiln_asm PRIVATE -Wall -Wextra -Wpedantic -Werror)

  add_library(kiln_npu_offline
    src/npu_pdi.c src/npu_asm.c src/npu_cdo.c src/npu_insts.c src/npu_runtime.c
    src/npu_resources.c src/npu_route_model.c src/npu_route.c src/npu_placed.c
    src/npu_irgen.c src/npu_pathfinder.c)
  target_include_directories(kiln_npu_offline PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
  target_compile_features(kiln_npu_offline PUBLIC c_std_11)
  target_compile_options(kiln_npu_offline PRIVATE -Wall -Wextra -Wpedantic -Werror)

  add_library(kiln_ir
    src/ir.c
    src/ir_opt.c
    src/ir_gfx11_hazard.c
    src/ir_gfx11.c
    src/ir_gfx9_hazard.c
    src/ir_gfx9.c
    src/ir_ptx_validate.c
    src/ir_ptx.c
    src/ir_air.c
    src/codeobj_apple.c
    src/ir_parse.c
    src/ir_aie2p.c)
  add_library(kiln::ir ALIAS kiln_ir)
  set_target_properties(kiln_ir PROPERTIES EXPORT_NAME ir)
  target_include_directories(kiln_ir PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
  target_compile_features(kiln_ir PUBLIC c_std_11)
  target_compile_options(kiln_ir PRIVATE -Wall -Wextra -Wpedantic -Werror)
  target_link_libraries(kiln_ir PRIVATE kiln_asm kiln_npu_offline)

  add_executable(kiln-cc tools/kiln_cc.c)
  target_link_libraries(kiln-cc PRIVATE kiln_ir)
  target_compile_options(kiln-cc PRIVATE -Wall -Wextra -Wpedantic -Werror)

  add_executable(kiln-apple-codeobj-test tests/apple_codeobj.c)
  target_link_libraries(kiln-apple-codeobj-test PRIVATE kiln_ir)
  target_compile_options(kiln-apple-codeobj-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME apple-codeobj COMMAND kiln-apple-codeobj-test)

  option(KILN_APPLE_BUILD_METALLIB "Precompile Apple Metal 4 kernels into .metallib" ON)
  set(KILN_APPLE_HAVE_METAL4 OFF)
  if(KILN_APPLE_BUILD_METALLIB)
    execute_process(
      COMMAND xcrun -sdk macosx --show-sdk-version
      OUTPUT_VARIABLE KILN_APPLE_SDK_VERSION
      OUTPUT_STRIP_TRAILING_WHITESPACE
      RESULT_VARIABLE KILN_APPLE_XCRUN_RC
      ERROR_QUIET)
    if(KILN_APPLE_XCRUN_RC EQUAL 0 AND KILN_APPLE_SDK_VERSION VERSION_GREATER_EQUAL 26.0)
      set(KILN_APPLE_HAVE_METAL4 ON)
    else()
      message(STATUS "macOS SDK '${KILN_APPLE_SDK_VERSION}' < 26.0 or xcrun unavailable; skipping Metal 4 .metallib targets")
    endif()
  endif()

  if(KILN_APPLE_HAVE_METAL4)
    # Precompile native Apple Silicon Metal 4 kernels into .metallib (no runtime Xcode dependency)
    set(KILN_APPLE_METAL_SRC ${CMAKE_CURRENT_SOURCE_DIR}/kernels/apple/kiln_apple_kernels.metal)
    set(KILN_APPLE_AIR_OUT   ${CMAKE_CURRENT_BINARY_DIR}/kiln_apple_kernels.air)
    set(KILN_APPLE_MLIB_OUT  ${CMAKE_CURRENT_BINARY_DIR}/kiln_apple_kernels.metallib)
    add_custom_command(
      OUTPUT ${KILN_APPLE_MLIB_OUT}
      COMMAND xcrun -sdk macosx metal -std=metal4.0 -O3 -c ${KILN_APPLE_METAL_SRC} -o ${KILN_APPLE_AIR_OUT}
      COMMAND xcrun -sdk macosx metallib ${KILN_APPLE_AIR_OUT} -o ${KILN_APPLE_MLIB_OUT}
      DEPENDS ${KILN_APPLE_METAL_SRC}
      COMMENT "Compiling Metal 4 TensorOps/simdgroup kernels into kiln_apple_kernels.metallib"
      VERBATIM)
    add_custom_target(kiln-apple-kernels ALL DEPENDS ${KILN_APPLE_MLIB_OUT})

    add_executable(kiln-apple-live-parity tests/apple_live_parity.c)
    add_dependencies(kiln-apple-live-parity kiln-apple-kernels)
    target_link_libraries(kiln-apple-live-parity PRIVATE kiln_gpu kiln_apple kiln_ir m)
    target_compile_options(kiln-apple-live-parity PRIVATE -Wall -Wextra -Wpedantic -Werror)
    add_test(NAME apple-live-parity COMMAND kiln-apple-live-parity ${KILN_APPLE_MLIB_OUT})
    set_tests_properties(apple-live-parity PROPERTIES SKIP_RETURN_CODE 77)

    add_executable(kiln-apple-bench tools/kiln_apple_bench.c)
    add_dependencies(kiln-apple-bench kiln-apple-kernels)
    target_link_libraries(kiln-apple-bench PRIVATE kiln_apple m)
    target_compile_options(kiln-apple-bench PRIVATE -Wall -Wextra -Wpedantic -Werror)

    install(FILES ${KILN_APPLE_MLIB_OUT} DESTINATION ${CMAKE_INSTALL_DATADIR}/kiln)
  endif()

  install(TARGETS kiln_apple kiln_gpu kiln_ir kiln_asm kiln_npu_offline
          EXPORT kilnTargets
          ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
          LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
  install(TARGETS kiln-cc EXPORT kilnTargets RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
  install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
  install(EXPORT kilnTargets NAMESPACE kiln:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/kiln)
  configure_package_config_file(cmake/kilnConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/kilnConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/kiln)
  write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/kilnConfigVersion.cmake
    VERSION ${PROJECT_VERSION} COMPATIBILITY SameMajorVersion)
  install(FILES ${CMAKE_CURRENT_BINARY_DIR}/kilnConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/kilnConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/kiln)
  configure_file(cmake/kiln.pc.in ${CMAKE_CURRENT_BINARY_DIR}/kiln.pc @ONLY)
  install(FILES ${CMAKE_CURRENT_BINARY_DIR}/kiln.pc
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)
else()

add_library(kiln_npu src/npu.c src/npu_pdi.c src/npu_asm.c src/npu_cdo.c src/npu_insts.c src/npu_runtime.c
            src/npu_resources.c src/npu_route_model.c src/npu_route.c src/npu_placed.c src/npu_irgen.c src/npu_pathfinder.c)
add_library(kiln::npu ALIAS kiln_npu)
set_target_properties(kiln_npu PROPERTIES EXPORT_NAME npu)
target_include_directories(kiln_npu PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(kiln_npu PUBLIC c_std_11)
target_compile_options(kiln_npu PRIVATE -Wall -Wextra -Wpedantic -Werror)

add_library(kiln_gpu src/gpu.c src/gpu_nv.c src/nv_qmd.c src/codeobj_nv.c)
add_library(kiln_asm src/asm.c src/asm_gfx9.c src/asm_gfx12.c src/codeobj.c)
add_library(kiln::asm ALIAS kiln_asm)
set_target_properties(kiln_asm PROPERTIES EXPORT_NAME asm)
target_include_directories(kiln_asm PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(kiln_asm PUBLIC c_std_11)
target_compile_options(kiln_asm PRIVATE -Wall -Wextra -Wpedantic -Werror)

add_library(kiln_ir
            src/ir.c
            src/ir_opt.c
            src/ir_gfx11_hazard.c
            src/ir_gfx11.c
            src/ir_gfx9_hazard.c
            src/ir_gfx9.c
            src/ir_ptx_validate.c
            src/ir_ptx.c
            src/ir_air.c
            src/codeobj_apple.c
            src/ir_parse.c
            src/ir_aie2p.c)
add_library(kiln::ir ALIAS kiln_ir)
set_target_properties(kiln_ir PROPERTIES EXPORT_NAME ir)
target_include_directories(kiln_ir PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(kiln_ir PUBLIC c_std_11)
target_compile_options(kiln_ir PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(kiln_ir PRIVATE kiln_asm kiln_npu)

add_executable(kiln-cc tools/kiln_cc.c)
target_link_libraries(kiln-cc PRIVATE kiln_ir)
target_compile_options(kiln-cc PRIVATE -Wall -Wextra -Wpedantic -Werror)

add_executable(kiln-ir-opt-test tests/ir_opt.c)
target_link_libraries(kiln-ir-opt-test PRIVATE kiln_ir)
target_compile_options(kiln-ir-opt-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME ir-opt COMMAND kiln-ir-opt-test)

add_executable(kiln-ir-gfx11-hazard-test tests/ir_gfx11_hazard.c)
target_link_libraries(kiln-ir-gfx11-hazard-test PRIVATE kiln_ir)
target_compile_options(kiln-ir-gfx11-hazard-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME ir-gfx11-hazard COMMAND kiln-ir-gfx11-hazard-test)

add_executable(kiln-ir-gfx9-hazard-test tests/ir_gfx9_hazard.c)
target_link_libraries(kiln-ir-gfx9-hazard-test PRIVATE kiln_ir)
target_compile_options(kiln-ir-gfx9-hazard-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME ir-gfx9-hazard COMMAND kiln-ir-gfx9-hazard-test)

add_executable(kiln-ir-ptx-validate-test tests/ir_ptx_validate.c)
target_link_libraries(kiln-ir-ptx-validate-test PRIVATE kiln_ir)
target_compile_options(kiln-ir-ptx-validate-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME ir-ptx-validate COMMAND kiln-ir-ptx-validate-test)

add_executable(kiln-apple-codeobj-test tests/apple_codeobj.c)
target_link_libraries(kiln-apple-codeobj-test PRIVATE kiln_ir)
target_compile_options(kiln-apple-codeobj-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME apple-codeobj COMMAND kiln-apple-codeobj-test)

add_executable(kiln-ir-compile-test tests/ir_compile.c)
target_link_libraries(kiln-ir-compile-test PRIVATE kiln_ir kiln_npu)
target_compile_options(kiln-ir-compile-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME ir-compile COMMAND kiln-ir-compile-test)

add_test(NAME ir-cc-cli
         COMMAND ${CMAKE_COMMAND}
                 -DCC=$<TARGET_FILE:kiln-cc>
                 -DOUT=${CMAKE_CURRENT_BINARY_DIR}/ir-cc-cli
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/ir_cc_cli.cmake)

add_executable(kiln-asm-encode-test tests/asm_encode.c)
add_executable(kiln-asm-gfx9-encode-test tests/asm_gfx9_encode.c)
add_executable(kiln-asm-gfx12-encode-test tests/asm_gfx12_encode.c)

add_executable(kiln-as tools/kiln_as.c)
target_link_libraries(kiln-as PRIVATE kiln_asm)
target_compile_options(kiln-as PRIVATE -Wall -Wextra -Wpedantic -Werror)

add_executable(kiln-codeobj-test tests/codeobj.c)
# Build-generated fixtures; tests read them before tests/fixtures.
set(KILN_GENERATED_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/fixtures)
target_include_directories(kiln-codeobj-test PRIVATE include)
target_link_libraries(kiln-codeobj-test PRIVATE kiln_asm)
target_compile_options(kiln-codeobj-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME codeobj-toolchain COMMAND kiln-codeobj-test
         ${CMAKE_CURRENT_SOURCE_DIR}/tests/kernels ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures)
target_include_directories(kiln-asm-encode-test PRIVATE include tests)
target_compile_options(kiln-asm-encode-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(kiln-asm-encode-test PRIVATE kiln_asm)
add_test(NAME asm-encode COMMAND kiln-asm-encode-test)
target_include_directories(kiln-asm-gfx9-encode-test PRIVATE include tests)
target_compile_options(kiln-asm-gfx9-encode-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(kiln-asm-gfx9-encode-test PRIVATE kiln_asm)
add_test(NAME asm-gfx9-encode COMMAND kiln-asm-gfx9-encode-test)
target_include_directories(kiln-asm-gfx12-encode-test PRIVATE include tests)
target_compile_options(kiln-asm-gfx12-encode-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(kiln-asm-gfx12-encode-test PRIVATE kiln_asm)
add_test(NAME asm-gfx12-encode COMMAND kiln-asm-gfx12-encode-test)

add_library(kiln::gpu ALIAS kiln_gpu)
set_target_properties(kiln_gpu PROPERTIES EXPORT_NAME gpu)
target_include_directories(kiln_gpu PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(kiln_gpu PUBLIC c_std_11)
target_compile_options(kiln_gpu PRIVATE -Wall -Wextra -Wpedantic -Werror)

add_library(kiln_kfd src/kfd.c)
add_library(kiln::kfd ALIAS kiln_kfd)
set_target_properties(kiln_kfd PROPERTIES EXPORT_NAME kfd)
target_include_directories(kiln_kfd PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(kiln_kfd PUBLIC c_std_11)
target_compile_options(kiln_kfd PRIVATE -Wall -Wextra -Wpedantic -Werror)

# kiln_gpu routes kernels that need a private (scratch) segment through the
# KFD AQL queue, so it calls into kiln_kfd. Only that direction exists:
# src/kfd.c does not call kiln_gpu, so kiln_kfd's `PUBLIC kiln_gpu` edge
# is dropped to keep the two shared libraries out of a generate-time cycle.
target_link_libraries(kiln_gpu PRIVATE kiln_kfd ${CMAKE_DL_LIBS} pthread)

add_executable(kiln-nv-qmd-abi-test tests/nv_qmd_abi.c)
target_link_libraries(kiln-nv-qmd-abi-test PRIVATE kiln_gpu)
target_compile_options(kiln-nv-qmd-abi-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME nv-qmd-abi COMMAND kiln-nv-qmd-abi-test)

add_executable(kiln-nv-cubin-parse-test tests/nv_cubin_parse.c)
target_link_libraries(kiln-nv-cubin-parse-test PRIVATE kiln_gpu)
target_compile_options(kiln-nv-cubin-parse-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME nv-cubin-parse COMMAND kiln-nv-cubin-parse-test)

add_executable(kiln-nv-spark-live-test tests/nv_spark_live.c)
target_link_libraries(kiln-nv-spark-live-test PRIVATE kiln_gpu kiln_ir kiln_ops kiln_coll m)
target_compile_options(kiln-nv-spark-live-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME nv-spark-live COMMAND kiln-nv-spark-live-test)
set_tests_properties(nv-spark-live PROPERTIES SKIP_RETURN_CODE 77)

add_library(kiln_hetero src/hetero.c)
add_library(kiln::hetero ALIAS kiln_hetero)
set_target_properties(kiln_hetero PROPERTIES EXPORT_NAME hetero)
target_include_directories(kiln_hetero PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(kiln_hetero PUBLIC c_std_11)
target_compile_options(kiln_hetero PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(kiln_hetero PUBLIC kiln_gpu kiln_npu)

add_library(kiln_coll src/coll.c src/coll_ipc.c src/coll_rdma.c)
add_library(kiln::coll ALIAS kiln_coll)
set_target_properties(kiln_coll PROPERTIES EXPORT_NAME coll)
target_include_directories(kiln_coll PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(kiln_coll PUBLIC c_std_11)
target_compile_options(kiln_coll PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(kiln_coll PUBLIC kiln_gpu kiln_kfd PRIVATE kiln_asm kiln_ir ${CMAKE_DL_LIBS} pthread m)

add_library(kiln_ops
            src/ops.c
            src/ops_gemm.c
            src/ops_loss.c
            src/ops_attn_norm.c
            src/ops_opt.c
            src/ops_qat_rlvr.c
            src/ops_v3_advanced.c
            src/ops_kv_compress.c
            src/ops_nv_gemm.c
            src/ops_nv_loss.c
            src/ops_nv_attn_norm.c
            src/ops_nv_opt.c
            src/ops_nv_qat_rlvr.c
            src/ops_nv_v3_advanced.c
            src/ops_nv_kv_compress.c
            src/ops_nv_fast.c)
add_library(kiln::ops ALIAS kiln_ops)
set_target_properties(kiln_ops PROPERTIES EXPORT_NAME ops)
target_include_directories(kiln_ops PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(kiln_ops PUBLIC c_std_11)
target_compile_options(kiln_ops PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(kiln_ops PUBLIC kiln_gpu kiln_kfd PRIVATE kiln_asm kiln_ir m)

add_executable(kiln-ops-compile-test tests/ops_compile.c)
target_link_libraries(kiln-ops-compile-test PRIVATE kiln_ops kiln_coll m)
target_compile_options(kiln-ops-compile-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME ops-compile COMMAND kiln-ops-compile-test)

add_executable(kiln-ops-live-test tests/ops_live.c)
target_link_libraries(kiln-ops-live-test PRIVATE kiln_ops kiln_kfd m)
target_compile_options(kiln-ops-live-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME ops-live COMMAND kiln-ops-live-test)
add_executable(kiln-ops-v3-live-test tests/ops_v3_live.c)
target_link_libraries(kiln-ops-v3-live-test PRIVATE kiln_ops kiln_gpu kiln_kfd m)
add_test(NAME ops-v3-live COMMAND kiln-ops-v3-live-test)
set_tests_properties(ops-v3-live PROPERTIES SKIP_RETURN_CODE 77)
set_tests_properties(ops-live PROPERTIES SKIP_RETURN_CODE 77)

add_executable(kiln-coll-live-test tests/coll_live.c)
target_link_libraries(kiln-coll-live-test PRIVATE kiln_coll kiln_kfd m)
target_compile_options(kiln-coll-live-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME coll-live COMMAND kiln-coll-live-test)
set_tests_properties(coll-live PROPERTIES SKIP_RETURN_CODE 77)

add_executable(kiln-coll-ipc-test tests/coll_ipc.c)
target_link_libraries(kiln-coll-ipc-test PRIVATE kiln_coll kiln_kfd m)
target_compile_options(kiln-coll-ipc-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME coll-ipc COMMAND kiln-coll-ipc-test)
set_tests_properties(coll-ipc PROPERTIES SKIP_RETURN_CODE 77)

add_executable(kiln-coll-rdma-test tests/coll_rdma.c)
target_link_libraries(kiln-coll-rdma-test PRIVATE kiln_coll kiln_ops pthread m)
target_compile_options(kiln-coll-rdma-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME coll-rdma COMMAND kiln-coll-rdma-test)
set_tests_properties(coll-rdma PROPERTIES SKIP_RETURN_CODE 77)

add_executable(kiln-ops-train-e2e-test tests/ops_train_e2e.c)
target_link_libraries(kiln-ops-train-e2e-test PRIVATE kiln_ops kiln_coll kiln_kfd m)
target_compile_options(kiln-ops-train-e2e-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME ops-train-e2e COMMAND kiln-ops-train-e2e-test)
set_tests_properties(ops-train-e2e PROPERTIES SKIP_RETURN_CODE 77)

add_executable(kiln-aie2p-as tools/kiln_aie2p_as.c)
target_link_libraries(kiln-aie2p-as PRIVATE kiln_npu)
target_compile_options(kiln-aie2p-as PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-aie2p-objdump tools/kiln_aie2p_objdump.c)
target_link_libraries(kiln-aie2p-objdump PRIVATE kiln_npu)
target_compile_options(kiln-aie2p-objdump PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-pdi tools/kiln_npu_pdi.c)
target_link_libraries(kiln-npu-pdi PRIVATE kiln_npu)
target_compile_options(kiln-npu-pdi PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-cdo tools/kiln_npu_cdo.c)
add_executable(kiln-npu-insts tools/kiln_npu_insts.c)
target_link_libraries(kiln-npu-insts PRIVATE kiln_npu)
target_compile_options(kiln-npu-insts PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-dump tools/kiln_npu_dump.c)
target_link_libraries(kiln-npu-dump PRIVATE kiln_npu)
target_compile_options(kiln-npu-dump PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-dump-test tests/npu_dump.c)
target_link_libraries(kiln-npu-dump-test PRIVATE kiln_npu)
target_compile_options(kiln-npu-dump-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(kiln-npu-cdo PRIVATE kiln_npu)
target_compile_options(kiln-npu-cdo PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-pdi-test tests/npu_pdi.c)
target_link_libraries(kiln-npu-pdi-test PRIVATE kiln_npu)
target_compile_options(kiln-npu-pdi-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-pdi COMMAND kiln-npu-pdi-test)
set_tests_properties(npu-pdi PROPERTIES ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1")
add_executable(kiln-npu-cdo-test tests/npu_cdo.c)
add_executable(kiln-npu-insts-test tests/npu_insts.c)
target_link_libraries(kiln-npu-insts-test PRIVATE kiln_npu)
target_compile_options(kiln-npu-insts-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-insts COMMAND kiln-npu-insts-test)
add_executable(kiln-npu-resources-test tests/npu_resources.c)
target_link_libraries(kiln-npu-resources-test PRIVATE kiln_npu)
target_compile_options(kiln-npu-resources-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-resources COMMAND kiln-npu-resources-test)
add_executable(kiln-npu-route-model-test tests/npu_route_model.c)
target_link_libraries(kiln-npu-route-model-test PRIVATE kiln_npu)
target_compile_options(kiln-npu-route-model-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-route-model COMMAND kiln-npu-route-model-test)
add_executable(kiln-npu-route-test tests/npu_route.c)
target_link_libraries(kiln-npu-route-test PRIVATE kiln_npu)
target_compile_options(kiln-npu-route-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-route COMMAND kiln-npu-route-test)
add_executable(kiln-npu-runtime tools/kiln_npu_runtime.c)
target_link_libraries(kiln-npu-runtime PRIVATE kiln_npu)
target_compile_options(kiln-npu-runtime PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-irgen tools/kiln_npu_irgen.c)
target_link_libraries(kiln-npu-irgen PRIVATE kiln_npu)
target_compile_options(kiln-npu-irgen PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-irgen-test tests/npu_irgen.c)
target_link_libraries(kiln-npu-irgen-test PRIVATE kiln_npu)
target_compile_options(kiln-npu-irgen-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-irgen COMMAND kiln-npu-irgen-test)
set_tests_properties(npu-irgen PROPERTIES ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1")

add_executable(kiln-npu-runtime-test tests/npu_runtime.c)
target_link_libraries(kiln-npu-runtime-test PRIVATE kiln_npu)
target_compile_options(kiln-npu-runtime-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-runtime COMMAND kiln-npu-runtime-test)
set_tests_properties(npu-runtime PROPERTIES ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1")

add_executable(kiln-npu-placed-test tests/npu_placed.c)
target_link_libraries(kiln-npu-placed-test PRIVATE kiln_npu)
target_compile_options(kiln-npu-placed-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-placed COMMAND kiln-npu-placed-test)
set_tests_properties(npu-placed PROPERTIES ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1")
add_test(NAME npu-dump COMMAND kiln-npu-dump-test)
set_tests_properties(npu-dump PROPERTIES ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1")
set_tests_properties(npu-insts PROPERTIES ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1")
target_link_libraries(kiln-npu-cdo-test PRIVATE kiln_npu)
target_compile_options(kiln-npu-cdo-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-cdo COMMAND kiln-npu-cdo-test)
set_tests_properties(npu-cdo PROPERTIES ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1")
add_test(NAME npu-kernel-build-cli
         COMMAND ${CMAKE_COMMAND}
                 -DAS=$<TARGET_FILE:kiln-aie2p-as>
                 -DCDO=$<TARGET_FILE:kiln-npu-cdo>
                 -DPDI=$<TARGET_FILE:kiln-npu-pdi>
                 -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/tests/aie2p/vector_scalar_add.s
                 -DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/npu_vector_add_cdo/input_physical.mlir
                 -DELFS=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/npu_vector_add_cdo/elfs.bin
                 -DREF=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/npu_vector_add.pdi
                 -DOUT=${CMAKE_CURRENT_BINARY_DIR}/npu-kernel-build
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/aie2p/kernel_build.cmake)

add_executable(kiln-npu-asm-test tests/npu_asm.c)
target_link_libraries(kiln-npu-asm-test PRIVATE kiln_npu)
target_compile_options(kiln-npu-asm-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-asm COMMAND kiln-npu-asm-test)
set_tests_properties(npu-asm PROPERTIES ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1")
# The CLI end to end: assemble the vector-add core and compare with the
# vendor .text, then check that a bad option is refused.
add_test(NAME npu-aie2p-as-cli
         COMMAND ${CMAKE_COMMAND}
                 -DAS=$<TARGET_FILE:kiln-aie2p-as>
                 -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/tests/aie2p/vector_scalar_add.s
                 -DREF=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/aie2p/vector_scalar_add_text.bin
                 -DOUT=${CMAKE_CURRENT_BINARY_DIR}/vector_scalar_add.bin
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/aie2p/cli.cmake)

# The objdump CLI disassembles a raw program and a vendor ELF; each listing
# must reassemble to the same bytes.
# Run kiln-aie2p-as --check: the correctly spaced program assembles, the
# shortened one and a loop with a hazard on its taken branch are refused.
add_test(NAME npu-aie2p-hazard-cli
         COMMAND ${CMAKE_COMMAND}
                 -DAS=$<TARGET_FILE:kiln-aie2p-as>
                 -DOK=${CMAKE_CURRENT_SOURCE_DIR}/tests/aie2p/hazard_ok.s
                 -DSHORT=${CMAKE_CURRENT_SOURCE_DIR}/tests/aie2p/hazard_short.s
                 -DBRANCH=${CMAKE_CURRENT_SOURCE_DIR}/tests/aie2p/hazard_branch.s
                 -DOUT=${CMAKE_CURRENT_BINARY_DIR}/npu-aie2p-hazard.elf
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/aie2p/hazard.cmake)

add_test(NAME npu-aie2p-objdump-cli
         COMMAND ${CMAKE_COMMAND}
                 -DOBJDUMP=$<TARGET_FILE:kiln-aie2p-objdump>
                 -DAS=$<TARGET_FILE:kiln-aie2p-as>
                 -DRAW=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/aie2p/vector_scalar_add_text.bin
                 -DELF=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/aie2p/swiglu_8x/core_0_2.elf
                 -DGOLDEN=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/aie2p/swiglu_8x/core_0_2.s
                 -DOUT=${CMAKE_CURRENT_BINARY_DIR}/npu-aie2p-objdump-cli
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/aie2p/objdump.cmake)

# Build every NPU design the hardware tests run from sources in this tree:
# tests/npu_designs/<design> holds the placed physical IR and the core
# listings (imported with tools/npu/import_design.py). The in-repo assembler,
# CDO writer, PDI packer and runtime compiler turn them into the PDI and
# instruction stream; tests read these generated images ahead of the
# checked-in fixtures, and npu-design-<design> requires each PDI and
# instruction stream to equal the vendor-built fixture byte for byte.
# Each entry is <design>=<fixture name>; several fixtures can share a design.
set(kiln_npu_designs
  attn_pv_bf16=npu_attn_pv_bf16
  attn_qk_bf16=npu_attn_qk_bf16
  gemm=npu_gemm
  gemm_4096_i8=npu_gemm_4096_i8
  llm_matmul_bf16=npu_llm_matmul_bf16
  passthrough=npu_passthrough
  softmax=npu_softmax
  rmsnorm=npu_rmsnorm_bf16
  rope_bf16=npu_rope_bf16
  swiglu=npu_swiglu
  swiglu_hang=npu_swiglu_hang
  vector_add=npu_vector_add
  whole_array_bf16=npu_whole_array_bf16
  whole_array_bf16_rect=npu_whole_array_bf16_rect
  whole_array_i8=npu_whole_array_i8)
set(kiln_generated_images)
set(kiln_built_designs)
foreach(entry IN LISTS kiln_npu_designs)
  string(REGEX REPLACE "=.*" "" design "${entry}")
  string(REGEX REPLACE "^[^=]*=" "" fixture "${entry}")
  set(source ${CMAKE_CURRENT_SOURCE_DIR}/tests/npu_designs/${design})
  if(NOT design IN_LIST kiln_built_designs)
    # include() does not reset a variable, so clear it first: otherwise a
    # cores.cmake with a misspelled variable name inherits the previous
    # design's core set and builds a wrongly-placed image instead of failing.
    unset(KILN_DESIGN_CORES)
    include(${source}/cores.cmake)
    # A design whose cores.cmake leaves KILN_DESIGN_CORES empty is DMA-only
    # (its image has no compute-tile program); say so explicitly rather than
    # letting an empty core set pass as a compute image.
    if(KILN_DESIGN_CORES)
      set(design_dma_only "")
    else()
      # Only a design that says so is DMA-only; an empty list anywhere else is
      # a broken cores.cmake and must not configure as a compute-less image.
      file(STRINGS ${source}/cores.cmake design_dma_marker REGEX "^# *DMA-only")
      if(NOT design_dma_marker)
        message(FATAL_ERROR "${design}: cores.cmake left KILN_DESIGN_CORES "
                            "empty without a '# DMA-only design' marker")
      endif()
      set(design_dma_only "DMA_ONLY")
    endif()
    # Vendor core programs are software pipelined: they read registers one
    # iteration late on purpose, which the hazard check cannot tell apart.
    kiln_add_npu_kernel(kiln-design-${design}
      ${design_dma_only}
      CORES ${KILN_DESIGN_CORES}
      IR ${source}/input_physical.mlir
      OUTPUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/npu-designs/${design}
      NO_HAZARD_CHECK
      DEPENDS kiln-aie2p-as kiln-npu-runtime kiln-npu-cdo kiln-npu-pdi kiln-npu-insts)
    list(APPEND kiln_built_designs ${design})
    set(design_pdi_${design} ${kiln-design-${design}_PDI})
    set(design_insts_${design} ${kiln-design-${design}_INSTS})
  endif()
  set(pdi ${KILN_GENERATED_FIXTURES}/${fixture}.pdi)
  set(insts ${KILN_GENERATED_FIXTURES}/${fixture}.insts.bin)
  add_custom_command(OUTPUT ${pdi} ${insts}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${KILN_GENERATED_FIXTURES}
    COMMAND ${CMAKE_COMMAND} -E copy ${design_pdi_${design}} ${pdi}
    COMMAND ${CMAKE_COMMAND} -E copy ${design_insts_${design}} ${insts}
    DEPENDS ${design_pdi_${design}} ${design_insts_${design}} kiln-design-${design}
    COMMENT "Publishing NPU image ${fixture}"
    VERBATIM)
  list(APPEND kiln_generated_images ${pdi} ${insts})
  foreach(kind pdi insts.bin)
    set(vendor ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/${fixture}.${kind})
    if(EXISTS ${vendor})
      add_test(NAME npu-design-${fixture}-${kind}
               COMMAND ${CMAKE_COMMAND} -E compare_files
                       ${KILN_GENERATED_FIXTURES}/${fixture}.${kind} ${vendor})
    endif()
  endforeach()
endforeach()
add_custom_target(kiln-generated-fixtures ALL DEPENDS ${kiln_generated_images})

add_executable(kiln-npu-smoke tests/npu_smoke.c)
target_link_libraries(kiln-npu-smoke PRIVATE kiln_npu)
# Build NPU images from custom core assembly with the in-repo toolchain at
# build time and embed them, so the custom-kernel tests run what this build
# produced. Each checks its own arithmetic, which no vendor image computes.
# Extra arguments after expect are CORES entries (<col,row>=<file in
# tests/aie2p>) for a multi-core design; the design is then
# tests/fixtures/npu_irgen/<core>/placed.mlir. A leading BF16 argument
# treats each word as two bf16 lanes and expect as a float expression of x.
function(kiln_custom_kernel_test test name core expect)
  set(dir ${CMAKE_CURRENT_BINARY_DIR}/custom-kernel-${name})
  set(design vector_scalar_add_asm)
  set(programs CORE ${CMAKE_CURRENT_SOURCE_DIR}/tests/aie2p/${core})
  set(lanes)
  set(cores ${ARGN})
  if(cores AND "${ARGV4}" STREQUAL "BF16")
    set(lanes KERNEL_BF16)
    list(REMOVE_AT cores 0)
  endif()
  if(cores)
    set(design ${core})
    set(programs CORES)
    foreach(spec IN LISTS cores)
      string(REGEX REPLACE "=.*" "" tile "${spec}")
      string(REGEX REPLACE "^[^=]*=" "" file "${spec}")
      list(APPEND programs "${tile}=${CMAKE_CURRENT_SOURCE_DIR}/tests/aie2p/${file}")
    endforeach()
  endif()
  kiln_add_npu_kernel(kiln-custom-${name}
    ${programs}
    PLACED ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/npu_irgen/${design}/placed.mlir
    OUTPUT_DIR ${dir}
    HEADER ${dir}/kernel.h
    SYMBOL kiln_test_${name}
    DEPENDS kiln-aie2p-as kiln-npu-irgen kiln-npu-runtime kiln-npu-cdo kiln-npu-pdi kiln-npu-insts)
  add_executable(kiln-npu-custom-${name}-test tests/npu_custom_kernel.c ${dir}/kernel.h)
  add_dependencies(kiln-npu-custom-${name}-test kiln-custom-${name})
  target_compile_definitions(kiln-npu-custom-${name}-test PRIVATE
    "KERNEL_HEADER=\"${dir}/kernel.h\"" KERNEL_SYMBOL=kiln_test_${name}
    "KERNEL_EXPECT=${expect}" "KERNEL_SOURCE=\"${core}\"" ${lanes})
  target_link_libraries(kiln-npu-custom-${name}-test PRIVATE kiln_npu)
  target_compile_options(kiln-npu-custom-${name}-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME ${test} COMMAND kiln-npu-custom-${name}-test)
  set_tests_properties(${test} PROPERTIES SKIP_RETURN_CODE 77)
endfunction()
kiln_custom_kernel_test(npu-custom-kernel add3 vector_scalar_add3.s "x + 3u")
kiln_custom_kernel_test(npu-custom-square square7 square_plus7.s "x * x + 7u")
kiln_custom_kernel_test(npu-custom-bf16 bf16sqadd bf16_square_add.s "x * x + x" BF16)

# A from-scratch bf16 matrix-vector core (y = W * x, 256x64) with its own
# three-buffer host harness.
set(kiln_matvec_dir ${CMAKE_CURRENT_BINARY_DIR}/custom-kernel-matvec-bf16)
kiln_add_npu_kernel(kiln-custom-matvec-bf16
  CORE ${CMAKE_CURRENT_SOURCE_DIR}/tests/aie2p/matvec_bf16.s
  PLACED ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/npu_irgen/matvec_bf16/placed.mlir
  OUTPUT_DIR ${kiln_matvec_dir}
  HEADER ${kiln_matvec_dir}/kernel.h
  SYMBOL kiln_test_matvec_bf16
  DEPENDS kiln-aie2p-as kiln-npu-irgen kiln-npu-runtime kiln-npu-cdo kiln-npu-pdi kiln-npu-insts)
add_executable(kiln-npu-matvec-bf16-test tests/npu_matvec_bf16.c ${kiln_matvec_dir}/kernel.h)
add_dependencies(kiln-npu-matvec-bf16-test kiln-custom-matvec-bf16)
target_compile_definitions(kiln-npu-matvec-bf16-test PRIVATE
  "KERNEL_HEADER=\"${kiln_matvec_dir}/kernel.h\"" KERNEL_SYMBOL=kiln_test_matvec_bf16)
target_link_libraries(kiln-npu-matvec-bf16-test PRIVATE kiln_npu)
target_compile_options(kiln-npu-matvec-bf16-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-matvec-bf16 COMMAND kiln-npu-matvec-bf16-test)
set_tests_properties(npu-matvec-bf16 PROPERTIES SKIP_RETURN_CODE 77)
kiln_custom_kernel_test(npu-custom-pipeline pipeline2 pipeline2_asm "2u * (x * x + 7u) + 3u"
  0,2=pipeline_stage1.s 0,3=pipeline_stage2.s)
add_executable(kiln-npu-passthrough-test tests/npu_passthrough.c)
target_link_libraries(kiln-npu-passthrough-test PRIVATE kiln_npu)
target_compile_options(kiln-npu-passthrough-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-gemm-test tests/npu_gemm.c)
target_link_libraries(kiln-npu-gemm-test PRIVATE kiln_npu)
target_compile_options(kiln-npu-gemm-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-rmsnorm-test tests/npu_rmsnorm.c)
target_link_libraries(kiln-npu-rmsnorm-test PRIVATE kiln_npu m)
target_compile_options(kiln-npu-rmsnorm-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-softmax-test tests/npu_softmax.c)
target_link_libraries(kiln-npu-softmax-test PRIVATE kiln_npu m)
target_compile_options(kiln-npu-softmax-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-chained-test tests/npu_chained.c)
target_link_libraries(kiln-npu-chained-test PRIVATE kiln_npu m)
target_compile_options(kiln-npu-chained-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-whole-array-test tests/npu_whole_array.c)
target_link_libraries(kiln-npu-whole-array-test PRIVATE kiln_npu)
target_compile_options(kiln-npu-whole-array-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-whole-array-bf16-test tests/npu_whole_array_bf16.c)
target_link_libraries(kiln-npu-whole-array-bf16-test PRIVATE kiln_npu m)
target_compile_options(kiln-npu-whole-array-bf16-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-whole-array-bf16-rect-test tests/npu_whole_array_bf16_rect.c)
target_link_libraries(kiln-npu-whole-array-bf16-rect-test PRIVATE kiln_npu m)
target_compile_options(kiln-npu-whole-array-bf16-rect-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-llm-matmul-bf16-test tests/npu_llm_matmul_bf16.c)
target_link_libraries(kiln-npu-llm-matmul-bf16-test PRIVATE kiln_npu m)
target_compile_options(kiln-npu-llm-matmul-bf16-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-gemm-4096-test tests/npu_gemm_4096.c)
target_link_libraries(kiln-npu-gemm-4096-test PRIVATE kiln_npu)
target_compile_options(kiln-npu-gemm-4096-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-swiglu-test tests/npu_swiglu.c)
target_link_libraries(kiln-npu-swiglu-test PRIVATE kiln_npu m)
target_compile_options(kiln-npu-swiglu-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-rope-test tests/npu_rope.c)
target_link_libraries(kiln-npu-rope-test PRIVATE kiln_npu m)
target_compile_options(kiln-npu-rope-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-pipeline-test tests/npu_pipeline.c)
target_link_libraries(kiln-npu-pipeline-test PRIVATE kiln_npu m)
target_compile_options(kiln-npu-pipeline-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-parallel-test tests/npu_parallel.c)
target_link_libraries(kiln-npu-parallel-test PRIVATE kiln_npu)
target_compile_options(kiln-npu-parallel-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-cmd-chain-test tests/npu_cmd_chain.c)
target_link_libraries(kiln-npu-cmd-chain-test PRIVATE kiln_npu)
target_compile_options(kiln-npu-cmd-chain-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-layer-chain-test tests/npu_layer_chain.c)
target_link_libraries(kiln-npu-layer-chain-test PRIVATE kiln_npu m)
target_compile_options(kiln-npu-layer-chain-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-attention-chain-test tests/npu_attention_chain.c)
target_link_libraries(kiln-npu-attention-chain-test PRIVATE kiln_npu m)
target_compile_options(kiln-npu-attention-chain-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-attention-full-test tests/npu_attention_full.c)
target_link_libraries(kiln-npu-attention-full-test PRIVATE kiln_npu m)
target_compile_options(kiln-npu-attention-full-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-recovery-test tests/npu_recovery.c)
target_link_libraries(kiln-npu-recovery-test PRIVATE kiln_npu)
target_compile_options(kiln-npu-recovery-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-debug-buffer-test tests/npu_debug_buffer.c)
target_link_libraries(kiln-npu-debug-buffer-test PRIVATE kiln_npu)
target_compile_options(kiln-npu-debug-buffer-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-gpu-smoke tests/gpu_smoke.c)
target_link_libraries(kiln-gpu-smoke PRIVATE kiln_gpu)
add_executable(kiln-gpu-kfd-queue-test tests/gpu_kfd_queue.c)
add_executable(kiln-kfd-abi-test tests/kfd_abi.c)
target_link_libraries(kiln-kfd-abi-test PRIVATE kiln_kfd)
target_compile_options(kiln-kfd-abi-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(kiln-gpu-kfd-queue-test PRIVATE kiln_kfd kiln_gpu)
target_compile_options(kiln-gpu-kfd-queue-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-gpu-dispatch-test tests/gpu_dispatch.c)
target_link_libraries(kiln-gpu-dispatch-test PRIVATE kiln_gpu)
add_executable(kiln-kfd-sdma-test tests/kfd_sdma.c)
target_link_libraries(kiln-kfd-sdma-test PRIVATE kiln_kfd kiln_gpu)
target_compile_options(kiln-kfd-sdma-test PRIVATE -Wall -Wextra -Wpedantic -Werror)

add_executable(kiln-gpu-xgmi-p2p-test tests/gpu_xgmi_p2p.c)
target_link_libraries(kiln-gpu-xgmi-p2p-test PRIVATE kiln_kfd kiln_gpu)
target_compile_options(kiln-gpu-xgmi-p2p-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-gpu-userq-test tests/gpu_userq.c)
target_link_libraries(kiln-gpu-userq-test PRIVATE kiln_gpu)
target_compile_options(kiln-gpu-userq-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-gpu-fill-test tests/gpu_fill.c)
target_link_libraries(kiln-gpu-fill-test PRIVATE kiln_gpu)
target_compile_options(kiln-gpu-fill-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-gpu-npu-dmabuf-test tests/gpu_npu_dmabuf.c)
target_link_libraries(kiln-gpu-npu-dmabuf-test PRIVATE kiln_gpu kiln_npu)
target_compile_options(kiln-gpu-npu-dmabuf-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-gpu-npu-pipeline-test tests/gpu_npu_pipeline.c)
target_link_libraries(kiln-gpu-npu-pipeline-test PRIVATE kiln_gpu kiln_npu)
target_compile_options(kiln-gpu-npu-pipeline-test PRIVATE -Wall -Wextra -Wpedantic -Werror)

# GPU kernels are built by the in-repo toolchain (kiln-as), so the GPU tests
# need neither clang nor ld.lld. The v4/v5 variants exist to exercise the
# loader against the layouts clang emits; they are built only when clang is
# available.
set(KILN_KERNEL_OUTPUTS)
foreach(name vadd pair scratch local grid2d matvec)
    kiln_add_gpu_kernel(kiln-kernel-${name}
        SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/tests/kernels/${name}.kiln.s
        OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/${name}.co
        DEPENDS kiln-as)
    list(APPEND KILN_KERNEL_OUTPUTS ${kiln-kernel-${name}_CODE_OBJECT})
endforeach()

find_program(CLANG_EXECUTABLE NAMES clang-18 clang-17 clang)
find_program(LLD_EXECUTABLE NAMES ld.lld-18 ld.lld-17 ld.lld)
if(CLANG_EXECUTABLE AND LLD_EXECUTABLE)
    foreach(version 4 5)
        set(obj ${CMAKE_CURRENT_BINARY_DIR}/vadd_v${version}.o)
        set(co ${CMAKE_CURRENT_BINARY_DIR}/vadd_v${version}.co)
        add_custom_command(OUTPUT ${co}
            COMMAND ${CLANG_EXECUTABLE} -x cl -cl-std=CL2.0 -target amdgcn-amd-amdhsa
                    -mcpu=gfx1151 -nogpulib -O2 -mcode-object-version=${version}
                    -c ${CMAKE_CURRENT_SOURCE_DIR}/tests/kernels/vadd.cl -o ${obj}
            COMMAND ${LLD_EXECUTABLE} -shared -o ${co} ${obj}
            DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/kernels/vadd.cl
            COMMENT "Compiling code object version ${version}")
        list(APPEND KILN_KERNEL_OUTPUTS ${co})
    endforeach()
    set(KILN_HAVE_CLANG_KERNELS TRUE)
endif()

# ---------------------------------------------------------------------------
# kiln GPU module logic, host-verified (PLAN-driver.md Phase 3b).
#
# The kernel module (driver/kiln_gpu, built by tools/build-gpu-module.sh)
# cannot run without hardware. Its hardware-independent logic - IP-discovery
# table parsing, BAR/VRAM address math, the DRM render-node minor and the
# /dev/kfd ABI - is therefore compiled a second time, here, against the host
# shim in driver/kiln_gpu/shim, and unit-tested as drv-gpu-* tests. The shim
# is not on the kernel include path, so the module build is unaffected.
# ---------------------------------------------------------------------------
set(KILN_GPU_LOGIC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/driver/kiln_gpu)
add_library(kiln_gpu_logic STATIC
    ${KILN_GPU_LOGIC_DIR}/kiln_gpu_discovery.c
    ${KILN_GPU_LOGIC_DIR}/kiln_gpu_gmc.c
    ${KILN_GPU_LOGIC_DIR}/kiln_gpu_mem.c
    ${KILN_GPU_LOGIC_DIR}/kiln_gpu_gfx.c
    ${KILN_GPU_LOGIC_DIR}/kiln_gpu_drm.c
    ${KILN_GPU_LOGIC_DIR}/kiln_gpu_kfd.c
    ${KILN_GPU_LOGIC_DIR}/shim/kiln_stubs.c)
target_include_directories(kiln_gpu_logic PUBLIC
    ${KILN_GPU_LOGIC_DIR} ${KILN_GPU_LOGIC_DIR}/shim)
target_compile_options(kiln_gpu_logic PRIVATE -Wall -Wextra -Wno-unused-parameter)

foreach(t discovery address drm kfd)
    add_executable(kiln-drv-gpu-${t}-test tests/drv-gpu-${t}.c)
    target_link_libraries(kiln-drv-gpu-${t}-test PRIVATE kiln_gpu_logic)
    target_compile_options(kiln-drv-gpu-${t}-test PRIVATE -Wall -Wextra -Werror)
    add_test(NAME drv-gpu-${t} COMMAND kiln-drv-gpu-${t}-test)
endforeach()
add_custom_target(kiln-kernel-code DEPENDS ${KILN_KERNEL_OUTPUTS})
add_executable(kiln-gpu-kernel-test tests/gpu_kernel.c)
add_dependencies(kiln-gpu-kernel-test kiln-kernel-code)
target_link_libraries(kiln-gpu-kernel-test PRIVATE kiln_gpu)
add_executable(kiln-gpu-multi-kernel-test tests/gpu_multi_kernel.c)
add_dependencies(kiln-gpu-multi-kernel-test kiln-kernel-code)
target_link_libraries(kiln-gpu-multi-kernel-test PRIVATE kiln_gpu)
add_executable(kiln-gpu-scratch-test tests/gpu_scratch_guard.c)
add_dependencies(kiln-gpu-scratch-test kiln-kernel-code)
target_link_libraries(kiln-gpu-scratch-test PRIVATE kiln_gpu)
add_executable(kiln-gpu-kfd-dispatch-test tests/gpu_kfd_dispatch.c)
add_dependencies(kiln-gpu-kfd-dispatch-test kiln-kernel-code)
target_link_libraries(kiln-gpu-kfd-dispatch-test PRIVATE kiln_kfd kiln_gpu)
target_compile_options(kiln-gpu-kfd-dispatch-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-gpu-kfd-scratch-test tests/gpu_kfd_scratch.c)
add_dependencies(kiln-gpu-kfd-scratch-test kiln-kernel-code)
target_link_libraries(kiln-gpu-kfd-scratch-test PRIVATE kiln_kfd kiln_gpu)
target_compile_options(kiln-gpu-kfd-scratch-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-gpu-local-test tests/gpu_local.c)
add_dependencies(kiln-gpu-local-test kiln-kernel-code)
target_link_libraries(kiln-gpu-local-test PRIVATE kiln_gpu)
add_executable(kiln-gpu-grid2d-test tests/gpu_grid2d.c)
add_dependencies(kiln-gpu-grid2d-test kiln-kernel-code)
target_link_libraries(kiln-gpu-grid2d-test PRIVATE kiln_gpu)
add_executable(kiln-gpu-matvec-test tests/gpu_matvec.c)
add_dependencies(kiln-gpu-matvec-test kiln-kernel-code)
target_link_libraries(kiln-gpu-matvec-test PRIVATE kiln_gpu)
target_compile_options(kiln-gpu-matvec-test PRIVATE -Wall -Wextra -Wpedantic -Werror)

# The SKIP-vs-fail contract: exit 77 means "no usable accelerator" and nothing
# else. Once an accelerator opens, a missing fixture must fail the build.
add_test(NAME npu-fixture-missing-fails
         COMMAND ${CMAKE_COMMAND} -DBIN=$<TARGET_FILE:kiln-npu-gemm-test>
                 -DFIXDIR=${CMAKE_CURRENT_BINARY_DIR}/npu-fixture-fail-guard-gemm
                 -DREAL_FIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures
                 -DREAL_GENERATED=${CMAKE_CURRENT_BINARY_DIR}/fixtures
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/npuFixtureFailGuard.cmake)
add_test(NAME npu-fixture-missing-fails-swiglu
         COMMAND ${CMAKE_COMMAND} -DBIN=$<TARGET_FILE:kiln-npu-swiglu-test>
                 -DFIXDIR=${CMAKE_CURRENT_BINARY_DIR}/npu-fixture-fail-guard-swiglu
                 -DREAL_FIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures
                 -DREAL_GENERATED=${CMAKE_CURRENT_BINARY_DIR}/fixtures
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/npuFixtureFailGuard.cmake)
set_tests_properties(npu-fixture-missing-fails npu-fixture-missing-fails-swiglu
                     PROPERTIES SKIP_RETURN_CODE 77
                     SKIP_REGULAR_EXPRESSION "-- SKIP:"
                     RESOURCE_LOCK kiln-npu-device)
add_test(NAME npu-smoke COMMAND kiln-npu-smoke)
add_test(NAME npu-passthrough COMMAND kiln-npu-passthrough-test)
add_test(NAME npu-gemm COMMAND kiln-npu-gemm-test)
add_test(NAME npu-rmsnorm COMMAND kiln-npu-rmsnorm-test)
add_test(NAME npu-softmax COMMAND kiln-npu-softmax-test)
set_tests_properties(npu-smoke npu-passthrough npu-gemm npu-rmsnorm npu-softmax
                     PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME npu-chained COMMAND kiln-npu-chained-test)
set_tests_properties(npu-chained PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME kernel-toolchain-package
         COMMAND ${CMAKE_COMMAND}
                 -DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}
                 -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                 -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/kernel-consumer
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/kernel-consumer/kernel_consumer.cmake)
add_test(NAME npu-whole-array COMMAND kiln-npu-whole-array-test)
set_tests_properties(npu-whole-array PROPERTIES
  ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-whole-array-bf16 COMMAND kiln-npu-whole-array-bf16-test)
set_tests_properties(npu-whole-array-bf16 PROPERTIES
  ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-whole-array-bf16-rect COMMAND kiln-npu-whole-array-bf16-rect-test)
set_tests_properties(npu-whole-array-bf16-rect PROPERTIES
  ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-gemm-4096 COMMAND kiln-npu-gemm-4096-test)
add_test(NAME npu-llm-matmul-bf16 COMMAND kiln-npu-llm-matmul-bf16-test)
set_tests_properties(npu-llm-matmul-bf16 PROPERTIES
  ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
set_tests_properties(npu-gemm-4096 PROPERTIES
  ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-swiglu COMMAND kiln-npu-swiglu-test)
set_tests_properties(npu-swiglu PROPERTIES
  ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-rope COMMAND kiln-npu-rope-test)
set_tests_properties(npu-rope PROPERTIES
  ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-pipeline COMMAND kiln-npu-pipeline-test)
set_tests_properties(npu-pipeline PROPERTIES
  ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-parallel COMMAND kiln-npu-parallel-test)
set_tests_properties(npu-parallel PROPERTIES
  ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-cmd-chain COMMAND kiln-npu-cmd-chain-test)
set_tests_properties(npu-cmd-chain PROPERTIES
  ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-layer-chain COMMAND kiln-npu-layer-chain-test)
set_tests_properties(npu-layer-chain PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME npu-attention-chain COMMAND kiln-npu-attention-chain-test)
set_tests_properties(npu-attention-chain PROPERTIES
  ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-attention-full COMMAND kiln-npu-attention-full-test)
set_tests_properties(npu-attention-full PROPERTIES
  ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
if(KILN_ENABLE_HANG_RECOVERY_TEST)
  add_test(NAME npu-recovery COMMAND kiln-npu-recovery-test)
  set_tests_properties(npu-recovery PROPERTIES
    ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1"
    SKIP_RETURN_CODE 77)
endif()
add_test(NAME npu-debug-buffer COMMAND kiln-npu-debug-buffer-test)
set_tests_properties(npu-debug-buffer PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME gpu-smoke COMMAND kiln-gpu-smoke)
set_tests_properties(gpu-smoke PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME gpu-kfd-queue COMMAND kiln-gpu-kfd-queue-test)
add_test(NAME kfd-abi COMMAND kiln-kfd-abi-test)
set_tests_properties(gpu-kfd-queue PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME gpu-dispatch COMMAND kiln-gpu-dispatch-test)
set_tests_properties(gpu-dispatch PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME gpu-kfd-sdma COMMAND kiln-kfd-sdma-test)
set_tests_properties(gpu-kfd-sdma PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME gpu-xgmi-p2p COMMAND kiln-gpu-xgmi-p2p-test)
set_tests_properties(gpu-xgmi-p2p PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME gpu-user-queue COMMAND kiln-gpu-userq-test)
set_tests_properties(gpu-user-queue PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME gpu-fill COMMAND kiln-gpu-fill-test)
set_tests_properties(gpu-fill PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME gpu-npu-dmabuf COMMAND kiln-gpu-npu-dmabuf-test)
set_tests_properties(gpu-npu-dmabuf PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME gpu-npu-pipeline COMMAND kiln-gpu-npu-pipeline-test)
set_tests_properties(gpu-npu-pipeline PROPERTIES
  ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
add_test(NAME gpu-kernel COMMAND kiln-gpu-kernel-test ${CMAKE_CURRENT_BINARY_DIR}/vadd.co)
add_test(NAME gpu-multi-kernel COMMAND kiln-gpu-multi-kernel-test ${CMAKE_CURRENT_BINARY_DIR}/pair.co)
add_test(NAME gpu-scratch-guard COMMAND kiln-gpu-scratch-test ${CMAKE_CURRENT_BINARY_DIR}/scratch.co)
add_test(NAME gpu-kfd-dispatch COMMAND kiln-gpu-kfd-dispatch-test ${CMAKE_CURRENT_BINARY_DIR}/vadd.co)
add_test(NAME gpu-kfd-scratch COMMAND kiln-gpu-kfd-scratch-test ${CMAKE_CURRENT_BINARY_DIR}/scratch.co)
add_test(NAME gpu-local-kernel COMMAND kiln-gpu-local-test ${CMAKE_CURRENT_BINARY_DIR}/local.co)
add_test(NAME gpu-grid2d COMMAND kiln-gpu-grid2d-test ${CMAKE_CURRENT_BINARY_DIR}/grid2d.co)
add_executable(kiln-gpu-async-test tests/gpu_async.c)
target_link_libraries(kiln-gpu-async-test PRIVATE kiln_gpu kiln_kfd)
target_compile_options(kiln-gpu-async-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-gpu-graph-test tests/gpu_graph.c)
target_link_libraries(kiln-gpu-graph-test PRIVATE kiln_gpu)
target_compile_options(kiln-gpu-graph-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-hetero-pipeline-test tests/hetero_pipeline.c)
target_link_libraries(kiln-hetero-pipeline-test PRIVATE kiln_hetero)
target_compile_options(kiln-hetero-pipeline-test PRIVATE -Wall -Wextra -Wpedantic -Werror)

add_executable(kiln-ir-gpu-live-test tests/ir_gpu_live.c)
add_dependencies(kiln-ir-gpu-live-test kiln-kernel-code)
target_link_libraries(kiln-ir-gpu-live-test PRIVATE kiln_ir kiln_gpu m)
target_compile_options(kiln-ir-gpu-live-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME ir-gpu-live COMMAND kiln-ir-gpu-live-test ${CMAKE_CURRENT_BINARY_DIR}/matvec.co)
set_tests_properties(ir-gpu-live PROPERTIES SKIP_RETURN_CODE 77)

add_executable(kiln-ir-gfx9-live-test tests/ir_gfx9_live.c)
target_link_libraries(kiln-ir-gfx9-live-test PRIVATE kiln_ir kiln_gpu kiln_kfd m)
target_compile_options(kiln-ir-gfx9-live-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME ir-gfx9-live COMMAND kiln-ir-gfx9-live-test)
set_tests_properties(ir-gfx9-live PROPERTIES SKIP_RETURN_CODE 77)
add_executable(kiln-ir-gfx12-live-test tests/ir_gfx12_live.c)
target_link_libraries(kiln-ir-gfx12-live-test PRIVATE kiln_ir kiln_gpu kiln_kfd m)
target_compile_options(kiln-ir-gfx12-live-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME ir-gfx12-live COMMAND kiln-ir-gfx12-live-test)
set_tests_properties(ir-gfx12-live PROPERTIES SKIP_RETURN_CODE 77)

add_executable(kiln-ir-npu-live-test tests/ir_npu_live.c)
target_link_libraries(kiln-ir-npu-live-test PRIVATE kiln_ir kiln_npu m)
target_compile_options(kiln-ir-npu-live-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME ir-npu-live COMMAND kiln-ir-npu-live-test)
set_tests_properties(ir-npu-live PROPERTIES SKIP_RETURN_CODE 77 RESOURCE_LOCK kiln-npu-device)
add_test(NAME gpu-matvec COMMAND kiln-gpu-matvec-test ${CMAKE_CURRENT_BINARY_DIR}/matvec.co)
add_test(NAME gpu-async COMMAND kiln-gpu-async-test ${CMAKE_CURRENT_BINARY_DIR}/vadd.co)
add_test(NAME gpu-graph COMMAND kiln-gpu-graph-test ${CMAKE_CURRENT_BINARY_DIR}/vadd.co)
add_test(NAME hetero-pipeline COMMAND kiln-hetero-pipeline-test ${CMAKE_CURRENT_BINARY_DIR}/vadd.co)
set_tests_properties(hetero-pipeline PROPERTIES
  ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77
  RESOURCE_LOCK kiln-npu-device)
set_tests_properties(gpu-kernel gpu-multi-kernel gpu-scratch-guard gpu-kfd-dispatch gpu-kfd-scratch
                     gpu-local-kernel gpu-grid2d gpu-matvec gpu-async gpu-graph PROPERTIES SKIP_RETURN_CODE 77)
if(KILN_HAVE_CLANG_KERNELS)
    add_test(NAME gpu-code-object-v4 COMMAND kiln-gpu-kernel-test ${CMAKE_CURRENT_BINARY_DIR}/vadd_v4.co)
    add_test(NAME gpu-code-object-v5 COMMAND kiln-gpu-kernel-test ${CMAKE_CURRENT_BINARY_DIR}/vadd_v5.co)
    set_tests_properties(gpu-code-object-v4 gpu-code-object-v5 PROPERTIES SKIP_RETURN_CODE 77)
endif()
# NPU hardware tests share the driver's device-global hardware-context table.
# Serialize them so npu-parallel's context-count checks see only its contexts.
set_tests_properties(npu-smoke npu-passthrough npu-gemm npu-rmsnorm npu-softmax
                     npu-chained npu-custom-kernel npu-custom-square npu-custom-bf16 npu-matvec-bf16 npu-custom-pipeline npu-whole-array
                     npu-whole-array-bf16 npu-whole-array-bf16-rect npu-gemm-4096
                     npu-llm-matmul-bf16 npu-swiglu npu-rope npu-pipeline
                     npu-parallel npu-cmd-chain npu-layer-chain npu-attention-chain
                     npu-attention-full npu-debug-buffer gpu-npu-dmabuf
                     gpu-npu-pipeline PROPERTIES RESOURCE_LOCK kiln-npu-device)
if(KILN_ENABLE_HANG_RECOVERY_TEST)
  set_tests_properties(npu-recovery PROPERTIES RESOURCE_LOCK kiln-npu-device)
endif()
add_executable(kiln-npu-config-test tests/npu_config.c)
target_include_directories(kiln-npu-config-test PRIVATE include)
target_compile_options(kiln-npu-config-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-config-abi COMMAND kiln-npu-config-test)
add_executable(kiln-gpu-code-object-test tests/gpu_code_object.c)
target_include_directories(kiln-gpu-code-object-test PRIVATE include)
# This host-only test compiles src/gpu.c in directly, so it must satisfy the
# KFD symbols gpu.c now references on the scratch-routing path.
target_link_libraries(kiln-gpu-code-object-test PRIVATE kiln_kfd kiln_gpu)
target_compile_options(kiln-gpu-code-object-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME gpu-code-object-abi COMMAND kiln-gpu-code-object-test)
add_executable(kiln-npu-command-test tests/npu_command.c)
target_include_directories(kiln-npu-command-test PRIVATE include)
target_compile_options(kiln-npu-command-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-command-abi COMMAND kiln-npu-command-test)
add_executable(kiln-npu-cmd-chain-abi-test tests/npu_cmd_chain_abi.c)
target_include_directories(kiln-npu-cmd-chain-abi-test PRIVATE include)
target_compile_options(kiln-npu-cmd-chain-abi-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-cmd-chain-abi COMMAND kiln-npu-cmd-chain-abi-test)
add_executable(kiln-npu-transaction-test tests/npu_transaction.c)
target_include_directories(kiln-npu-transaction-test PRIVATE include)
target_compile_options(kiln-npu-transaction-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-transaction-abi COMMAND kiln-npu-transaction-test)
add_executable(kiln-npu-load-pdi examples/npu_load_pdi.c)
target_link_libraries(kiln-npu-load-pdi PRIVATE kiln_npu)
target_compile_options(kiln-npu-load-pdi PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-npu-run tools/kiln_npu_run.c)
target_link_libraries(kiln-npu-run PRIVATE kiln_npu)
target_compile_options(kiln-npu-run PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-smi tools/kiln_smi.c)
target_link_libraries(kiln-smi PRIVATE kiln_gpu kiln_kfd kiln_npu)
target_compile_options(kiln-smi PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME smi-cli COMMAND kiln-smi --json)
set_tests_properties(smi-cli PROPERTIES SKIP_RETURN_CODE 1)
add_test(NAME npu-aie2p-schedule-cli
         COMMAND ${CMAKE_COMMAND} -E env
                 sh -c "$<TARGET_FILE:kiln-aie2p-as> --schedule -o ${CMAKE_CURRENT_BINARY_DIR}/hazard_sched.elf ${CMAKE_CURRENT_SOURCE_DIR}/tests/aie2p/hazard_short.s && $<TARGET_FILE:kiln-aie2p-objdump> --check ${CMAKE_CURRENT_BINARY_DIR}/hazard_sched.elf >/dev/null")
add_executable(kiln-bench tools/kiln_bench.c)
target_link_libraries(kiln-bench PRIVATE kiln_hetero kiln_kfd kiln_asm kiln_ir)
target_compile_options(kiln-bench PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(kiln-nv-shootout tools/kiln_nv_shootout.c)
target_link_libraries(kiln-nv-shootout PRIVATE kiln_ops kiln_gpu kiln_ir m)
target_compile_options(kiln-nv-shootout PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-run-cli
         COMMAND ${CMAKE_COMMAND}
                 -DRUN=$<TARGET_FILE:kiln-npu-run>
                 -DPDI=${KILN_GENERATED_FIXTURES}/npu_passthrough.pdi
                 -DINSTS=${KILN_GENERATED_FIXTURES}/npu_passthrough.insts.bin
                 -DOUT=${CMAKE_CURRENT_BINARY_DIR}/npu-run-cli
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/npu_run_cli.cmake)
set_tests_properties(npu-run-cli PROPERTIES SKIP_RETURN_CODE 77
  SKIP_REGULAR_EXPRESSION "-- SKIP:"
  RESOURCE_LOCK kiln-npu-device)

install(TARGETS kiln_npu kiln_gpu kiln_kfd kiln_hetero kiln_coll kiln_ops kiln_ir EXPORT kilnTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
# The kernel toolchain: install the assemblers and packers plus the CMake
# module that drives them, so an out-of-tree project can build its own GPU and
# NPU kernels with nothing but find_package(kiln).
install(TARGETS kiln-npu-runtime kiln-as kiln-cc kiln-aie2p-as kiln-aie2p-objdump kiln-npu-irgen kiln-npu-cdo kiln-npu-pdi kiln-npu-insts
                kiln-npu-dump kiln-npu-run kiln-smi kiln-bench
        EXPORT kilnTargets RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES cmake/kilnKernel.cmake cmake/kilnEmbedKernel.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/kiln)
install(TARGETS kiln_asm EXPORT kilnTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT kilnTargets NAMESPACE kiln:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/kiln)
configure_package_config_file(cmake/kilnConfig.cmake.in
  ${CMAKE_CURRENT_BINARY_DIR}/kilnConfig.cmake
  INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/kiln)
write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/kilnConfigVersion.cmake
  VERSION ${PROJECT_VERSION} COMPATIBILITY SameMajorVersion)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/kilnConfig.cmake
  ${CMAKE_CURRENT_BINARY_DIR}/kilnConfigVersion.cmake
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/kiln)
configure_file(cmake/kiln.pc.in ${CMAKE_CURRENT_BINARY_DIR}/kiln.pc @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/kiln.pc
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)

set_tests_properties(npu-gemm npu-passthrough npu-rmsnorm npu-softmax npu-chained npu-layer-chain npu-attention-chain npu-attention-full PROPERTIES
  ENVIRONMENT "KILN_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;KILN_TEST_GENERATED_DIR=${KILN_GENERATED_FIXTURES};KILN_TEST_REQUIRE_GENERATED=1")
endif()
