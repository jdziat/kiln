# amdoss-aie2p-as --check: a program with the separation the checker demands
# assembles; one shortened by two bundles and one whose delay-slot load feeds
# the loop head too soon are refused with a read-after-write.
execute_process(COMMAND "${AS}" --check -o "${OUT}" "${OK}" RESULT_VARIABLE rc OUTPUT_VARIABLE o ERROR_VARIABLE e)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "checked program was rejected: ${rc} ${e}")
endif()
execute_process(COMMAND "${AS}" --check -o "${OUT}" "${SHORT}" RESULT_VARIABLE rc ERROR_VARIABLE e)
if(rc EQUAL 0)
  message(FATAL_ERROR "short program passed the hazard check")
endif()
if(NOT e MATCHES "hazard_short.s:15 \\(0x0020\\): read-after-write: reads x0")
  message(FATAL_ERROR "hazard report did not name a read-after-write: ${e}")
endif()

execute_process(COMMAND "${AS}" --check -o "${OUT}" "${BRANCH}" RESULT_VARIABLE rc ERROR_VARIABLE e)
if(rc EQUAL 0 OR NOT e MATCHES "hazard_branch.s:11 \\(0x000e\\): read-after-write: reads x0 2 cycle\\(s\\) after it is written at [^ ]*hazard_branch.s:17 ")
  message(FATAL_ERROR "taken-branch hazard was not reported: ${rc} ${e}")
endif()
