// What a Rust macro of the project can write into the block that calls it, and what it makes
// of the items it is given, read from its definition: nothing is expanded.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_RUST_MACRO_ITEMS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_RUST_MACRO_ITEMS_HPP

#include <tree_sitter/api.h>

#include <string_view>

namespace ulsp::analysis::extract::detail {

/// No rule of `definition`, a `macro_rules!`, writes an item or a name of its caller's
/// beside the call: outside of its own braces it has no word that declares one, no `let`
/// of what it is given, and calls no macro but those rust_macro_names.hpp knows. What it
/// is given may still hold one (rust_may_declare()).
bool rust_writes_no_item(TSNode definition, std::string_view source);

/// The tokens of `tree`, what a macro is given, have a word that declares a name, `fn`,
/// `let`, `use`, or a call of a macro that may write one.
bool rust_may_declare(TSNode tree, std::string_view source);

/// kRustHandsOn or kRustHandsOnBuilt where every rule of `definition`, a `macro_rules!`, takes
/// a list of items (`$($item:item)*`, `$($t:tt)*`) and writes it back once, beside the call:
/// not in a `mod` or a function of its own, and to no other macro. Else empty.
std::string_view rust_hands_on(TSNode definition, std::string_view source);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_RUST_MACRO_ITEMS_HPP
