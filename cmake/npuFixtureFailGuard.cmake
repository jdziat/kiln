# Proves the NPU tests distinguish "no usable accelerator" from "a required
# fixture is missing". Exit 77 (CTest SKIP) is reserved for the former; once an
# accelerator opens, a missing or malformed fixture must FAIL with exit 1.
#
# The probe uses the test binary's own open path rather than a permissions test,
# so it agrees with the tests on hosts whose /dev/accel node is a different
# driver, unreadable, or absent.
#
# Usage:
#   cmake -DBIN=<test binary> -DFIXDIR=<scratch dir> -DREAL_FIXTURES=<dir>
#         -P npuFixtureFailGuard.cmake
foreach(v BIN FIXDIR REAL_FIXTURES REAL_GENERATED)
  if(NOT ${v})
    message(FATAL_ERROR "${v} not set")
  endif()
endforeach()

file(MAKE_DIRECTORY "${FIXDIR}")

# 1. With the real fixtures the test either runs (0) or finds no accelerator (77).
execute_process(
  COMMAND "${CMAKE_COMMAND}" -E env
          "AMDOSS_TEST_FIXTURES_DIR=${REAL_FIXTURES}"
          "AMDOSS_TEST_GENERATED_DIR=${REAL_GENERATED}"
          "${BIN}"
  RESULT_VARIABLE rc_real
  OUTPUT_VARIABLE out_real
  ERROR_VARIABLE err_real)

# 2. With no fixtures at all it must fail if an accelerator opened, else skip.
execute_process(
  COMMAND "${CMAKE_COMMAND}" -E env
          "AMDOSS_TEST_FIXTURES_DIR=${FIXDIR}"
          "AMDOSS_TEST_GENERATED_DIR=${FIXDIR}"
          "${BIN}"
  RESULT_VARIABLE rc_empty
  OUTPUT_VARIABLE out_empty
  ERROR_VARIABLE err_empty)

if(rc_real EQUAL 77)
  # No accelerator this binary can use: skipping is the correct outcome and a
  # merely absent fixture must not turn that into a hard failure.
  if(NOT rc_empty EQUAL 77)
    message(FATAL_ERROR
      "no accelerator, so a missing fixture must still skip with 77, got ${rc_empty}\n${out_empty}${err_empty}")
  endif()
  message(STATUS "SKIP: no usable accelerator; a missing fixture skips")
  if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.29")
    cmake_language(EXIT 77)
  endif()
  # Older CMake lacks cmake_language(EXIT 77); returning exits 0 without failing.
  return()
elseif(rc_real EQUAL 0)
  if(NOT rc_empty EQUAL 1)
    message(FATAL_ERROR
      "accelerator works, so a missing fixture must FAIL with 1, got ${rc_empty}\n${out_empty}${err_empty}")
  endif()
  string(FIND "${err_empty}" "FAIL:" pos)
  if(pos EQUAL -1)
    message(FATAL_ERROR "expected a FAIL: diagnostic on stderr, got:\n${err_empty}")
  endif()
  message(STATUS "fixture-fail guard holds (accelerator works; missing fixture rc=1)")
else()
  message(FATAL_ERROR "the test failed with real fixtures (rc=${rc_real})\n${out_real}${err_real}")
endif()
