# Writes `query.c` and the amalgamation that includes it into ${TREE_SITTER_PATCHED}: upstream's
# file from ${TREE_SITTER_SRC}, with three changes. Compiling a query was most of what a first
# parse costs, in the product as in every test, and 99% of that is its analysis; running them
# is a third of a cold index.
#
# 1. The analysis can be read off a query and given to a later one of the same text
#    (analysis/parse/query_analysis.h). So the build analyzes the official plugins' queries
#    (analysis/src/grammars/analyze_queries_main.cpp), and a process none of them: Swift's
#    took 0.5 s of CPU, and take 1 ms.
# 2. It looks up what can follow a child in query_successors.inc instead of deriving it for
#    every analysis state. That is for the build itself, an installed plugin's queries and a
#    structural search (Ruby: 0.5 s of CPU, 0.1 s patched).
# 3. A run looks whether a node concerns any pattern before it finds out about the node
#    (query_walk.cmake, .inc), finds the patterns that start at one in a table by its symbol,
#    and looks once for the fields that several patterns say a node must not have. A node is
#    shown to the matches in progress that it can concern, not to each: in a chain of 4,000
#    calls that was every link for each node.
#
# All decide the same: query_analysis_test compares them with upstream's file, for shipped,
# generated and rejected queries. But for a tree deeper than 65,535 nodes, where upstream's
# 16 bits of a depth begin again and it matches nothing.
#
# Runs at configure time, or alone: cmake -DTREE_SITTER_SRC=… -DTREE_SITTER_PATCHED=… -P <this file>
set(_query_c_sha256 "b2a0f2204cfa050b072b510a8299f919c2ec38ae1495c76174990ee2cafae707")
file(SHA256 "${TREE_SITTER_SRC}/query.c" _actual)
if(NOT _actual STREQUAL _query_c_sha256)
    message(FATAL_ERROR
        "tree-sitter's query.c changed (sha256 ${_actual}, the local patch was written for "
        "${_query_c_sha256}). Fix: read what changed in ts_query__perform_analysis, carry it "
        "into cmake/patches/query_successors.inc, and what ts_query__analyze_patterns writes "
        "into query_analysis.inc, and how ts_query_cursor__advance enters a node into "
        "query_walk.inc, update the sha256 in cmake/patches/tree-sitter-query.cmake "
        "and run analysis_query_analysis_test; or drop query_successors.inc if upstream no "
        "longer scans a table row per analysis state.")
endif()
file(READ "${TREE_SITTER_SRC}/query.c" _query_c)

# Replaces the one place `before` occurs. Text between `before` and an optional
# `until` goes too; `until` itself stays.
function(_ulsp_replace_query before after)
    string(FIND "${_query_c}" "${before}" _first)
    string(FIND "${_query_c}" "${before}" _last REVERSE)
    if(_first EQUAL -1 OR NOT _first EQUAL _last)
        message(FATAL_ERROR "tree-sitter's query.c holds this text not exactly once: ${before}")
    endif()
    string(LENGTH "${before}" _length)
    math(EXPR _rest "${_first} + ${_length}")
    string(SUBSTRING "${_query_c}" 0 ${_first} _head)
    string(SUBSTRING "${_query_c}" ${_rest} -1 _tail)
    if(ARGC GREATER 2)
        string(FIND "${_tail}" "${ARGV2}" _skip)
        if(_skip EQUAL -1)
            message(FATAL_ERROR "tree-sitter's query.c has no such text: ${ARGV2}")
        endif()
        string(SUBSTRING "${_tail}" ${_skip} -1 _tail)
    endif()
    set(_query_c "${_head}${after}${_tail}" PARENT_SCOPE)
endfunction()

_ulsp_replace_query([=[
static void ts_query__perform_analysis(
  TSQuery *self,
  const AnalysisSubgraphArray *subgraphs,
]=] [=[
#include "query_successors.inc"

static void ts_query__perform_analysis(
  TSQuery *self,
  const AnalysisSubgraphArray *subgraphs,
  AnalysisSuccessorCache *successors,
]=])
_ulsp_replace_query([=[
      // Follow every possible path in the parse table, but only visit states that
      // are part of the subgraph for the current symbol.
]=] [=[
      const AnalysisSuccessorSlot children = analysis_successor_cache__get(
        successors, self->language, subgraph, parse_state, child_index
      );
      {
        for (uint32_t k = children.start; k < children.end; k++) {
          const AnalysisSuccessor successor = *array_get(&successors->entries, k);
          const TSSymbol sym = successor.symbol;
          const TSSymbol visible_symbol = successor.visible_symbol;
          const TSFieldId field_id = parent_field_id ? parent_field_id : successor.field_id;

]=] "          // Create a new state that has advanced past this hypothetical subtree.")
_ulsp_replace_query("if (node->done) next_state_top->done" "if (successor.done) next_state_top->done")
_ulsp_replace_query([=[
  QueryAnalysis analysis = query_analysis__new();
]=] [=[
  QueryAnalysis analysis = query_analysis__new();
  AnalysisSuccessorCache successors = {.entries = array_new()};
]=])
_ulsp_replace_query([=[(self, &subgraphs, &analysis);]=] [=[(self, &subgraphs, &successors, &analysis);]=])
_ulsp_replace_query([=[
      &subgraphs,
      &analysis
]=] [=[
      &subgraphs,
      &successors,
      &analysis
]=])
_ulsp_replace_query([=[
  query_analysis__delete(&analysis);
]=] [=[
  query_analysis__delete(&analysis);
  analysis_successor_cache__delete(&successors);
]=])

_ulsp_replace_query([=[
TSQuery *ts_query_new(
  const TSLanguage *language,
  const char *source,
  uint32_t source_len,
  uint32_t *error_offset,
  TSQueryError *error_type
) {
]=] [=[
#include "query_analysis.inc"

TSQuery *ts_query_new(
  const TSLanguage *language,
  const char *source,
  uint32_t source_len,
  uint32_t *error_offset,
  TSQueryError *error_type
) {
  return ts_query_new_analyzed(language, source, source_len, NULL, 0, error_offset, error_type);
}

TSQuery *ts_query_new_analyzed(
  const TSLanguage *language,
  const char *source,
  uint32_t source_len,
  const char *analysis,
  uint32_t analysis_size,
  uint32_t *error_offset,
  TSQueryError *error_type
) {
]=])
_ulsp_replace_query([=[
  if (!ts_query__analyze_patterns(self, error_offset)) {
]=] [=[
  if (analysis) {
    if (!ts_query__recall_analysis(self, analysis, analysis_size)) {
      *error_offset = 0;
      *error_type = TSQueryErrorLanguage;
      ts_query_delete(self);
      return NULL;
    }
  } else if (!ts_query__analyze_patterns(self, error_offset)) {
]=])

include("${CMAKE_CURRENT_LIST_DIR}/query_walk.cmake") # 3.

file(MAKE_DIRECTORY "${TREE_SITTER_PATCHED}")
configure_file("${TREE_SITTER_SRC}/lib.c" "${TREE_SITTER_PATCHED}/lib.c" COPYONLY)
configure_file("${CMAKE_CURRENT_LIST_DIR}/query_successors.inc" "${TREE_SITTER_PATCHED}/query_successors.inc" COPYONLY)
configure_file("${CMAKE_CURRENT_LIST_DIR}/query_analysis.inc" "${TREE_SITTER_PATCHED}/query_analysis.inc" COPYONLY)
configure_file("${CMAKE_CURRENT_LIST_DIR}/query_walk.inc" "${TREE_SITTER_PATCHED}/query_walk.inc" COPYONLY)
set(_header "${CMAKE_CURRENT_LIST_DIR}/../../analysis/include/analysis/parse/query_analysis.h")
configure_file("${_header}" "${TREE_SITTER_PATCHED}/query_analysis.h" COPYONLY)
# Upstream's text holds no `@name@`, so this writes it unchanged, and only when it differs.
file(CONFIGURE OUTPUT "${TREE_SITTER_PATCHED}/query.c" CONTENT "${_query_c}" @ONLY)
