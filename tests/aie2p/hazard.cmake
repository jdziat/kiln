# amdoss-aie2p-as --check: a program with the separation the checker demands
# assembles, and one shortened by two bundles is refused with a read-after-write.
execute_process(COMMAND "${AS}" --check -o "${OUT}" "${OK}" RESULT_VARIABLE rc OUTPUT_VARIABLE o ERROR_VARIABLE e)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "checked program was rejected: ${rc} ${e}")
endif()
execute_process(COMMAND "${AS}" --check -o "${OUT}" "${SHORT}" RESULT_VARIABLE rc ERROR_VARIABLE e)
if(rc EQUAL 0)
  message(FATAL_ERROR "short program passed the hazard check")
endif()
if(NOT e MATCHES "read-after-write")
  message(FATAL_ERROR "hazard report did not name a read-after-write: ${e}")
endif()

