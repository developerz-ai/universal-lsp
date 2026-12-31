// A text that is written by itself, put where the lines begin elsewhere.
#ifndef ULSP_ENGINE_SRC_EDIT_REINDENT_HPP
#define ULSP_ENGINE_SRC_EDIT_REINDENT_HPP

#include "analysis/parse/language_registry.hpp"

#include <optional>
#include <stop_token>
#include <string>
#include <string_view>

namespace ulsp::edit {

/// Whether what a definition is in is said by where its lines begin.
bool indentation_nests(std::string_view language);

/// The blanks that the line of byte `at` begins with.
std::string_view indentation(std::string_view text, std::size_t at);

/// `text` with `indent` where each of its lines has the indentation of its first one. `begun`: the
/// place has it already, before the first line. A line inside a string stays as it is, for it is a
/// part of the value; that of a doc string goes along where it can. Nullopt when another line does
/// not begin so: nobody can say then where it belongs.
std::optional<std::string> reindented(const analysis::parse::Language& language,
                                      std::string_view text, std::string_view indent, bool begun,
                                      const std::stop_token& stop);

} // namespace ulsp::edit

#endif // ULSP_ENGINE_SRC_EDIT_REINDENT_HPP
