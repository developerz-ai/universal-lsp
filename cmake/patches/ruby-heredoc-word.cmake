# The pinned Ruby scanner (v0.23.1) writes the length of a heredoc's word into one byte of its
# state and the whole word after it. Read back, a word of 256 characters or more is a shorter one,
# and every length after it is taken from the middle of the word: it reads past the end of the
# state. Such a state is not kept, as one that does not fit is not.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${src_dir}/scanner.c")
file(READ "${src_dir}/scanner.c" _scanner_source)

set(_before "if (size + 2 + heredoc->word.size >= TREE_SITTER_SERIALIZATION_BUFFER_SIZE) {")
string(FIND "${_scanner_source}" "${_before}" _pos)
if(_pos EQUAL -1)
    message(FATAL_ERROR "Ruby scanner.c no longer matches the heredoc patch: ${_before}")
endif()
set(_after [=[
if (heredoc->word.size > UINT8_MAX ||
            size + 4 + heredoc->word.size > TREE_SITTER_SERIALIZATION_BUFFER_SIZE) {]=])
string(REPLACE "${_before}" "${_after}" _scanner_source "${_scanner_source}")

set(_scanner_dir "${CMAKE_BINARY_DIR}/generated/ruby_scanner")
file(CONFIGURE OUTPUT "${_scanner_dir}/scanner.c" CONTENT "${_scanner_source}" @ONLY)
