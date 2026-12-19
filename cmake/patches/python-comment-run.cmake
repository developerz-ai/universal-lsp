# The pinned Python scanner (v0.25.0, unchanged upstream since) decides
# INDENT / DEDENT / NEWLINE at every line break by skipping every following
# comment line to the first line of code. The parser asks again at each line of
# a comment run, so a run of N lines costs N²/2 characters of lookahead: 10.7 s
# for 8 000 comment lines in a class body.
#
# Once the first comment line of the remaining run sits at or deeper than the
# current block (and neither INDENT nor NEWLINE is valid), the rest of the run
# cannot change the answer: DEDENT needs that comment to be shallower than the
# block, and every other path returns false. Return false there. Every token
# is the same; only the lookahead shrinks. The first call of a run (NEWLINE
# valid) still reads the whole run once, so a run costs its length.
#
# Still quadratic: a run shallower than its block that the block then resumes
# (commented-out code at column 0 inside a method). Deciding it needs the run's
# end; pinned in tests/analysis/python_comment_run_test.cpp.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${src_dir}/scanner.c")
file(READ "${src_dir}/scanner.c" _scanner_source)

set(_comment_before [=[
            if (first_comment_indent_length == -1) {
                first_comment_indent_length = (int32_t)indent_length;
            }
]=])
string(FIND "${_scanner_source}" "${_comment_before}" _comment_pos)
if(_comment_pos EQUAL -1)
    message(FATAL_ERROR "Python scanner.c no longer matches the comment-run patch: ${_comment_before}")
endif()
set(_comment_after [=[
            if (first_comment_indent_length == -1) {
                first_comment_indent_length = (int32_t)indent_length;
            }
            if (!valid_symbols[INDENT] && !valid_symbols[NEWLINE] &&
                first_comment_indent_length >= (int32_t)*array_back(&scanner->indents)) {
                return false;
            }
]=])
string(REPLACE "${_comment_before}" "${_comment_after}" _scanner_source "${_scanner_source}")

set(_scanner_dir "${CMAKE_BINARY_DIR}/generated/python_scanner")
file(CONFIGURE OUTPUT "${_scanner_dir}/scanner.c" CONTENT "${_scanner_source}" @ONLY)
