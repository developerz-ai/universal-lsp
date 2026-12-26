// What a Rust macro of the project can write into the block that calls it, read from its
// definition: nothing is expanded.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_RUST_MACRO_ITEMS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_RUST_MACRO_ITEMS_HPP

#include <tree_sitter/api.h>

#include <stop_token>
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

/// Every rule takes item metavariables and forwards all of them directly at item
/// level, never through another macro. A conservative proof independent of arm selection:
/// mixed forwarding/discarding rules are not proven without expanding a particular call.
bool rust_passes_items(TSNode definition, std::string_view source,
                       const std::stop_token& stop = {});

/// Attributes in a transcriber may remove or transform the emitted items.
bool rust_guards_items(TSNode definition);

/// The tokens of `tree`, what a macro is given, read as item-shaped: they hold an item
/// keyword where an item could start. A hint for unknown macros, not a parse.
bool rust_tokens_are_items(TSNode tree, std::string_view source);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_RUST_MACRO_ITEMS_HPP
