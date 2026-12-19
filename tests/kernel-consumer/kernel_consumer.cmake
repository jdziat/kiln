# Install this build into a scratch prefix and build tests/kernel-consumer
# against it, proving an out-of-tree project can build GPU and NPU kernels with
# only the installed amdoss package. Run by the kernel-toolchain-package CTest.
foreach(var BUILD_DIR SOURCE_DIR WORK_DIR)
  if(NOT DEFINED ${var})
    message(FATAL_ERROR "kernel_consumer.cmake needs -D${var}=...")
  endif()
endforeach()

# WORK_DIR is removed recursively below; never let a bad -D point it at a tree
# this test has to read.
foreach(var BUILD_DIR SOURCE_DIR)
  get_filename_component(_scratch "${WORK_DIR}" ABSOLUTE)
  get_filename_component(_keep "${${var}}" ABSOLUTE)
  if(_scratch STREQUAL _keep OR _scratch STREQUAL "/")
    message(FATAL_ERROR "WORK_DIR (${WORK_DIR}) must be a scratch directory, not ${${var}}")
  endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
set(prefix "${WORK_DIR}/prefix")

function(run what)
  execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "${what} failed (${rc}):\n${out}\n${err}")
  endif()
  message(STATUS "${what}: ok")
endfunction()

run("install" "${CMAKE_COMMAND}" --install "${BUILD_DIR}" --prefix "${prefix}")
foreach(tool amdoss-as amdoss-cc amdoss-aie2p-as amdoss-aie2p-objdump amdoss-npu-irgen amdoss-npu-cdo
             amdoss-npu-pdi amdoss-npu-runtime amdoss-npu-insts amdoss-npu-run)
  if(NOT EXISTS "${prefix}/bin/${tool}")
    message(FATAL_ERROR "install did not provide bin/${tool}")
  endif()
  execute_process(COMMAND "${prefix}/bin/${tool}" --help RESULT_VARIABLE rc OUTPUT_VARIABLE out)
  if(NOT rc EQUAL 0 OR NOT out MATCHES "^usage: ")
    message(FATAL_ERROR "bin/${tool} --help failed (${rc}): ${out}")
  endif()
endforeach()
run("configure consumer" "${CMAKE_COMMAND}"
    -S "${SOURCE_DIR}/tests/kernel-consumer" -B "${WORK_DIR}/build"
    "-DCMAKE_PREFIX_PATH=${prefix}"
    "-DAMDOSS_TEST_CORE=${SOURCE_DIR}/tests/aie2p/vector_scalar_add3.s"
    "-DAMDOSS_TEST_PLACED=${SOURCE_DIR}/tests/fixtures/npu_irgen/vector_scalar_add_asm/placed.mlir"
    "-DAMDOSS_TEST_RUNTIME=${SOURCE_DIR}/tests/fixtures/npu_vector_add_insts/npu_insts.mlir"
    "-DAMDOSS_TEST_HAZARD_CORE=${SOURCE_DIR}/tests/aie2p/hazard_short.s")
run("build consumer" "${CMAKE_COMMAND}" --build "${WORK_DIR}/build")

# The installed rule checks core hazards by default and honours NO_HAZARD_CHECK.
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${WORK_DIR}/build" --target consumer_hazard_kernel
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(rc EQUAL 0 OR NOT "${out}${err}" MATCHES "read-after-write: reads x0")
  message(FATAL_ERROR "the installed rule did not reject a hazardous core (${rc}):\n${out}\n${err}")
endif()
message(STATUS "hazard check rejects a hazardous core: ok")
run("disable hazard check" "${CMAKE_COMMAND}" -DAMDOSS_TEST_HAZARD_UNCHECKED=ON "${WORK_DIR}/build")
run("build unchecked core" "${CMAKE_COMMAND}" --build "${WORK_DIR}/build" --target consumer_hazard_kernel)
run("enable hazard check again" "${CMAKE_COMMAND}" -DAMDOSS_TEST_HAZARD_UNCHECKED=OFF "${WORK_DIR}/build")
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${WORK_DIR}/build" --target consumer_hazard_kernel
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(rc EQUAL 0)
  message(FATAL_ERROR "dropping NO_HAZARD_CHECK did not rebuild the core with the check")
endif()
message(STATUS "dropping NO_HAZARD_CHECK rechecks the core: ok")

# The consumer's NPU image must be the one the in-tree build produced from the
# same sources: the installed tools are the same tools.
file(SHA256 "${WORK_DIR}/build/npu/image.pdi" consumer_pdi)
file(SHA256 "${BUILD_DIR}/custom-kernel-add3/image.pdi" tree_pdi)
if(NOT consumer_pdi STREQUAL tree_pdi)
  message(FATAL_ERROR "the installed toolchain built a different PDI than the build tree")
endif()
message(STATUS "PASS: installed amdoss package built GPU and NPU kernels")
