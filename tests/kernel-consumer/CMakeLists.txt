# Exercise the installed amdoss package: find it, then build a GPU and an NPU
# kernel through amdoss_add_gpu_kernel()/amdoss_add_npu_kernel() with only the
# installed headers, libraries, tools and CMake module. Built by the
# amdoss-kernel-toolchain-consumer CTest in the amdoss tree.
cmake_minimum_required(VERSION 3.20)
project(amdoss_kernel_consumer LANGUAGES C)

find_package(amdoss REQUIRED)

foreach(var AMDOSS_TEST_CORE AMDOSS_TEST_PLACED AMDOSS_TEST_RUNTIME)
  if(NOT EXISTS "${${var}}")
    message(FATAL_ERROR "set -D${var}=<path>")
  endif()
endforeach()

if(NOT COMMAND amdoss_add_gpu_kernel OR NOT COMMAND amdoss_add_npu_kernel OR
   NOT COMMAND amdoss_compile_kernel)
  message(FATAL_ERROR "find_package(amdoss) did not provide the kernel module")
endif()

amdoss_add_gpu_kernel(consumer_gpu_kernel SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/gpu_kernel.s")
if(NOT consumer_gpu_kernel_CODE_OBJECT)
  message(FATAL_ERROR "amdoss_add_gpu_kernel did not report its code object")
endif()

amdoss_compile_kernel(consumer_cc_gpu_kernel
  SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/vadd.amdoss.k"
  TARGET gfx1151)
if(NOT consumer_cc_gpu_kernel_CODE_OBJECT)
  message(FATAL_ERROR "amdoss_compile_kernel (GPU) did not report its code object")
endif()

amdoss_compile_kernel(consumer_cc_gfx9_kernel
  SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/vadd.amdoss.k"
  TARGET gfx942)
if(NOT consumer_cc_gfx9_kernel_CODE_OBJECT)
  message(FATAL_ERROR "amdoss_compile_kernel (GFX942) did not report its code object")
endif()

amdoss_compile_kernel(consumer_cc_npu_kernel
  SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/npu_sq7_8c.amdoss.k"
  TARGET aie2p
  COLUMNS 8
  OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/cc_npu"
  HEADER "${CMAKE_CURRENT_BINARY_DIR}/consumer_cc_npu.h"
  SYMBOL consumer_cc_npu)
if(NOT consumer_cc_npu_kernel_PDI OR NOT consumer_cc_npu_kernel_INSTS)
  message(FATAL_ERROR "amdoss_compile_kernel (AIE2P) did not report its outputs")
endif()

amdoss_add_npu_kernel(consumer_npu_kernel
  CORE "${AMDOSS_TEST_CORE}"
  PLACED "${AMDOSS_TEST_PLACED}"
  RUNTIME "${AMDOSS_TEST_RUNTIME}"
  OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/npu"
  HEADER "${CMAKE_CURRENT_BINARY_DIR}/consumer_kernel.h"
  SYMBOL consumer_test)
if(NOT consumer_npu_kernel_PDI OR NOT consumer_npu_kernel_INSTS)
  message(FATAL_ERROR "amdoss_add_npu_kernel did not report its outputs")
endif()

if(AMDOSS_TEST_HAZARD_CORE)
  # The rule's hazard check is on unless the caller turns it off. The
  # driver script builds this target and expects it to fail, then rebuilds
  # with AMDOSS_TEST_HAZARD_UNCHECKED set and expects success.
  set(hazard_option)
  if(AMDOSS_TEST_HAZARD_UNCHECKED)
    set(hazard_option NO_HAZARD_CHECK)
  endif()
  amdoss_add_npu_kernel(consumer_hazard_kernel
    CORE "${AMDOSS_TEST_HAZARD_CORE}"
    PLACED "${AMDOSS_TEST_PLACED}"
    RUNTIME "${AMDOSS_TEST_RUNTIME}"
    OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/hazard"
    ${hazard_option})
  set_target_properties(consumer_hazard_kernel PROPERTIES EXCLUDE_FROM_ALL TRUE)
endif()

add_executable(consumer_kernel_check "${CMAKE_CURRENT_SOURCE_DIR}/check.c")
target_include_directories(consumer_kernel_check PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
add_dependencies(consumer_kernel_check
  consumer_npu_kernel consumer_gpu_kernel consumer_cc_gpu_kernel consumer_cc_gfx9_kernel consumer_cc_npu_kernel)
add_custom_command(TARGET consumer_kernel_check POST_BUILD
  COMMAND consumer_kernel_check
    "${consumer_gpu_kernel_CODE_OBJECT}"
    "${consumer_cc_gpu_kernel_CODE_OBJECT}"
    "${consumer_cc_gfx9_kernel_CODE_OBJECT}"
  VERBATIM)
