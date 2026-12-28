// One TSParser and one TSQueryCursor per worker thread, created on first use and
// freed at thread exit. The language is switched per file; nothing else about a
// parser is shared, so a worker never locks to parse.
//
// Cancellation seam: `parse` hands the job's stop_token to tree-sitter's progress
// callback, which tree-sitter polls every ~100 parse operations. A stop request
// aborts the parse and surfaces as a `Cancelled` failure, never a partial tree.
#ifndef ULSP_ANALYSIS_PARSE_PARSER_POOL_HPP
#define ULSP_ANALYSIS_PARSE_PARSER_POOL_HPP

#include "analysis/parse/prefix_macros.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "engine/core/error.hpp"

#include <cstdint>
#include <span>
#include <stop_token>
#include <string_view>
#include <vector>

namespace ulsp::analysis::parse {

struct ParseRequest {
    const TSLanguage* language = nullptr;
    std::string_view bytes;
    /// The previous tree, already `ts_tree_edit`ed, for an incremental reparse.
    const TSTree* old_tree = nullptr;
    /// Restrict parsing to these host ranges (injections). Empty: the whole text.
    std::span<const TSRange> included_ranges;
    /// Where to put unseen_macros() of `bytes`, found on the way; null: nowhere.
    std::vector<MacroSpan>* unseen = nullptr;
};

/// Parses on the calling thread's parser. In C and C++ the parser reads spaces for the
/// macros in front of a declaration (prefix_macros.hpp); offsets are the text's. Which
/// words those are an edit elsewhere can change, so `old_tree` is not for a text that has
/// or had some. Fails with `Cancelled` when `stop`
/// is requested before the parse finishes. Throws `InvariantError` for a null
/// language, text over 4 GiB, or a grammar whose ABI the runtime rejects.
core::Result<TreeHandle> parse(const ParseRequest& request, const std::stop_token& stop);

/// The calling thread's query cursor, with `match_limit` set. Borrowed for one
/// query run at a time: query_runner holds it for the duration of a run and
/// refuses re-entry.
TSQueryCursor* thread_query_cursor(std::uint32_t match_limit);

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_PARSER_POOL_HPP
