# The pinned Swift scanner walks candidate compiler directives one character at
# a time but never retires a candidate after its NUL terminator marks a full
# match, so the next iteration indexes past the end of that string literal
# ("y#if" under ASan: global-buffer-overflow READ 1 at scanner.c:923).
# Retire any candidate whose terminator is behind the current index. This
# bounds the read for every directive, not just "if".
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${src_dir}/scanner.c")
file(READ "${src_dir}/scanner.c" _scanner_source)

set(_directive_before "            uint8_t expected_char = DIRECTIVES[dir_idx][str_idx];")
string(FIND "${_scanner_source}" "${_directive_before}" _directive_pos)
if(_directive_pos EQUAL -1)
    message(FATAL_ERROR "Swift scanner.c no longer matches the directive patch: ${_directive_before}")
endif()
set(_directive_after [=[
            if (str_idx > (int32_t)strlen(DIRECTIVES[dir_idx])) {
                possible_directives[dir_idx] = false;
                continue;
            }
            uint8_t expected_char = DIRECTIVES[dir_idx][str_idx];]=])
string(REPLACE "${_directive_before}" "${_directive_after}" _scanner_source "${_scanner_source}")

set(_scanner_dir "${CMAKE_BINARY_DIR}/generated/swift_scanner")
file(CONFIGURE OUTPUT "${_scanner_dir}/scanner.c" CONTENT "${_scanner_source}" @ONLY)
