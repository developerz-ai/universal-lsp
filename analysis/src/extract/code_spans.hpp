// Inline code spans of Markdown prose (FileFacts::code_spans): what links a doc
// to the definitions it names. Fenced and indented code and HTML blocks are
// not prose: their contents are no spans.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CODE_SPANS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CODE_SPANS_HPP

#include "analysis/extract/file_facts.hpp"

#include <tree_sitter/api.h>

#include <cstddef>
#include <memory_resource>
#include <stop_token>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// A code span in a block's prose: its opening backtick run and what stands
/// between the two runs, as byte offsets.
struct InlineCode {
    std::size_t opening = 0;
    std::size_t begin = 0;
    std::size_t end = 0;

    friend bool operator==(const InlineCode&, const InlineCode&) = default;
};

/// The code spans of `prose` by the inline grammar, appended to `out`. False
/// when `stop` was requested.
bool parse_code(std::string_view prose, const std::stop_token& stop, std::vector<InlineCode>& out);

/// The same for prose that needs no parser, some twenty times cheaper: every
/// backtick run closes at the next one, and nothing in the prose (HTML, an
/// autolink, an escape, math, a link's target or label) could bind a backtick
/// more tightly than a code span does. False, with `out` as it was, for any
/// other prose.
bool pair_code(std::string_view prose, std::vector<InlineCode>& out);

/// Fills `facts.code_spans` from a tree of the Markdown block grammar over
/// `source`. False when `stop` was requested before the end.
bool code_spans_into(FileFacts& facts, TSNode root, std::string_view source,
                     const std::stop_token& stop, std::pmr::memory_resource* scratch);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CODE_SPANS_HPP
