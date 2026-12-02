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
file(REMOVE "${existing}" "${absent}")

execute_process(
  COMMAND "${PROGRAM}" "${existing}" 1 4096
  RESULT_VARIABLE result
  ERROR_VARIABLE stderr
)
if (NOT result STREQUAL "0" OR NOT EXISTS "${existing}")
  message(FATAL_ERROR "Expected a 1x4096 output file and exit 0, got ${result}:\n${stderr}")
endif ()

# The first eight bytes encode the little-endian width and height.
file(READ "${existing}" header LIMIT 8 HEX)
file(SIZE "${existing}" size)
if (NOT header STREQUAL "0100000000100000" OR NOT size EQUAL 16392)
  message(FATAL_ERROR "Expected a 1x4096 RGBA file, got header ${header} and ${size} bytes")
endif ()
file(SHA256 "${existing}" original_hash)

function(expect_output_untouched axis width height)
  expect_invalid_dimension("${axis}" "${existing}" "${width}" "${height}")
  file(SHA256 "${existing}" actual_hash)
  if (NOT actual_hash STREQUAL original_hash)
    message(FATAL_ERROR "Invalid ${axis} changed the existing output file")
  endif ()

  expect_invalid_dimension("${axis}" "${absent}" "${width}" "${height}")
  if (EXISTS "${absent}")
    message(FATAL_ERROR "Invalid ${axis} created an output file")
  endif ()
endfunction ()

expect_output_untouched(height 3 " -${ulong_max}")
expect_output_untouched(width "\t-${ulong_max}" 3)
