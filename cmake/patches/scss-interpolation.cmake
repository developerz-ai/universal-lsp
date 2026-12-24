# The pinned SCSS scanner ends the text of a string at `#{` only when more than two characters
# stand before it, so `"x#{$size}"` is a syntax error. The test is meant for a string that
# starts with `#{`, where there is no text to end.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${src_dir}/scanner.c")
file(READ "${src_dir}/scanner.c" _scanner_source)

set(_before "if ((col - initialColumn) > 2) {")
string(FIND "${_scanner_source}" "${_before}" _pos)
if(_pos EQUAL -1)
    message(FATAL_ERROR "SCSS scanner.c no longer matches the interpolation patch: ${_before}")
endif()
string(REPLACE "${_before}" "if (col > initialColumn) {" _scanner_source "${_scanner_source}")

set(_scanner_dir "${CMAKE_BINARY_DIR}/generated/scss_scanner")
file(CONFIGURE OUTPUT "${_scanner_dir}/scanner.c" CONTENT "${_scanner_source}" @ONLY)
