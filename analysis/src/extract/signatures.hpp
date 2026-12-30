// What tells a method from another of its name, and says what it overrides: its parameters
// as they are spelled (Defs::parameters), C++'s words around its name, and the trait a Rust
// `impl` is of. Read off the syntax of one file; whether two of them are one is the
// resolver's to say (resolve/override_rules.cpp).
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_SIGNATURES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_SIGNATURES_HPP

#include "analysis/extract/rules.hpp"

#include <tree_sitter/api.h>

#include <string>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// Whether parameters_of() tells a `kind` of `language` from others of its name.
bool told_by_parameters(std::string_view language, DefKind kind);

/// Defs::parameters of `method`, whose name is at byte `at`. Empty in a language where a class has
/// one method of a name, and where they are not plainly said.
std::string parameters_of(std::string_view language, TSNode method, std::string_view source,
                          std::uint32_t at);

/// The Defs::type of `item` that its syntax says by itself: what a Rust alias stands for, what a
/// TypeScript one is the `typeof`, and kTellsType of a TypeScript function. Empty for any other.
std::string stated_type(std::string_view language, TSNode item, std::string_view source);

/// modifier::virtual_, override_ and final_ of a C++ member function: they stand before and
/// behind its declarator, and `method` may be that declarator alone.
Modifiers cpp_virtual(TSNode method, std::string_view source);

/// Defs::receiver of `item`: `named`, what a rule captured as @receiver, else the trait of the
/// `impl` a Rust item is written in without its arguments, `Load` of `impl<T> Load<T> for
/// Store`. Of a function of a script given_object(). Empty for anything else.
std::string receiver_of(std::string_view language, DefKind kind, TSNode item, TSNode named,
                        std::string_view source);
/// Whether what a Kotlin extension is written for says more than its type: `List<Id>`, where a
/// parameter of its own, `fun <T> List<T>.half()`, or a `*` says nothing.
bool narrowed(TSNode item, TSNode receiver, std::string_view source);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_SIGNATURES_HPP
