// What tree-sitter's analysis finds out about each query of the official plugins, made when
// the binary was built (analysis/src/grammars/analyze_queries_main.cpp).
//
// Analyzing a query is 99% of compiling it: 0.5 s of CPU for Swift's, 2.3 s for all of the
// official ones. A process pays that for a query of an installed plugin and for a structural
// search, and for no other. analysis_steps_test holds it to that.
#ifndef ULSP_ANALYSIS_PARSE_ANALYZED_QUERIES_HPP
#define ULSP_ANALYSIS_PARSE_ANALYZED_QUERIES_HPP

#include <cstdint>
#include <span>
#include <string_view>

namespace ulsp::analysis::parse {

struct AnalyzedQuery {
    /// The id of the grammar it was analyzed for: another one's parse table says otherwise.
    std::string_view grammar;
    /// core::hash64 of the text given to tree-sitter: without leading runs (leading_runs.hpp).
    std::uint64_t text = 0;
    /// The bytes of ts_query_analysis (analysis/parse/query_analysis.h).
    std::string_view analysis;
};

/// Every one the build made, by official plugin.
std::span<const AnalyzedQuery> analyzed_queries() noexcept;

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_ANALYZED_QUERIES_HPP
