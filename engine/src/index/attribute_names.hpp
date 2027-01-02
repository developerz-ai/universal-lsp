// How C# writes the name of an attribute: `[Shop.Audit]` and `[Shop . /* ours */ Audit]` are one.
#ifndef ULSP_ENGINE_SRC_INDEX_ATTRIBUTE_NAMES_HPP
#define ULSP_ENGINE_SRC_INDEX_ATTRIBUTE_NAMES_HPP

#include <string>
#include <string_view>

namespace ulsp::indexer {

/// Whether `text` may write `owner.word`, with blanks and comments around the dots or without. What
/// is a string is not told apart, so a yes is to be looked at, and a no is one.
bool behind_a_dot(std::string_view text, std::string_view owner, std::string_view word);

/// Whether `text` may write `word<`, or `wordAttribute<`, with what may stand before the sign.
bool takes_types(std::string_view text, std::string_view word);

/// `written`, the name of an attribute, without the blanks and comments in it.
std::string attribute_name(std::string_view written);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_ATTRIBUTE_NAMES_HPP
