# Run the generated passthrough image through amdoss-npu-run. The input starts
# with the PDI bytes and is padded with 0x5a; the output starts as 0xcd.
file(MAKE_DIRECTORY "${OUT}")
set(size 16777216)
set(output "${OUT}/output.bin")
execute_process(COMMAND "${RUN}" "${PDI}" "${INSTS}"
                        --buffer "${size}:in=${PDI}:fill=0x5a"
                        --buffer "${size}"
                        --buffer "${size}:fill=0xcd:out=${output}:expect=${PDI}"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(rc EQUAL 1 AND err MATCHES "open NPU: (No such file|Permission denied|No such device)")
  message(STATUS "SKIP: ${err}")
  cmake_language(EXIT 77)
endif()
if(NOT rc EQUAL 0 OR NOT out MATCHES "PASS: ran")
  message(FATAL_ERROR "amdoss-npu-run failed (${rc}):\n${out}\n${err}")
endif()
file(READ "${output}" tail OFFSET 16777200 HEX)
if(NOT tail STREQUAL "5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a")
  message(FATAL_ERROR "the padded end of the copy is wrong: ${tail}")
endif()
