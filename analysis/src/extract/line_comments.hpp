// Line comments, for what reads the source backwards from a name: the last character of
// one is a sentence's, no operator.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_LINE_COMMENTS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_LINE_COMMENTS_HPP

#include <tree_sitter/api.h>

#include <cstdint>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// `at`, or where the line comments just before it start, when the last of them ends as a
/// member access would (`the store.`). The tree of `root` says what is a comment.
std::uint32_t before_comments(std::string_view source, std::uint32_t at, TSNode root);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_LINE_COMMENTS_HPP
