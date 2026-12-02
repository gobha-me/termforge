execute_process(
  COMMAND getconf ULONG_MAX
  RESULT_VARIABLE result
  OUTPUT_VARIABLE ulong_max
  OUTPUT_STRIP_TRAILING_WHITESPACE
)
if (NOT result STREQUAL "0" OR NOT ulong_max MATCHES "^[0-9]+$")
  message(FATAL_ERROR "Could not determine ULONG_MAX: ${result}, ${ulong_max}")
endif ()

function(expect_invalid_dimension axis path width height)
  execute_process(
    COMMAND "${PROGRAM}" "${path}" "${width}" "${height}"
    RESULT_VARIABLE result
    ERROR_VARIABLE stderr
  )
  if (NOT result STREQUAL "1" OR NOT stderr MATCHES "^error: invalid ${axis}")
    message(FATAL_ERROR "Expected invalid ${axis} and exit 1, got ${result}:\n${stderr}")
  endif ()
endfunction ()

file(MAKE_DIRECTORY "${TEST_DIR}")
set(existing "${TEST_DIR}/existing.rgba")
set(absent "${TEST_DIR}/absent.rgba")
file(WRITE "${existing}" "original asset contents\n")
file(SHA256 "${existing}" original_hash)
file(REMOVE "${absent}")

expect_invalid_dimension(height "${existing}" 3 " -${ulong_max}")
file(SHA256 "${existing}" actual_hash)
if (NOT actual_hash STREQUAL original_hash)
  message(FATAL_ERROR "Invalid height changed the existing output file")
endif ()

expect_invalid_dimension(width "${absent}" "\t-${ulong_max}" 3)
if (EXISTS "${absent}")
  message(FATAL_ERROR "Invalid width created an output file")
endif ()
