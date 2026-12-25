// Two builds of tree-sitter's query.c, each behind one call that writes down everything
// it decides about a query, as text, so the two compare with ==. The caller frees it.
#ifndef ULSP_TESTS_ANALYSIS_QUERY_BUILD_H
#define ULSP_TESTS_ANALYSIS_QUERY_BUILD_H

#ifdef QUERY_BUILD
#include "query_names.h" // before api.h, which has to declare the names this gives
#endif

#include <stddef.h>
#include <stdint.h>
#include <tree_sitter/api.h>

#ifdef __cplusplus
extern "C" {
#endif

/// The kind and offset of the error; or the compiled query, field by field with what the
/// analysis added to each step, then every match and every capture in each root, in order,
/// over the whole tree and over three byte ranges of it.
char* upstream_examine(const TSLanguage* language, const char* source, uint32_t length,
                       const TSNode* roots,
                       size_t root_count); ///< the pinned release's file, untouched
char* patched_examine(const TSLanguage* language, const char* source, uint32_t length,
                      const TSNode* roots, size_t root_count); ///< the file the product compiles
/// The same of a second query of `source`, which gets the first one's analysis and makes none.
char* patched_examine_recalled(const TSLanguage* language, const char* source, uint32_t length,
                               const TSNode* roots, size_t root_count);

#ifdef __cplusplus
}
#endif

#endif // ULSP_TESTS_ANALYSIS_QUERY_BUILD_H
