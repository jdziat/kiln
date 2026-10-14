# Proves the NPU tests distinguish "no usable accelerator" from "a required
# fixture is missing". Exit 77 (CTest SKIP) is reserved for the former; once an
# accelerator opens, a missing or malformed fixture must FAIL with exit 1.
#
# Usage: cmake -DBIN=<test binary> [-DFIXDIR=<scratch dir>] -P npuFixtureFailGuard.cmake
if(NOT BIN)
  message(FATAL_ERROR "BIN not set")
endif()
if(NOT FIXDIR)
  message(FATAL_ERROR "FIXDIR not set")
endif()

# Probe the accelerator the way the tests do: a /dev/accel/accel<N> node counts
# only if this process can open it read/write. A node that exists but cannot be
# opened (-EACCES) or is not an amdxdna device (-ENODEV/-ENOTTY) still skips.
file(GLOB accelerators /dev/accel/accel*)
set(have_accel FALSE)
foreach(node IN LISTS accelerators)
  if(EXISTS "${node}" AND NOT IS_DIRECTORY "${node}" AND
     IS_READABLE "${node}" AND IS_WRITABLE "${node}")
    set(have_accel TRUE)
  endif()
endforeach()

file(MAKE_DIRECTORY "${FIXDIR}")

execute_process(
  COMMAND "${CMAKE_COMMAND}" -E env
          "AMDOSS_TEST_FIXTURES_DIR=${FIXDIR}"
          "AMDOSS_TEST_GENERATED_DIR=${FIXDIR}"
          "${BIN}"
  RESULT_VARIABLE rc
  OUTPUT_VARIABLE out
  ERROR_VARIABLE err)

if(have_accel)
  # An accelerator opens, so a missing fixture is a real defect in this build.
  if(NOT rc EQUAL 1)
    message(FATAL_ERROR
      "expected exit 1 for a missing fixture on a machine with an accelerator, got ${rc}\n${out}${err}")
  endif()
  string(FIND "${err}" "FAIL:" pos)
  if(pos EQUAL -1)
    message(FATAL_ERROR "expected a FAIL: diagnostic on stderr, got:\n${err}")
  endif()
else()
  # No accelerator this process can open: skipping is the correct outcome, and
  # a fixture that is merely absent must not turn that into a hard failure.
  if(NOT rc EQUAL 77)
    message(FATAL_ERROR "expected exit 77 without an accelerator, got ${rc}\n${out}${err}")
  endif()
endif()
message(STATUS "fixture-fail guard holds (accelerator=${have_accel}, rc=${rc})")
