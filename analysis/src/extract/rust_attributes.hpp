// What the attributes of a Rust item say about whether it is built, what sees it, what a type
// alias stands for, and where a macro may write items nobody sees.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_RUST_ATTRIBUTES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_RUST_ATTRIBUTES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/extract/prose.hpp"

#include <tree_sitter/api.h>

#include <memory_resource>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// `item` may be left out of the build: an attribute written before it or before the `extern`
/// block it is in, or an inner one at the head of its body or of that block's, is `#[cfg(..)]`, a
/// `#[cfg_attr(..)]` that can apply one (anywhere in its list, nested ones too), or a
/// `#[test]`/`#[bench]` that only `cfg(test)` builds. An attribute macro is taken to keep its item.
bool rust_conditional(TSNode item, std::string_view source);

/// `attribute_item` is one of those.
bool rust_removes(TSNode attribute_item, std::string_view source);

/// The same of an attribute a macro writes, its brackets and what is in them as tokens. One
/// that is not told, `#[$meta]`, may be.
bool rust_token_removes(TSNode brackets, std::string_view source);

/// `#[macro_export]` or `#[macro_use]` is on `item`, a macro or a module: its macros are
/// shown outside of it.
bool rust_exported(TSNode item, std::string_view source);

/// The file a `#[path = ".."]` before `item`, a `mod`, names, as it is written there:
/// the layout does not say where the module's file is. Empty where that is not told: a
/// `cfg_attr` applies it, there are two, its string has an escape. Nullopt with none.
std::optional<std::string> rust_relocated(TSNode item, std::string_view source);

/// The module the visibility of `item` shows it in, as a path: `self` for
/// `pub(self)` and `pub(in self)`, `super` for `pub(super)`, `crate::a` for
/// `pub(in crate::a)`, `crate` for `pub(crate)`. Empty for `pub`, or with none. Read
/// from the syntax, comments left out.
std::string rust_restriction(TSNode item, std::string_view source);

/// The innermost `block` around a Rust item, below `owner` (its parent definition's
/// node; null at the top): all that sees it. Empty for an item in no block.
Span rust_item_block(TSNode item, TSNode owner);

/// The path `type K = a::Kind<u8>;` gives another name to, without its arguments: `a::Kind`.
/// Empty for any other item, and where the right side is no path (`type P = &Kind`).
std::string_view rust_aliased(TSNode item, std::string_view source);

/// FileFacts::macro_blocks and macro_names: each block that calls a macro where an
/// item may stand, as a statement, and each call among the items of a module, with the name
/// when that may write no item: a known macro's (rust_macro_names.hpp), or one of the
/// project's (rust_macro_items.hpp). The resolver decides whether it is. `prose` finds the file's
/// on the way, if it is there.
void rust_macro_blocks_into(FileFacts& facts, TSNode root, std::string_view source,
                            ProseFinder* prose, std::pmr::memory_resource* scratch);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_RUST_ATTRIBUTES_HPP
