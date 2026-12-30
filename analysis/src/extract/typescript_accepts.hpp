// What each of several TypeScript signatures of one function accepts, for a call to be held against
// (resolve/signatures.hpp): of `pick(at: 'row' | 'desk', n?: number)` it is `'row'|'desk',?n`.
// typescript_signatures.hpp has the types whose members a parameter has; here a type is told as far
// as the way an argument is written may say that it is none of it. The marks are those of
// extract::kPasses, and
//
//   .    a type that is not read: maybe
//   *    anything: `any`, `unknown`, a `T` that nothing else has a say in
//   i    a symbol or a bigint
//   =    one number, `''` one text that is no word
//   c2   a function that takes two, and what it returns is not looked at; `c` any other
//   ?s   may be left out, and `...s` any number of them; `...?` a list that says how many
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_TYPESCRIPT_ACCEPTS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_TYPESCRIPT_ACCEPTS_HPP

#include <tree_sitter/api.h>

#include <optional>
#include <string>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// Of `definition`, one of several signatures that stand one after another; nullopt for the only
/// one, and for the function behind the others, which no call sees. A parse::ParentCache is open.
std::optional<std::string> typescript_accepts(TSNode definition, std::string_view source);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_TYPESCRIPT_ACCEPTS_HPP
