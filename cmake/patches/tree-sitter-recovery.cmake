# Included by tree-sitter-ref-count.cmake for parser.c, with its text in `_source` and lib.c's in
# `_lib`. Two things that hostile input, and half-typed code, did to a thread:
#
# 1. Error recovery with no end. ts_parser__handle_error makes versions of the parse that stand where
#    the failed one did, with what can be reduced there and with a token that is missing. One that
#    fails there again, and costs less than those that are further on, is the next that recovery
#    begins with, and those are dropped. `const c = { t: r ho = { t: p ]` went round that way, each
#    time with one missing token more: 8 MB a second. ulsp_recovery.inc counts how often recovery
#    begins at one place. Past a number that no text with an end gets to, it goes on without those
#    versions: it drops what it has or skips the token, and both are progress. No other tree changes.
# 2. Two walks of stack.c that called themselves once for each level of what can be read in two ways:
#    6,500 of `{ a:` in JavaScript were more than 1 MiB of stack. They are loops in
#    ulsp_stack_walks.inc.
#
# Upstream has both as of 0.25.10. Regression: tests/analysis/error_recovery_test.cpp.
function(_ulsp_replace_once before after)
    string(FIND "${_source}" "${before}" _first)
    string(FIND "${_source}" "${before}" _last REVERSE)
    if(_first EQUAL -1 OR NOT _first EQUAL _last)
        message(FATAL_ERROR "tree-sitter's ${_file} no longer matches the recovery patch: ${before}")
    endif()
    string(REPLACE "${before}" "${after}" _source "${_source}")
    set(_source "${_source}" PARENT_SCOPE)
endfunction()

_ulsp_replace_once("#include \"./ts_assert.h\"\n"
    "#include \"./ts_assert.h\"\n#include \"./ulsp_recovery.inc\"\n")
_ulsp_replace_once("  ReusableNode reusable_node;\n"
    "  ReusableNode reusable_node;\n  UlspRecoveryArray recoveries;\n")
_ulsp_replace_once("  ts_parser__do_all_potential_reductions(self, version, 0);\n" [=[
  bool is_stuck =
    ulsp_recovery_is_stuck(&self->recoveries, ts_stack_position(self->stack, version).bytes);
  if (!is_stuck) ts_parser__do_all_potential_reductions(self, version, 0);
]=])
_ulsp_replace_once("  bool did_insert_missing_token = false;\n"
    "  bool did_insert_missing_token = is_stuck;\n")
_ulsp_replace_once("  array_delete(&self->trailing_extras);\n"
    "  array_delete(&self->recoveries);\n  array_delete(&self->trailing_extras);\n")
_ulsp_replace_once("  self->accept_count = 0;\n"
    "  self->accept_count = 0;\n  array_clear(&self->recoveries);\n")
configure_file("${CMAKE_CURRENT_LIST_DIR}/ulsp_recovery.inc" "${TREE_SITTER_PATCHED}/ulsp_recovery.inc" COPYONLY)

# As ${TREE_SITTER_PATCHED}/ulsp_stack.c, which lib.c then includes.
function(_ulsp_patch_stack)
    set(_file "stack.c")
    set(_sha256 "f70b7e5823e82901801193562908037db4c1a73721e48da0fe54cdb2a6b5856d")
    file(SHA256 "${TREE_SITTER_SRC}/${_file}" _actual)
    if(NOT _actual STREQUAL _sha256)
        message(FATAL_ERROR
            "tree-sitter's stack.c changed (sha256 ${_actual}, the local patch was written for ${_sha256}). "
            "Fix: take upstream's stack_node_release and stack_node_add_link into "
            "cmake/patches/ulsp_stack_walks.inc, as loops, and update the sha256 in "
            "cmake/patches/tree-sitter-recovery.cmake; or drop that part if upstream's are loops.")
    endif()
    file(READ "${TREE_SITTER_SRC}/${_file}" _source)
    _ulsp_replace_once("  uint32_t ref_count;\n" "  uint32_t ref_count;\n  StackNode *next_unowned;\n")
    string(FIND "${_source}" "static void stack_node_release(" _begin)
    string(FIND "${_source}" "/// Get the number of nodes in the subtree, for the purpose" _end)
    string(SUBSTRING "${_source}" 0 ${_begin} _head)
    string(SUBSTRING "${_source}" ${_end} -1 _tail)
    set(_source "${_head}${_tail}")
    string(FIND "${_source}" "static void stack_node_add_link(" _begin)
    string(FIND "${_source}" "static void stack_head_delete(" _end)
    string(SUBSTRING "${_source}" 0 ${_begin} _head)
    string(SUBSTRING "${_source}" ${_end} -1 _tail)
    file(CONFIGURE OUTPUT "${TREE_SITTER_PATCHED}/ulsp_stack.c"
        CONTENT "${_head}#include \"./ulsp_stack_walks.inc\"\n\n${_tail}" @ONLY)
    set(_source "${_lib}")
    set(_file "lib.c")
    _ulsp_replace_once("#include \"./stack.c\"\n" "#include \"./ulsp_stack.c\"\n")
    set(_lib "${_source}" PARENT_SCOPE)
endfunction()
_ulsp_patch_stack()
configure_file("${CMAKE_CURRENT_LIST_DIR}/ulsp_stack_walks.inc" "${TREE_SITTER_PATCHED}/ulsp_stack_walks.inc" COPYONLY)
