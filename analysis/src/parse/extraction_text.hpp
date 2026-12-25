// The query texts a language's files are extracted with, composed of its tags.scm, its
// facts query and the patterns the extractor needs for itself. Two read them: a process
// compiles them (extraction_query.cpp), and the build analyzes them, so that the process need
// not (parse/analyzed_queries.hpp).
#ifndef ULSP_ANALYSIS_SRC_PARSE_EXTRACTION_TEXT_HPP
#define ULSP_ANALYSIS_SRC_PARSE_EXTRACTION_TEXT_HPP

#include "analysis/parse/route_patterns.hpp"
#include "analysis/parse/ts_handles.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace ulsp::analysis::parse {

struct ExtractionText {
    /// The patterns that may start at any node: tags.scm's, the facts query's from `facts_at`,
    /// the extractor's own from `own_at`. The first of those is the root's sentinel
    /// (Queries::root_sentinel) when there is a `rooted`.
    std::string anywhere;
    std::size_t facts_at = 0;
    std::size_t own_at = 0;
    /// Those that start at the tree's root node, the facts query's from `rooted_facts_at`.
    /// Empty: the language has none.
    std::string rooted;
    std::size_t rooted_facts_at = 0;
    /// The facts query's patterns of routes, and what a file must hold for them to match.
    std::string routes;
    RouteText route_text;
};

/// `id`: the language's, whose type parameters are read (none for "cpp").
ExtractionText extraction_text(const TSLanguage* language, std::string_view tags,
                               std::string_view facts, std::string_view id);

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_SRC_PARSE_EXTRACTION_TEXT_HPP
