// What a language says to a name at one place of a file, for the languages that checks_targets()
// (reserved_words.hpp) names. A reason is the end of a sentence that begins with the name; "":
// none.
#ifndef ULSP_ENGINE_SRC_INDEX_NAME_REASONS_HPP
#define ULSP_ENGINE_SRC_INDEX_NAME_REASONS_HPP

#include "analysis/parse/language_registry.hpp"

#include <tree_sitter/api.h>

#include <cstdint>
#include <string_view>

namespace ulsp::indexer {

/// Whether `word` is one of `words`, which are apart by one blank each.
bool word_in(std::string_view words, std::string_view word);

/// Whether the code of `block` begins with "use strict".
bool directive(TSNode block, std::string_view text);
/// Whether the script at `path`, whose root is `root`, is a module.
bool module(TSNode root, std::string_view path);

/// `node` is where the name stands, or stood, in `text`.
std::string_view ts_reason(TSNode node, std::string_view word, std::string_view path,
                           std::string_view text, bool is_module, bool root_strict);
std::string_view rust_reason(std::string_view word, bool raw, std::uint16_t edition);
std::string_view java_reason(TSNode node, std::string_view word);
std::string_view cs_reason(TSNode node, std::string_view word, bool verbatim,
                           std::string_view text);

/// Whether `word` may be more than a name anywhere in `language`: one that a reason above or the
/// grammar knows. Any other is a name wherever one stands.
bool means_something(const analysis::parse::Language& language, std::string_view word);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_NAME_REASONS_HPP
