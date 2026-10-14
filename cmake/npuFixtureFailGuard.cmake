# Proves the NPU tests distinguish "no usable accelerator" from "a required
# fixture is missing". Exit 77 (CTest SKIP) is reserved for the former; once an
# accelerator opens, a missing or malformed fixture must FAIL with exit 1.
#
# Usage: cmake -DBIN=<test binary> -P npuFixtureFailGuard.cmake
if(NOT BIN)
  message(FATAL_ERROR "BIN not set")
endif()

# A usable accelerator is a /dev/accel/accel<N> character device.
file(GLOB accelerators /dev/accel/accel*)
set(have_accel FALSE)
foreach(node IN LISTS accelerators)
  if(EXISTS "${node}")
    set(have_accel TRUE)
  endif()
endforeach()

if(NOT FIXDIR)
  set(FIXDIR "${CMAKE_CURRENT_BINARY_DIR}/npu-fixture-fail-guard")
endif()
set(empty "${FIXDIR}")
file(MAKE_DIRECTORY "${empty}")

execute_process(
  COMMAND "${CMAKE_COMMAND}" -E env
          "AMDOSS_TEST_FIXTURES_DIR=${empty}"
          "AMDOSS_TEST_GENERATED_DIR=${empty}"
          "${BIN}"
  RESULT_VARIABLE rc
  OUTPUT_VARIABLE out
  ERROR_VARIABLE err)

if(have_accel)
  # An accelerator exists, so a missing fixture is a real defect in this build.
  if(NOT rc EQUAL 1)
    message(FATAL_ERROR
      "expected exit 1 for a missing fixture on a machine with an accelerator, got ${rc}\n${out}${err}")
  endif()
  string(FIND "${err}" "FAIL:" pos)
  if(pos EQUAL -1)
    message(FATAL_ERROR "expected a FAIL: diagnostic on stderr, got:\n${err}")
  endif()
else()
  # No accelerator: skipping is the correct outcome.
  if(NOT rc EQUAL 77)
    message(FATAL_ERROR "expected exit 77 without an accelerator, got ${rc}\n${out}${err}")
  endif()
endif()
message(STATUS "fixture-fail guard holds (accelerator=${have_accel}, rc=${rc})")
