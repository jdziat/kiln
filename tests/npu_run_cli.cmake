# Run the generated passthrough image through amdoss-npu-run. The input starts
# with the PDI bytes and is padded with 0x5a; the output starts as 0xcd. The
# output copy begins with the PDI, so the comparison uses expect_prefix= (an
# exact-length expect= would be the wrong check for a prefix of a 16 MiB buffer).
file(MAKE_DIRECTORY "${OUT}")
set(size 16777216)
set(output "${OUT}/output.bin")
execute_process(COMMAND "${RUN}" "${PDI}" "${INSTS}"
                        --buffer "${size}:in=${PDI}:fill=0x5a"
                        --buffer "${size}"
                        --buffer "${size}:fill=0xcd:out=${output}:expect_prefix=${PDI}"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(rc EQUAL 1 AND err MATCHES "open NPU: (No such file|Permission denied|No such device)")
  message(STATUS "SKIP: ${err}")
  if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.29")
    cmake_language(EXIT 77)
  endif()
  return()
endif()
if(NOT rc EQUAL 0 OR NOT out MATCHES "PASS: ran")
  message(FATAL_ERROR "amdoss-npu-run failed (${rc}):\n${out}\n${err}")
endif()
file(READ "${output}" tail OFFSET 16777200 HEX)
if(NOT tail STREQUAL "5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a")
  message(FATAL_ERROR "the padded end of the copy is wrong: ${tail}")
endif()
