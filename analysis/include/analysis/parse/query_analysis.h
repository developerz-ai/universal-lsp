// What our copy of tree-sitter has beside its api.h: C, defined in
// cmake/patches/query_analysis.inc, which includes this.
//
// Compiling a query is 99% analysis: a walk through the grammar's parse table for each
// pattern, to learn which of its steps can fail. What it finds is a few bits a step and
// depends on the grammar and the query's text alone. So it can be read off a query once and
// given to every later one of the same text (analysis/parse/analyzed_queries.hpp).
#ifndef ULSP_ANALYSIS_PARSE_QUERY_ANALYSIS_H
#define ULSP_ANALYSIS_PARSE_QUERY_ANALYSIS_H

#include <tree_sitter/api.h>

#ifdef __cplusplus
extern "C" {
#endif

/// Writes what the analysis found out about `query` to `buffer`, at most `size` bytes of it.
/// Returns how many bytes it is: a `size` of zero asks only that.
uint32_t ts_query_analysis(const TSQuery* query, char* buffer, uint32_t size);

/// ts_query_new with the analysis of an earlier query of the same language and source in
/// place of its own; NULL: with its own. One of another query is a TSQueryErrorLanguage
/// where its counts say so, and believed where they do not.
TSQuery* ts_query_new_analyzed(const TSLanguage* language, const char* source, uint32_t source_len,
                               const char* analysis, uint32_t analysis_size, uint32_t* error_offset,
                               TSQueryError* error_type);

#ifdef __cplusplus
}
#endif

#endif // ULSP_ANALYSIS_PARSE_QUERY_ANALYSIS_H
