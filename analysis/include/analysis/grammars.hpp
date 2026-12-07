// The tree-sitter grammars compiled into this binary, keyed by language id, with
// their tags and highlights queries embedded as text. Built from
// third_party/manifest.json (cmake/Grammars.cmake); nothing is read from disk at
// runtime.
#ifndef ULSP_ANALYSIS_GRAMMARS_HPP
#define ULSP_ANALYSIS_GRAMMARS_HPP

#include <tree_sitter/api.h>

#include <span>
#include <string_view>

namespace ulsp::analysis {

/// One compiled-in grammar.
struct Grammar {
    /// Language id, e.g. "tsx". Unique across the registry.
    std::string_view id;
    const TSLanguage* language;
    /// tags.scm source (definitions and references), ready for ts_query_new.
    std::string_view tags_query;
    /// highlights.scm source, ready for ts_query_new.
    std::string_view highlights_query;
};

/// Every compiled-in grammar, in manifest order.
[[nodiscard]] std::span<const Grammar> grammars();

/// The grammar registered as `id`, or nullptr when this build has none by that id.
[[nodiscard]] const Grammar* find_grammar(std::string_view id);

} // namespace ulsp::analysis

#endif // ULSP_ANALYSIS_GRAMMARS_HPP
