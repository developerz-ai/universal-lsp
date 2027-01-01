// The words that a language keeps for itself, for who gives something a name. A plugin's
// `completion.keywords` has them, beside those that are words of the language in some places only.
#ifndef ULSP_ENGINE_SRC_INDEX_RESERVED_WORDS_HPP
#define ULSP_ENGINE_SRC_INDEX_RESERVED_WORDS_HPP

#include "analysis/extract/vocabulary.hpp"
#include "analysis/parse/language_registry.hpp"

#include <string_view>

namespace ulsp::indexer {

/// Whether rename_targets() (mutation_safety.hpp) knows what may be called what in `language`, at
/// each place that is written.
bool checks_targets(std::string_view language);

/// Whether nothing of `kind` can be called `word`: `type` of Go. JavaScript and PHP let a member
/// have any name. False for a language whose plugin lists no keywords, and for one that
/// checks_targets(): there the place says it, and not the kind.
bool is_reserved(const analysis::parse::Language& language, std::string_view word,
                 analysis::extract::DefKind kind);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_RESERVED_WORDS_HPP
