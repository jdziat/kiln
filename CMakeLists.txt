cmake_minimum_required(VERSION 3.20)
project(amdoss VERSION 0.2.0 LANGUAGES C)
enable_testing()

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
# Installed toolchain executables find the shared libraries installed beside
# them without LD_LIBRARY_PATH.
if(NOT DEFINED CMAKE_INSTALL_RPATH)
  file(RELATIVE_PATH AMDOSS_BIN_TO_LIB
       "${CMAKE_INSTALL_FULL_BINDIR}" "${CMAKE_INSTALL_FULL_LIBDIR}")
  set(CMAKE_INSTALL_RPATH "$ORIGIN/${AMDOSS_BIN_TO_LIB}")
endif()
# amdoss_add_gpu_kernel()/amdoss_add_npu_kernel(), also installed for consumers.
include(cmake/amdossKernel.cmake)
option(AMDOSS_ENABLE_HANG_RECOVERY_TEST
       "Register the NPU recovery test, which deliberately hangs a hardware queue" OFF)
add_library(amdoss_npu src/npu.c src/npu_pdi.c src/npu_asm.c src/npu_cdo.c src/npu_insts.c src/npu_runtime.c
            src/npu_resources.c src/npu_route_model.c src/npu_route.c src/npu_placed.c src/npu_irgen.c src/npu_pathfinder.c)
add_library(amdoss::npu ALIAS amdoss_npu)
set_target_properties(amdoss_npu PROPERTIES EXPORT_NAME npu)
target_include_directories(amdoss_npu PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(amdoss_npu PUBLIC c_std_11)
target_compile_options(amdoss_npu PRIVATE -Wall -Wextra -Wpedantic -Werror)

add_library(amdoss_gpu src/gpu.c)
add_library(amdoss_asm src/asm.c src/asm_gfx9.c src/codeobj.c)
add_library(amdoss::asm ALIAS amdoss_asm)
set_target_properties(amdoss_asm PROPERTIES EXPORT_NAME asm)
target_include_directories(amdoss_asm PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(amdoss_asm PUBLIC c_std_11)
target_compile_options(amdoss_asm PRIVATE -Wall -Wextra -Wpedantic -Werror)

add_library(amdoss_ir
            src/ir.c
            src/ir_opt.c
            src/ir_gfx11_hazard.c
            src/ir_gfx11.c
            src/ir_gfx9_hazard.c
            src/ir_gfx9.c
            src/ir_parse.c
            src/ir_aie2p.c)
add_library(amdoss::ir ALIAS amdoss_ir)
set_target_properties(amdoss_ir PROPERTIES EXPORT_NAME ir)
target_include_directories(amdoss_ir PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(amdoss_ir PUBLIC c_std_11)
target_compile_options(amdoss_ir PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(amdoss_ir PRIVATE amdoss_asm amdoss_npu)

add_executable(amdoss-cc tools/amdoss_cc.c)
target_link_libraries(amdoss-cc PRIVATE amdoss_ir)
target_compile_options(amdoss-cc PRIVATE -Wall -Wextra -Wpedantic -Werror)

add_executable(amdoss-ir-opt-test tests/ir_opt.c)
target_link_libraries(amdoss-ir-opt-test PRIVATE amdoss_ir)
target_compile_options(amdoss-ir-opt-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME ir-opt COMMAND amdoss-ir-opt-test)

add_executable(amdoss-ir-gfx11-hazard-test tests/ir_gfx11_hazard.c)
target_link_libraries(amdoss-ir-gfx11-hazard-test PRIVATE amdoss_ir)
target_compile_options(amdoss-ir-gfx11-hazard-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME ir-gfx11-hazard COMMAND amdoss-ir-gfx11-hazard-test)

add_executable(amdoss-ir-gfx9-hazard-test tests/ir_gfx9_hazard.c)
target_link_libraries(amdoss-ir-gfx9-hazard-test PRIVATE amdoss_ir)
target_compile_options(amdoss-ir-gfx9-hazard-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME ir-gfx9-hazard COMMAND amdoss-ir-gfx9-hazard-test)

add_executable(amdoss-ir-compile-test tests/ir_compile.c)
target_link_libraries(amdoss-ir-compile-test PRIVATE amdoss_ir amdoss_npu)
target_compile_options(amdoss-ir-compile-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME ir-compile COMMAND amdoss-ir-compile-test)

add_test(NAME ir-cc-cli
         COMMAND ${CMAKE_COMMAND}
                 -DCC=$<TARGET_FILE:amdoss-cc>
                 -DOUT=${CMAKE_CURRENT_BINARY_DIR}/ir-cc-cli
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/ir_cc_cli.cmake)

add_executable(amdoss-asm-encode-test tests/asm_encode.c)
add_executable(amdoss-asm-gfx9-encode-test tests/asm_gfx9_encode.c)

add_executable(amdoss-as tools/amdoss_as.c)
target_link_libraries(amdoss-as PRIVATE amdoss_asm)
target_compile_options(amdoss-as PRIVATE -Wall -Wextra -Wpedantic -Werror)

add_executable(amdoss-codeobj-test tests/codeobj.c)
# Build-generated fixtures; tests read them before tests/fixtures.
set(AMDOSS_GENERATED_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/fixtures)
target_include_directories(amdoss-codeobj-test PRIVATE include)
target_link_libraries(amdoss-codeobj-test PRIVATE amdoss_asm)
target_compile_options(amdoss-codeobj-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME codeobj-toolchain COMMAND amdoss-codeobj-test
         ${CMAKE_CURRENT_SOURCE_DIR}/tests/kernels ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures)
target_include_directories(amdoss-asm-encode-test PRIVATE include tests)
target_compile_options(amdoss-asm-encode-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(amdoss-asm-encode-test PRIVATE amdoss_asm)
add_test(NAME asm-encode COMMAND amdoss-asm-encode-test)
target_include_directories(amdoss-asm-gfx9-encode-test PRIVATE include tests)
target_compile_options(amdoss-asm-gfx9-encode-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(amdoss-asm-gfx9-encode-test PRIVATE amdoss_asm)
add_test(NAME asm-gfx9-encode COMMAND amdoss-asm-gfx9-encode-test)

add_library(amdoss::gpu ALIAS amdoss_gpu)
set_target_properties(amdoss_gpu PROPERTIES EXPORT_NAME gpu)
target_include_directories(amdoss_gpu PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(amdoss_gpu PUBLIC c_std_11)
target_compile_options(amdoss_gpu PRIVATE -Wall -Wextra -Wpedantic -Werror)

add_library(amdoss_kfd src/kfd.c)
add_library(amdoss::kfd ALIAS amdoss_kfd)
set_target_properties(amdoss_kfd PROPERTIES EXPORT_NAME kfd)
target_include_directories(amdoss_kfd PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(amdoss_kfd PUBLIC c_std_11)
target_compile_options(amdoss_kfd PRIVATE -Wall -Wextra -Wpedantic -Werror)

# amdoss_gpu routes kernels that need a private (scratch) segment through the
# KFD AQL queue, so it calls into amdoss_kfd. Only that direction exists:
# src/kfd.c does not call amdoss_gpu, so amdoss_kfd's `PUBLIC amdoss_gpu` edge
# is dropped to keep the two shared libraries out of a generate-time cycle.
target_link_libraries(amdoss_gpu PRIVATE amdoss_kfd)

add_library(amdoss_hetero src/hetero.c)
add_library(amdoss::hetero ALIAS amdoss_hetero)
set_target_properties(amdoss_hetero PROPERTIES EXPORT_NAME hetero)
target_include_directories(amdoss_hetero PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(amdoss_hetero PUBLIC c_std_11)
target_compile_options(amdoss_hetero PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(amdoss_hetero PUBLIC amdoss_gpu amdoss_npu)

add_library(amdoss_coll src/coll.c src/coll_ipc.c)
add_library(amdoss::coll ALIAS amdoss_coll)
set_target_properties(amdoss_coll PROPERTIES EXPORT_NAME coll)
target_include_directories(amdoss_coll PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(amdoss_coll PUBLIC c_std_11)
target_compile_options(amdoss_coll PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(amdoss_coll PUBLIC amdoss_gpu amdoss_kfd PRIVATE amdoss_asm amdoss_ir m)

add_library(amdoss_ops
            src/ops.c
            src/ops_gemm.c
            src/ops_loss.c
            src/ops_attn_norm.c
            src/ops_opt.c
            src/ops_qat_rlvr.c)
add_library(amdoss::ops ALIAS amdoss_ops)
set_target_properties(amdoss_ops PROPERTIES EXPORT_NAME ops)
target_include_directories(amdoss_ops PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(amdoss_ops PUBLIC c_std_11)
target_compile_options(amdoss_ops PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(amdoss_ops PUBLIC amdoss_gpu amdoss_kfd PRIVATE amdoss_asm amdoss_ir m)

add_executable(amdoss-ops-compile-test tests/ops_compile.c)
target_link_libraries(amdoss-ops-compile-test PRIVATE amdoss_ops amdoss_coll m)
target_compile_options(amdoss-ops-compile-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME ops-compile COMMAND amdoss-ops-compile-test)

add_executable(amdoss-ops-live-test tests/ops_live.c)
target_link_libraries(amdoss-ops-live-test PRIVATE amdoss_ops amdoss_kfd m)
target_compile_options(amdoss-ops-live-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME ops-live COMMAND amdoss-ops-live-test)
set_tests_properties(ops-live PROPERTIES SKIP_RETURN_CODE 77)

add_executable(amdoss-coll-live-test tests/coll_live.c)
target_link_libraries(amdoss-coll-live-test PRIVATE amdoss_coll amdoss_kfd m)
target_compile_options(amdoss-coll-live-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME coll-live COMMAND amdoss-coll-live-test)
set_tests_properties(coll-live PROPERTIES SKIP_RETURN_CODE 77)

add_executable(amdoss-coll-ipc-test tests/coll_ipc.c)
target_link_libraries(amdoss-coll-ipc-test PRIVATE amdoss_coll amdoss_kfd m)
target_compile_options(amdoss-coll-ipc-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME coll-ipc COMMAND amdoss-coll-ipc-test)
set_tests_properties(coll-ipc PROPERTIES SKIP_RETURN_CODE 77)

add_executable(amdoss-ops-train-e2e-test tests/ops_train_e2e.c)
target_link_libraries(amdoss-ops-train-e2e-test PRIVATE amdoss_ops amdoss_coll amdoss_kfd m)
target_compile_options(amdoss-ops-train-e2e-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME ops-train-e2e COMMAND amdoss-ops-train-e2e-test)
set_tests_properties(ops-train-e2e PROPERTIES SKIP_RETURN_CODE 77)

add_executable(amdoss-aie2p-as tools/amdoss_aie2p_as.c)
target_link_libraries(amdoss-aie2p-as PRIVATE amdoss_npu)
target_compile_options(amdoss-aie2p-as PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-aie2p-objdump tools/amdoss_aie2p_objdump.c)
target_link_libraries(amdoss-aie2p-objdump PRIVATE amdoss_npu)
target_compile_options(amdoss-aie2p-objdump PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-pdi tools/amdoss_npu_pdi.c)
target_link_libraries(amdoss-npu-pdi PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-pdi PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-cdo tools/amdoss_npu_cdo.c)
add_executable(amdoss-npu-insts tools/amdoss_npu_insts.c)
target_link_libraries(amdoss-npu-insts PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-insts PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-dump tools/amdoss_npu_dump.c)
target_link_libraries(amdoss-npu-dump PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-dump PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-dump-test tests/npu_dump.c)
target_link_libraries(amdoss-npu-dump-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-dump-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(amdoss-npu-cdo PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-cdo PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-pdi-test tests/npu_pdi.c)
target_link_libraries(amdoss-npu-pdi-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-pdi-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-pdi COMMAND amdoss-npu-pdi-test)
set_tests_properties(npu-pdi PROPERTIES ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1")
add_executable(amdoss-npu-cdo-test tests/npu_cdo.c)
add_executable(amdoss-npu-insts-test tests/npu_insts.c)
target_link_libraries(amdoss-npu-insts-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-insts-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-insts COMMAND amdoss-npu-insts-test)
add_executable(amdoss-npu-resources-test tests/npu_resources.c)
target_link_libraries(amdoss-npu-resources-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-resources-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-resources COMMAND amdoss-npu-resources-test)
add_executable(amdoss-npu-route-model-test tests/npu_route_model.c)
target_link_libraries(amdoss-npu-route-model-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-route-model-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-route-model COMMAND amdoss-npu-route-model-test)
add_executable(amdoss-npu-route-test tests/npu_route.c)
target_link_libraries(amdoss-npu-route-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-route-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-route COMMAND amdoss-npu-route-test)
add_executable(amdoss-npu-runtime tools/amdoss_npu_runtime.c)
target_link_libraries(amdoss-npu-runtime PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-runtime PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-irgen tools/amdoss_npu_irgen.c)
target_link_libraries(amdoss-npu-irgen PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-irgen PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-irgen-test tests/npu_irgen.c)
target_link_libraries(amdoss-npu-irgen-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-irgen-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-irgen COMMAND amdoss-npu-irgen-test)
set_tests_properties(npu-irgen PROPERTIES ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1")

add_executable(amdoss-npu-runtime-test tests/npu_runtime.c)
target_link_libraries(amdoss-npu-runtime-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-runtime-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-runtime COMMAND amdoss-npu-runtime-test)
set_tests_properties(npu-runtime PROPERTIES ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1")

add_executable(amdoss-npu-placed-test tests/npu_placed.c)
target_link_libraries(amdoss-npu-placed-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-placed-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-placed COMMAND amdoss-npu-placed-test)
set_tests_properties(npu-placed PROPERTIES ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1")
add_test(NAME npu-dump COMMAND amdoss-npu-dump-test)
set_tests_properties(npu-dump PROPERTIES ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1")
set_tests_properties(npu-insts PROPERTIES ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1")
target_link_libraries(amdoss-npu-cdo-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-cdo-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-cdo COMMAND amdoss-npu-cdo-test)
set_tests_properties(npu-cdo PROPERTIES ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1")
add_test(NAME npu-kernel-build-cli
         COMMAND ${CMAKE_COMMAND}
                 -DAS=$<TARGET_FILE:amdoss-aie2p-as>
                 -DCDO=$<TARGET_FILE:amdoss-npu-cdo>
                 -DPDI=$<TARGET_FILE:amdoss-npu-pdi>
                 -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/tests/aie2p/vector_scalar_add.s
                 -DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/npu_vector_add_cdo/input_physical.mlir
                 -DELFS=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/npu_vector_add_cdo/elfs.bin
                 -DREF=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/npu_vector_add.pdi
                 -DOUT=${CMAKE_CURRENT_BINARY_DIR}/npu-kernel-build
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/aie2p/kernel_build.cmake)

add_executable(amdoss-npu-asm-test tests/npu_asm.c)
target_link_libraries(amdoss-npu-asm-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-asm-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-asm COMMAND amdoss-npu-asm-test)
set_tests_properties(npu-asm PROPERTIES ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1")
# The CLI end to end: assemble the vector-add core and compare with the
# vendor .text, then check that a bad option is refused.
add_test(NAME npu-aie2p-as-cli
         COMMAND ${CMAKE_COMMAND}
                 -DAS=$<TARGET_FILE:amdoss-aie2p-as>
                 -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/tests/aie2p/vector_scalar_add.s
                 -DREF=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/aie2p/vector_scalar_add_text.bin
                 -DOUT=${CMAKE_CURRENT_BINARY_DIR}/vector_scalar_add.bin
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/aie2p/cli.cmake)

# The objdump CLI disassembles a raw program and a vendor ELF; each listing
# must reassemble to the same bytes.
# Run amdoss-aie2p-as --check: the correctly spaced program assembles, the
# shortened one and a loop with a hazard on its taken branch are refused.
add_test(NAME npu-aie2p-hazard-cli
         COMMAND ${CMAKE_COMMAND}
                 -DAS=$<TARGET_FILE:amdoss-aie2p-as>
                 -DOK=${CMAKE_CURRENT_SOURCE_DIR}/tests/aie2p/hazard_ok.s
                 -DSHORT=${CMAKE_CURRENT_SOURCE_DIR}/tests/aie2p/hazard_short.s
                 -DBRANCH=${CMAKE_CURRENT_SOURCE_DIR}/tests/aie2p/hazard_branch.s
                 -DOUT=${CMAKE_CURRENT_BINARY_DIR}/npu-aie2p-hazard.elf
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/aie2p/hazard.cmake)

add_test(NAME npu-aie2p-objdump-cli
         COMMAND ${CMAKE_COMMAND}
                 -DOBJDUMP=$<TARGET_FILE:amdoss-aie2p-objdump>
                 -DAS=$<TARGET_FILE:amdoss-aie2p-as>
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
set(amdoss_npu_designs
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
set(amdoss_generated_images)
set(amdoss_built_designs)
foreach(entry IN LISTS amdoss_npu_designs)
  string(REGEX REPLACE "=.*" "" design "${entry}")
  string(REGEX REPLACE "^[^=]*=" "" fixture "${entry}")
  set(source ${CMAKE_CURRENT_SOURCE_DIR}/tests/npu_designs/${design})
  if(NOT design IN_LIST amdoss_built_designs)
    # include() does not reset a variable, so clear it first: otherwise a
    # cores.cmake with a misspelled variable name inherits the previous
    # design's core set and builds a wrongly-placed image instead of failing.
    unset(AMDOSS_DESIGN_CORES)
    include(${source}/cores.cmake)
    # A design whose cores.cmake leaves AMDOSS_DESIGN_CORES empty is DMA-only
    # (its image has no compute-tile program); say so explicitly rather than
    # letting an empty core set pass as a compute image.
    if(AMDOSS_DESIGN_CORES)
      set(design_dma_only "")
    else()
      # Only a design that says so is DMA-only; an empty list anywhere else is
      # a broken cores.cmake and must not configure as a compute-less image.
      file(STRINGS ${source}/cores.cmake design_dma_marker REGEX "^# *DMA-only")
      if(NOT design_dma_marker)
        message(FATAL_ERROR "${design}: cores.cmake left AMDOSS_DESIGN_CORES "
                            "empty without a '# DMA-only design' marker")
      endif()
      set(design_dma_only "DMA_ONLY")
    endif()
    # Vendor core programs are software pipelined: they read registers one
    # iteration late on purpose, which the hazard check cannot tell apart.
    amdoss_add_npu_kernel(amdoss-design-${design}
      ${design_dma_only}
      CORES ${AMDOSS_DESIGN_CORES}
      IR ${source}/input_physical.mlir
      OUTPUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/npu-designs/${design}
      NO_HAZARD_CHECK
      DEPENDS amdoss-aie2p-as amdoss-npu-runtime amdoss-npu-cdo amdoss-npu-pdi amdoss-npu-insts)
    list(APPEND amdoss_built_designs ${design})
    set(design_pdi_${design} ${amdoss-design-${design}_PDI})
    set(design_insts_${design} ${amdoss-design-${design}_INSTS})
  endif()
  set(pdi ${AMDOSS_GENERATED_FIXTURES}/${fixture}.pdi)
  set(insts ${AMDOSS_GENERATED_FIXTURES}/${fixture}.insts.bin)
  add_custom_command(OUTPUT ${pdi} ${insts}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${AMDOSS_GENERATED_FIXTURES}
    COMMAND ${CMAKE_COMMAND} -E copy ${design_pdi_${design}} ${pdi}
    COMMAND ${CMAKE_COMMAND} -E copy ${design_insts_${design}} ${insts}
    DEPENDS ${design_pdi_${design}} ${design_insts_${design}} amdoss-design-${design}
    COMMENT "Publishing NPU image ${fixture}"
    VERBATIM)
  list(APPEND amdoss_generated_images ${pdi} ${insts})
  foreach(kind pdi insts.bin)
    set(vendor ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/${fixture}.${kind})
    if(EXISTS ${vendor})
      add_test(NAME npu-design-${fixture}-${kind}
               COMMAND ${CMAKE_COMMAND} -E compare_files
                       ${AMDOSS_GENERATED_FIXTURES}/${fixture}.${kind} ${vendor})
    endif()
  endforeach()
endforeach()
add_custom_target(amdoss-generated-fixtures ALL DEPENDS ${amdoss_generated_images})

add_executable(amdoss-npu-smoke tests/npu_smoke.c)
target_link_libraries(amdoss-npu-smoke PRIVATE amdoss_npu)
# Build NPU images from custom core assembly with the in-repo toolchain at
# build time and embed them, so the custom-kernel tests run what this build
# produced. Each checks its own arithmetic, which no vendor image computes.
# Extra arguments after expect are CORES entries (<col,row>=<file in
# tests/aie2p>) for a multi-core design; the design is then
# tests/fixtures/npu_irgen/<core>/placed.mlir. A leading BF16 argument
# treats each word as two bf16 lanes and expect as a float expression of x.
function(amdoss_custom_kernel_test test name core expect)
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
  amdoss_add_npu_kernel(amdoss-custom-${name}
    ${programs}
    PLACED ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/npu_irgen/${design}/placed.mlir
    OUTPUT_DIR ${dir}
    HEADER ${dir}/kernel.h
    SYMBOL amdoss_test_${name}
    DEPENDS amdoss-aie2p-as amdoss-npu-irgen amdoss-npu-runtime amdoss-npu-cdo amdoss-npu-pdi amdoss-npu-insts)
  add_executable(amdoss-npu-custom-${name}-test tests/npu_custom_kernel.c ${dir}/kernel.h)
  add_dependencies(amdoss-npu-custom-${name}-test amdoss-custom-${name})
  target_compile_definitions(amdoss-npu-custom-${name}-test PRIVATE
    "KERNEL_HEADER=\"${dir}/kernel.h\"" KERNEL_SYMBOL=amdoss_test_${name}
    "KERNEL_EXPECT=${expect}" "KERNEL_SOURCE=\"${core}\"" ${lanes})
  target_link_libraries(amdoss-npu-custom-${name}-test PRIVATE amdoss_npu)
  target_compile_options(amdoss-npu-custom-${name}-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME ${test} COMMAND amdoss-npu-custom-${name}-test)
  set_tests_properties(${test} PROPERTIES SKIP_RETURN_CODE 77)
endfunction()
amdoss_custom_kernel_test(npu-custom-kernel add3 vector_scalar_add3.s "x + 3u")
amdoss_custom_kernel_test(npu-custom-square square7 square_plus7.s "x * x + 7u")
amdoss_custom_kernel_test(npu-custom-bf16 bf16sqadd bf16_square_add.s "x * x + x" BF16)

# A from-scratch bf16 matrix-vector core (y = W * x, 256x64) with its own
# three-buffer host harness.
set(amdoss_matvec_dir ${CMAKE_CURRENT_BINARY_DIR}/custom-kernel-matvec-bf16)
amdoss_add_npu_kernel(amdoss-custom-matvec-bf16
  CORE ${CMAKE_CURRENT_SOURCE_DIR}/tests/aie2p/matvec_bf16.s
  PLACED ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/npu_irgen/matvec_bf16/placed.mlir
  OUTPUT_DIR ${amdoss_matvec_dir}
  HEADER ${amdoss_matvec_dir}/kernel.h
  SYMBOL amdoss_test_matvec_bf16
  DEPENDS amdoss-aie2p-as amdoss-npu-irgen amdoss-npu-runtime amdoss-npu-cdo amdoss-npu-pdi amdoss-npu-insts)
add_executable(amdoss-npu-matvec-bf16-test tests/npu_matvec_bf16.c ${amdoss_matvec_dir}/kernel.h)
add_dependencies(amdoss-npu-matvec-bf16-test amdoss-custom-matvec-bf16)
target_compile_definitions(amdoss-npu-matvec-bf16-test PRIVATE
  "KERNEL_HEADER=\"${amdoss_matvec_dir}/kernel.h\"" KERNEL_SYMBOL=amdoss_test_matvec_bf16)
target_link_libraries(amdoss-npu-matvec-bf16-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-matvec-bf16-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-matvec-bf16 COMMAND amdoss-npu-matvec-bf16-test)
set_tests_properties(npu-matvec-bf16 PROPERTIES SKIP_RETURN_CODE 77)
amdoss_custom_kernel_test(npu-custom-pipeline pipeline2 pipeline2_asm "2u * (x * x + 7u) + 3u"
  0,2=pipeline_stage1.s 0,3=pipeline_stage2.s)
add_executable(amdoss-npu-passthrough-test tests/npu_passthrough.c)
target_link_libraries(amdoss-npu-passthrough-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-passthrough-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-gemm-test tests/npu_gemm.c)
target_link_libraries(amdoss-npu-gemm-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-gemm-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-rmsnorm-test tests/npu_rmsnorm.c)
target_link_libraries(amdoss-npu-rmsnorm-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-rmsnorm-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-softmax-test tests/npu_softmax.c)
target_link_libraries(amdoss-npu-softmax-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-softmax-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-chained-test tests/npu_chained.c)
target_link_libraries(amdoss-npu-chained-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-chained-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-whole-array-test tests/npu_whole_array.c)
target_link_libraries(amdoss-npu-whole-array-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-whole-array-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-whole-array-bf16-test tests/npu_whole_array_bf16.c)
target_link_libraries(amdoss-npu-whole-array-bf16-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-whole-array-bf16-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-whole-array-bf16-rect-test tests/npu_whole_array_bf16_rect.c)
target_link_libraries(amdoss-npu-whole-array-bf16-rect-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-whole-array-bf16-rect-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-llm-matmul-bf16-test tests/npu_llm_matmul_bf16.c)
target_link_libraries(amdoss-npu-llm-matmul-bf16-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-llm-matmul-bf16-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-gemm-4096-test tests/npu_gemm_4096.c)
target_link_libraries(amdoss-npu-gemm-4096-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-gemm-4096-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-swiglu-test tests/npu_swiglu.c)
target_link_libraries(amdoss-npu-swiglu-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-swiglu-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-rope-test tests/npu_rope.c)
target_link_libraries(amdoss-npu-rope-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-rope-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-pipeline-test tests/npu_pipeline.c)
target_link_libraries(amdoss-npu-pipeline-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-pipeline-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-parallel-test tests/npu_parallel.c)
target_link_libraries(amdoss-npu-parallel-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-parallel-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-cmd-chain-test tests/npu_cmd_chain.c)
target_link_libraries(amdoss-npu-cmd-chain-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-cmd-chain-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-layer-chain-test tests/npu_layer_chain.c)
target_link_libraries(amdoss-npu-layer-chain-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-layer-chain-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-attention-chain-test tests/npu_attention_chain.c)
target_link_libraries(amdoss-npu-attention-chain-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-attention-chain-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-attention-full-test tests/npu_attention_full.c)
target_link_libraries(amdoss-npu-attention-full-test PRIVATE amdoss_npu m)
target_compile_options(amdoss-npu-attention-full-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-recovery-test tests/npu_recovery.c)
target_link_libraries(amdoss-npu-recovery-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-recovery-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-debug-buffer-test tests/npu_debug_buffer.c)
target_link_libraries(amdoss-npu-debug-buffer-test PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-debug-buffer-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-gpu-smoke tests/gpu_smoke.c)
target_link_libraries(amdoss-gpu-smoke PRIVATE amdoss_gpu)
add_executable(amdoss-gpu-kfd-queue-test tests/gpu_kfd_queue.c)
add_executable(amdoss-kfd-abi-test tests/kfd_abi.c)
target_link_libraries(amdoss-kfd-abi-test PRIVATE amdoss_kfd)
target_compile_options(amdoss-kfd-abi-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(amdoss-gpu-kfd-queue-test PRIVATE amdoss_kfd amdoss_gpu)
target_compile_options(amdoss-gpu-kfd-queue-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-gpu-dispatch-test tests/gpu_dispatch.c)
target_link_libraries(amdoss-gpu-dispatch-test PRIVATE amdoss_gpu)
add_executable(amdoss-kfd-sdma-test tests/kfd_sdma.c)
target_link_libraries(amdoss-kfd-sdma-test PRIVATE amdoss_kfd amdoss_gpu)
target_compile_options(amdoss-kfd-sdma-test PRIVATE -Wall -Wextra -Wpedantic -Werror)

add_executable(amdoss-gpu-xgmi-p2p-test tests/gpu_xgmi_p2p.c)
target_link_libraries(amdoss-gpu-xgmi-p2p-test PRIVATE amdoss_kfd amdoss_gpu)
target_compile_options(amdoss-gpu-xgmi-p2p-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-gpu-userq-test tests/gpu_userq.c)
target_link_libraries(amdoss-gpu-userq-test PRIVATE amdoss_gpu)
target_compile_options(amdoss-gpu-userq-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-gpu-fill-test tests/gpu_fill.c)
target_link_libraries(amdoss-gpu-fill-test PRIVATE amdoss_gpu)
target_compile_options(amdoss-gpu-fill-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-gpu-npu-dmabuf-test tests/gpu_npu_dmabuf.c)
target_link_libraries(amdoss-gpu-npu-dmabuf-test PRIVATE amdoss_gpu amdoss_npu)
target_compile_options(amdoss-gpu-npu-dmabuf-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-gpu-npu-pipeline-test tests/gpu_npu_pipeline.c)
target_link_libraries(amdoss-gpu-npu-pipeline-test PRIVATE amdoss_gpu amdoss_npu)
target_compile_options(amdoss-gpu-npu-pipeline-test PRIVATE -Wall -Wextra -Wpedantic -Werror)

# GPU kernels are built by the in-repo toolchain (amdoss-as), so the GPU tests
# need neither clang nor ld.lld. The v4/v5 variants exist to exercise the
# loader against the layouts clang emits; they are built only when clang is
# available.
set(AMDOSS_KERNEL_OUTPUTS)
foreach(name vadd pair scratch local grid2d matvec)
    amdoss_add_gpu_kernel(amdoss-kernel-${name}
        SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/tests/kernels/${name}.amdoss.s
        OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/${name}.co
        DEPENDS amdoss-as)
    list(APPEND AMDOSS_KERNEL_OUTPUTS ${amdoss-kernel-${name}_CODE_OBJECT})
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
        list(APPEND AMDOSS_KERNEL_OUTPUTS ${co})
    endforeach()
    set(AMDOSS_HAVE_CLANG_KERNELS TRUE)
endif()

# ---------------------------------------------------------------------------
# amdoss GPU module logic, host-verified (PLAN-driver.md Phase 3b).
#
# The kernel module (driver/amdoss_gpu, built by tools/build-gpu-module.sh)
# cannot run without hardware. Its hardware-independent logic - IP-discovery
# table parsing, BAR/VRAM address math, the DRM render-node minor and the
# /dev/kfd ABI - is therefore compiled a second time, here, against the host
# shim in driver/amdoss_gpu/shim, and unit-tested as drv-gpu-* tests. The shim
# is not on the kernel include path, so the module build is unaffected.
# ---------------------------------------------------------------------------
set(AMDOSS_GPU_LOGIC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/driver/amdoss_gpu)
add_library(amdoss_gpu_logic STATIC
    ${AMDOSS_GPU_LOGIC_DIR}/amdoss_gpu_discovery.c
    ${AMDOSS_GPU_LOGIC_DIR}/amdoss_gpu_gmc.c
    ${AMDOSS_GPU_LOGIC_DIR}/amdoss_gpu_mem.c
    ${AMDOSS_GPU_LOGIC_DIR}/amdoss_gpu_gfx.c
    ${AMDOSS_GPU_LOGIC_DIR}/amdoss_gpu_drm.c
    ${AMDOSS_GPU_LOGIC_DIR}/amdoss_gpu_kfd.c
    ${AMDOSS_GPU_LOGIC_DIR}/shim/amdoss_stubs.c)
target_include_directories(amdoss_gpu_logic PUBLIC
    ${AMDOSS_GPU_LOGIC_DIR} ${AMDOSS_GPU_LOGIC_DIR}/shim)
target_compile_options(amdoss_gpu_logic PRIVATE -Wall -Wextra -Wno-unused-parameter)

foreach(t discovery address drm kfd)
    add_executable(amdoss-drv-gpu-${t}-test tests/drv-gpu-${t}.c)
    target_link_libraries(amdoss-drv-gpu-${t}-test PRIVATE amdoss_gpu_logic)
    target_compile_options(amdoss-drv-gpu-${t}-test PRIVATE -Wall -Wextra -Werror)
    add_test(NAME drv-gpu-${t} COMMAND amdoss-drv-gpu-${t}-test)
endforeach()
add_custom_target(amdoss-kernel-code DEPENDS ${AMDOSS_KERNEL_OUTPUTS})
add_executable(amdoss-gpu-kernel-test tests/gpu_kernel.c)
add_dependencies(amdoss-gpu-kernel-test amdoss-kernel-code)
target_link_libraries(amdoss-gpu-kernel-test PRIVATE amdoss_gpu)
add_executable(amdoss-gpu-multi-kernel-test tests/gpu_multi_kernel.c)
add_dependencies(amdoss-gpu-multi-kernel-test amdoss-kernel-code)
target_link_libraries(amdoss-gpu-multi-kernel-test PRIVATE amdoss_gpu)
add_executable(amdoss-gpu-scratch-test tests/gpu_scratch_guard.c)
add_dependencies(amdoss-gpu-scratch-test amdoss-kernel-code)
target_link_libraries(amdoss-gpu-scratch-test PRIVATE amdoss_gpu)
add_executable(amdoss-gpu-kfd-dispatch-test tests/gpu_kfd_dispatch.c)
add_dependencies(amdoss-gpu-kfd-dispatch-test amdoss-kernel-code)
target_link_libraries(amdoss-gpu-kfd-dispatch-test PRIVATE amdoss_kfd amdoss_gpu)
target_compile_options(amdoss-gpu-kfd-dispatch-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-gpu-kfd-scratch-test tests/gpu_kfd_scratch.c)
add_dependencies(amdoss-gpu-kfd-scratch-test amdoss-kernel-code)
target_link_libraries(amdoss-gpu-kfd-scratch-test PRIVATE amdoss_kfd amdoss_gpu)
target_compile_options(amdoss-gpu-kfd-scratch-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-gpu-local-test tests/gpu_local.c)
add_dependencies(amdoss-gpu-local-test amdoss-kernel-code)
target_link_libraries(amdoss-gpu-local-test PRIVATE amdoss_gpu)
add_executable(amdoss-gpu-grid2d-test tests/gpu_grid2d.c)
add_dependencies(amdoss-gpu-grid2d-test amdoss-kernel-code)
target_link_libraries(amdoss-gpu-grid2d-test PRIVATE amdoss_gpu)
add_executable(amdoss-gpu-matvec-test tests/gpu_matvec.c)
add_dependencies(amdoss-gpu-matvec-test amdoss-kernel-code)
target_link_libraries(amdoss-gpu-matvec-test PRIVATE amdoss_gpu)
target_compile_options(amdoss-gpu-matvec-test PRIVATE -Wall -Wextra -Wpedantic -Werror)

# The SKIP-vs-fail contract: exit 77 means "no usable accelerator" and nothing
# else. Once an accelerator opens, a missing fixture must fail the build.
add_test(NAME npu-fixture-missing-fails
         COMMAND ${CMAKE_COMMAND} -DBIN=$<TARGET_FILE:amdoss-npu-gemm-test>
                 -DFIXDIR=${CMAKE_CURRENT_BINARY_DIR}/npu-fixture-fail-guard-gemm
                 -DREAL_FIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures
                 -DREAL_GENERATED=${CMAKE_CURRENT_BINARY_DIR}/fixtures
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/npuFixtureFailGuard.cmake)
add_test(NAME npu-fixture-missing-fails-swiglu
         COMMAND ${CMAKE_COMMAND} -DBIN=$<TARGET_FILE:amdoss-npu-swiglu-test>
                 -DFIXDIR=${CMAKE_CURRENT_BINARY_DIR}/npu-fixture-fail-guard-swiglu
                 -DREAL_FIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures
                 -DREAL_GENERATED=${CMAKE_CURRENT_BINARY_DIR}/fixtures
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/npuFixtureFailGuard.cmake)
set_tests_properties(npu-fixture-missing-fails npu-fixture-missing-fails-swiglu
                     PROPERTIES SKIP_RETURN_CODE 77
                     SKIP_REGULAR_EXPRESSION "-- SKIP:"
                     RESOURCE_LOCK amdoss-npu-device)
add_test(NAME npu-smoke COMMAND amdoss-npu-smoke)
add_test(NAME npu-passthrough COMMAND amdoss-npu-passthrough-test)
add_test(NAME npu-gemm COMMAND amdoss-npu-gemm-test)
add_test(NAME npu-rmsnorm COMMAND amdoss-npu-rmsnorm-test)
add_test(NAME npu-softmax COMMAND amdoss-npu-softmax-test)
set_tests_properties(npu-smoke npu-passthrough npu-gemm npu-rmsnorm npu-softmax
                     PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME npu-chained COMMAND amdoss-npu-chained-test)
set_tests_properties(npu-chained PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME kernel-toolchain-package
         COMMAND ${CMAKE_COMMAND}
                 -DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}
                 -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                 -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/kernel-consumer
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/kernel-consumer/kernel_consumer.cmake)
add_test(NAME npu-whole-array COMMAND amdoss-npu-whole-array-test)
set_tests_properties(npu-whole-array PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-whole-array-bf16 COMMAND amdoss-npu-whole-array-bf16-test)
set_tests_properties(npu-whole-array-bf16 PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-whole-array-bf16-rect COMMAND amdoss-npu-whole-array-bf16-rect-test)
set_tests_properties(npu-whole-array-bf16-rect PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-gemm-4096 COMMAND amdoss-npu-gemm-4096-test)
add_test(NAME npu-llm-matmul-bf16 COMMAND amdoss-npu-llm-matmul-bf16-test)
set_tests_properties(npu-llm-matmul-bf16 PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
set_tests_properties(npu-gemm-4096 PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-swiglu COMMAND amdoss-npu-swiglu-test)
set_tests_properties(npu-swiglu PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-rope COMMAND amdoss-npu-rope-test)
set_tests_properties(npu-rope PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-pipeline COMMAND amdoss-npu-pipeline-test)
set_tests_properties(npu-pipeline PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-parallel COMMAND amdoss-npu-parallel-test)
set_tests_properties(npu-parallel PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-cmd-chain COMMAND amdoss-npu-cmd-chain-test)
set_tests_properties(npu-cmd-chain PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-layer-chain COMMAND amdoss-npu-layer-chain-test)
set_tests_properties(npu-layer-chain PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME npu-attention-chain COMMAND amdoss-npu-attention-chain-test)
set_tests_properties(npu-attention-chain PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
add_test(NAME npu-attention-full COMMAND amdoss-npu-attention-full-test)
set_tests_properties(npu-attention-full PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
if(AMDOSS_ENABLE_HANG_RECOVERY_TEST)
  add_test(NAME npu-recovery COMMAND amdoss-npu-recovery-test)
  set_tests_properties(npu-recovery PROPERTIES
    ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1"
    SKIP_RETURN_CODE 77)
endif()
add_test(NAME npu-debug-buffer COMMAND amdoss-npu-debug-buffer-test)
set_tests_properties(npu-debug-buffer PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME gpu-smoke COMMAND amdoss-gpu-smoke)
set_tests_properties(gpu-smoke PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME gpu-kfd-queue COMMAND amdoss-gpu-kfd-queue-test)
add_test(NAME kfd-abi COMMAND amdoss-kfd-abi-test)
set_tests_properties(gpu-kfd-queue PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME gpu-dispatch COMMAND amdoss-gpu-dispatch-test)
set_tests_properties(gpu-dispatch PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME gpu-kfd-sdma COMMAND amdoss-kfd-sdma-test)
set_tests_properties(gpu-kfd-sdma PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME gpu-xgmi-p2p COMMAND amdoss-gpu-xgmi-p2p-test)
set_tests_properties(gpu-xgmi-p2p PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME gpu-user-queue COMMAND amdoss-gpu-userq-test)
set_tests_properties(gpu-user-queue PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME gpu-fill COMMAND amdoss-gpu-fill-test)
set_tests_properties(gpu-fill PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME gpu-npu-dmabuf COMMAND amdoss-gpu-npu-dmabuf-test)
set_tests_properties(gpu-npu-dmabuf PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME gpu-npu-pipeline COMMAND amdoss-gpu-npu-pipeline-test)
set_tests_properties(gpu-npu-pipeline PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77)
add_test(NAME gpu-kernel COMMAND amdoss-gpu-kernel-test ${CMAKE_CURRENT_BINARY_DIR}/vadd.co)
add_test(NAME gpu-multi-kernel COMMAND amdoss-gpu-multi-kernel-test ${CMAKE_CURRENT_BINARY_DIR}/pair.co)
add_test(NAME gpu-scratch-guard COMMAND amdoss-gpu-scratch-test ${CMAKE_CURRENT_BINARY_DIR}/scratch.co)
add_test(NAME gpu-kfd-dispatch COMMAND amdoss-gpu-kfd-dispatch-test ${CMAKE_CURRENT_BINARY_DIR}/vadd.co)
add_test(NAME gpu-kfd-scratch COMMAND amdoss-gpu-kfd-scratch-test ${CMAKE_CURRENT_BINARY_DIR}/scratch.co)
add_test(NAME gpu-local-kernel COMMAND amdoss-gpu-local-test ${CMAKE_CURRENT_BINARY_DIR}/local.co)
add_test(NAME gpu-grid2d COMMAND amdoss-gpu-grid2d-test ${CMAKE_CURRENT_BINARY_DIR}/grid2d.co)
add_executable(amdoss-gpu-async-test tests/gpu_async.c)
target_link_libraries(amdoss-gpu-async-test PRIVATE amdoss_gpu amdoss_kfd)
target_compile_options(amdoss-gpu-async-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-gpu-graph-test tests/gpu_graph.c)
target_link_libraries(amdoss-gpu-graph-test PRIVATE amdoss_gpu)
target_compile_options(amdoss-gpu-graph-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-hetero-pipeline-test tests/hetero_pipeline.c)
target_link_libraries(amdoss-hetero-pipeline-test PRIVATE amdoss_hetero)
target_compile_options(amdoss-hetero-pipeline-test PRIVATE -Wall -Wextra -Wpedantic -Werror)

add_executable(amdoss-ir-gpu-live-test tests/ir_gpu_live.c)
add_dependencies(amdoss-ir-gpu-live-test amdoss-kernel-code)
target_link_libraries(amdoss-ir-gpu-live-test PRIVATE amdoss_ir amdoss_gpu m)
target_compile_options(amdoss-ir-gpu-live-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME ir-gpu-live COMMAND amdoss-ir-gpu-live-test ${CMAKE_CURRENT_BINARY_DIR}/matvec.co)
set_tests_properties(ir-gpu-live PROPERTIES SKIP_RETURN_CODE 77)

add_executable(amdoss-ir-gfx9-live-test tests/ir_gfx9_live.c)
target_link_libraries(amdoss-ir-gfx9-live-test PRIVATE amdoss_ir amdoss_gpu amdoss_kfd m)
target_compile_options(amdoss-ir-gfx9-live-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME ir-gfx9-live COMMAND amdoss-ir-gfx9-live-test)
set_tests_properties(ir-gfx9-live PROPERTIES SKIP_RETURN_CODE 77)

add_executable(amdoss-ir-npu-live-test tests/ir_npu_live.c)
target_link_libraries(amdoss-ir-npu-live-test PRIVATE amdoss_ir amdoss_npu m)
target_compile_options(amdoss-ir-npu-live-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME ir-npu-live COMMAND amdoss-ir-npu-live-test)
set_tests_properties(ir-npu-live PROPERTIES SKIP_RETURN_CODE 77 RESOURCE_LOCK amdoss-npu-device)
add_test(NAME gpu-matvec COMMAND amdoss-gpu-matvec-test ${CMAKE_CURRENT_BINARY_DIR}/matvec.co)
add_test(NAME gpu-async COMMAND amdoss-gpu-async-test ${CMAKE_CURRENT_BINARY_DIR}/vadd.co)
add_test(NAME gpu-graph COMMAND amdoss-gpu-graph-test ${CMAKE_CURRENT_BINARY_DIR}/vadd.co)
add_test(NAME hetero-pipeline COMMAND amdoss-hetero-pipeline-test ${CMAKE_CURRENT_BINARY_DIR}/vadd.co)
set_tests_properties(hetero-pipeline PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1"
  SKIP_RETURN_CODE 77
  RESOURCE_LOCK amdoss-npu-device)
set_tests_properties(gpu-kernel gpu-multi-kernel gpu-scratch-guard gpu-kfd-dispatch gpu-kfd-scratch
                     gpu-local-kernel gpu-grid2d gpu-matvec gpu-async gpu-graph PROPERTIES SKIP_RETURN_CODE 77)
if(AMDOSS_HAVE_CLANG_KERNELS)
    add_test(NAME gpu-code-object-v4 COMMAND amdoss-gpu-kernel-test ${CMAKE_CURRENT_BINARY_DIR}/vadd_v4.co)
    add_test(NAME gpu-code-object-v5 COMMAND amdoss-gpu-kernel-test ${CMAKE_CURRENT_BINARY_DIR}/vadd_v5.co)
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
                     gpu-npu-pipeline PROPERTIES RESOURCE_LOCK amdoss-npu-device)
if(AMDOSS_ENABLE_HANG_RECOVERY_TEST)
  set_tests_properties(npu-recovery PROPERTIES RESOURCE_LOCK amdoss-npu-device)
endif()
add_executable(amdoss-npu-config-test tests/npu_config.c)
target_include_directories(amdoss-npu-config-test PRIVATE include)
target_compile_options(amdoss-npu-config-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-config-abi COMMAND amdoss-npu-config-test)
add_executable(amdoss-gpu-code-object-test tests/gpu_code_object.c)
target_include_directories(amdoss-gpu-code-object-test PRIVATE include)
# This host-only test compiles src/gpu.c in directly, so it must satisfy the
# KFD symbols gpu.c now references on the scratch-routing path.
target_link_libraries(amdoss-gpu-code-object-test PRIVATE amdoss_kfd amdoss_gpu)
target_compile_options(amdoss-gpu-code-object-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME gpu-code-object-abi COMMAND amdoss-gpu-code-object-test)
add_executable(amdoss-npu-command-test tests/npu_command.c)
target_include_directories(amdoss-npu-command-test PRIVATE include)
target_compile_options(amdoss-npu-command-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-command-abi COMMAND amdoss-npu-command-test)
add_executable(amdoss-npu-cmd-chain-abi-test tests/npu_cmd_chain_abi.c)
target_include_directories(amdoss-npu-cmd-chain-abi-test PRIVATE include)
target_compile_options(amdoss-npu-cmd-chain-abi-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-cmd-chain-abi COMMAND amdoss-npu-cmd-chain-abi-test)
add_executable(amdoss-npu-transaction-test tests/npu_transaction.c)
target_include_directories(amdoss-npu-transaction-test PRIVATE include)
target_compile_options(amdoss-npu-transaction-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-transaction-abi COMMAND amdoss-npu-transaction-test)
add_executable(amdoss-npu-load-pdi examples/npu_load_pdi.c)
target_link_libraries(amdoss-npu-load-pdi PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-load-pdi PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-npu-run tools/amdoss_npu_run.c)
target_link_libraries(amdoss-npu-run PRIVATE amdoss_npu)
target_compile_options(amdoss-npu-run PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(amdoss-smi tools/amdoss_smi.c)
target_link_libraries(amdoss-smi PRIVATE amdoss_gpu amdoss_kfd amdoss_npu)
target_compile_options(amdoss-smi PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME smi-cli COMMAND amdoss-smi --json)
set_tests_properties(smi-cli PROPERTIES SKIP_RETURN_CODE 1)
add_test(NAME npu-aie2p-schedule-cli
         COMMAND ${CMAKE_COMMAND} -E env
                 sh -c "$<TARGET_FILE:amdoss-aie2p-as> --schedule -o ${CMAKE_CURRENT_BINARY_DIR}/hazard_sched.elf ${CMAKE_CURRENT_SOURCE_DIR}/tests/aie2p/hazard_short.s && $<TARGET_FILE:amdoss-aie2p-objdump> --check ${CMAKE_CURRENT_BINARY_DIR}/hazard_sched.elf >/dev/null")
add_executable(amdoss-bench tools/amdoss_bench.c)
target_link_libraries(amdoss-bench PRIVATE amdoss_hetero amdoss_kfd amdoss_asm)
target_compile_options(amdoss-bench PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME npu-run-cli
         COMMAND ${CMAKE_COMMAND}
                 -DRUN=$<TARGET_FILE:amdoss-npu-run>
                 -DPDI=${AMDOSS_GENERATED_FIXTURES}/npu_passthrough.pdi
                 -DINSTS=${AMDOSS_GENERATED_FIXTURES}/npu_passthrough.insts.bin
                 -DOUT=${CMAKE_CURRENT_BINARY_DIR}/npu-run-cli
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/npu_run_cli.cmake)
set_tests_properties(npu-run-cli PROPERTIES SKIP_RETURN_CODE 77
  SKIP_REGULAR_EXPRESSION "-- SKIP:"
  RESOURCE_LOCK amdoss-npu-device)

install(TARGETS amdoss_npu amdoss_gpu amdoss_kfd amdoss_hetero amdoss_coll amdoss_ops amdoss_ir EXPORT amdossTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
# The kernel toolchain: install the assemblers and packers plus the CMake
# module that drives them, so an out-of-tree project can build its own GPU and
# NPU kernels with nothing but find_package(amdoss).
install(TARGETS amdoss-npu-runtime amdoss-as amdoss-cc amdoss-aie2p-as amdoss-aie2p-objdump amdoss-npu-irgen amdoss-npu-cdo amdoss-npu-pdi amdoss-npu-insts
                amdoss-npu-dump amdoss-npu-run amdoss-smi amdoss-bench
        EXPORT amdossTargets RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES cmake/amdossKernel.cmake cmake/amdossEmbedKernel.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/amdoss)
install(TARGETS amdoss_asm EXPORT amdossTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT amdossTargets NAMESPACE amdoss:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/amdoss)
configure_package_config_file(cmake/amdossConfig.cmake.in
  ${CMAKE_CURRENT_BINARY_DIR}/amdossConfig.cmake
  INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/amdoss)
write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/amdossConfigVersion.cmake
  VERSION ${PROJECT_VERSION} COMPATIBILITY SameMajorVersion)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/amdossConfig.cmake
  ${CMAKE_CURRENT_BINARY_DIR}/amdossConfigVersion.cmake
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/amdoss)
configure_file(cmake/amdoss.pc.in ${CMAKE_CURRENT_BINARY_DIR}/amdoss.pc @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/amdoss.pc
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)

set_tests_properties(npu-gemm npu-passthrough npu-rmsnorm npu-softmax npu-chained npu-layer-chain npu-attention-chain npu-attention-full PROPERTIES
  ENVIRONMENT "AMDOSS_TEST_FIXTURES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures;AMDOSS_TEST_GENERATED_DIR=${AMDOSS_GENERATED_FIXTURES};AMDOSS_TEST_REQUIRE_GENERATED=1")
