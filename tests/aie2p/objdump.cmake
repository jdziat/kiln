# Run amdoss-aie2p-objdump the way a user would: disassemble a raw program
# image and a vendor ELF, reassemble each listing with amdoss-aie2p-as, and
# check the bytes and the error handling agree.

file(MAKE_DIRECTORY ${OUT})

execute_process(COMMAND ${OBJDUMP} --raw ${RAW}
                OUTPUT_FILE ${OUT}/raw.s RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "amdoss-aie2p-objdump --raw failed: ${rc}")
endif()
execute_process(COMMAND ${OBJDUMP} ${ELF}
                OUTPUT_FILE ${OUT}/elf.s RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "amdoss-aie2p-objdump on an ELF failed: ${rc}")
endif()

# The golden listing's instruction text matches llvm-objdump --triple=aie2p
# bundle for bundle; keep the spelling (signs, decimal offsets, tied
# accumulators) from drifting.
execute_process(COMMAND ${CMAKE_COMMAND} -E compare_files ${OUT}/elf.s ${GOLDEN}
                RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "ELF listing differs from ${GOLDEN}")
endif()

# The raw listing must reassemble to the original program bytes exactly.
execute_process(COMMAND ${AS} --raw -o ${OUT}/raw.bin ${OUT}/raw.s
                RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "raw listing did not reassemble: ${rc}")
endif()
execute_process(COMMAND ${CMAKE_COMMAND} -E compare_files ${OUT}/raw.bin ${RAW}
                RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "raw listing reassembled to different bytes")
endif()

# The ELF listing must reassemble, and disassembling those bytes again must
# reproduce the same listing (byte-identical round trip).
execute_process(COMMAND ${AS} --raw -o ${OUT}/elf.bin ${OUT}/elf.s
                RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "ELF listing did not reassemble: ${rc}")
endif()
execute_process(COMMAND ${OBJDUMP} --raw ${OUT}/elf.bin
                OUTPUT_FILE ${OUT}/elf2.s RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "re-disassembling the ELF code failed: ${rc}")
endif()
execute_process(COMMAND ${CMAKE_COMMAND} -E compare_files ${OUT}/elf.s ${OUT}/elf2.s
                RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "ELF listing changed after a reassemble/disassemble round trip")
endif()

# The listing starts with the directive that keeps labels position-exact.
file(READ ${OUT}/raw.s raw_listing)
if(NOT raw_listing MATCHES "^\\.return_align 0")
  message(FATAL_ERROR "listing does not start with .return_align 0")
endif()

execute_process(COMMAND ${OBJDUMP} --bogus ${ELF}
                RESULT_VARIABLE rc ERROR_VARIABLE err)
if(NOT rc EQUAL 2 OR NOT err MATCHES "unknown option")
  message(FATAL_ERROR "unknown option was not refused: ${rc} ${err}")
endif()
