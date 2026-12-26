// What the attributes of a Rust item say about whether it is built, what sees it, what a type
// alias stands for, and where a macro may write items nobody sees.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_RUST_ATTRIBUTES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_RUST_ATTRIBUTES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/support/scoped_rows.hpp"

#include <tree_sitter/api.h>

#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// `item` may be left out of the build: an attribute written before it, or an inner
/// one at the head of its body, is `#[cfg(..)]`, a `#[cfg_attr(..)]` that can apply
/// one (anywhere in its list, nested ones too), or a `#[test]`/`#[bench]` that only
/// `cfg(test)` builds. An attribute macro is taken to keep its item.
bool rust_conditional(TSNode item, std::string_view source);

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

struct RustItemRange;

/// FileFacts::macro_blocks and macro_names: each block that calls a macro where an
/// item may stand, as a statement, with the name when that may write no item: a known
/// macro's (rust_macro_names.hpp), or one of the project's (rust_macro_items.hpp). The
/// resolver decides whether it is.
void rust_macro_blocks_into(FileFacts& facts, TSNode root, std::string_view source,
                            std::pmr::memory_resource* scratch,
                            std::span<const RustItemRange> items);

/// A span of a call's tokens that should be read again as items, and whether the
/// macro that gets them is known to pass items on: `known` rows stay certain, others
/// are candidates. From syntax alone, with no macro expansion.
struct RustItemRange {
    Span tokens;
    bool known = false;
    std::string macro;
    Span block;
    std::uint32_t invocation = 0;
    bool conditional = false;
};

/// Textual bindings built once per file. Visibility intervals end at the next
/// declaration in the same scope, so lookup visits only enclosing scopes.
class RustMacroBindings {
public:
    RustMacroBindings(TSNode root, std::string_view source, const std::stop_token& stop);

    struct Binding {
        TSNode node;
        bool passes;
        bool conditional;
    };

    const Binding* find(std::string_view name, std::uint32_t at) const;

private:
    std::vector<Binding> bindings_;
    ScopedRows<std::string_view> visible_;
};

/// Item-shaped token trees, using the file's already indexed textual bindings.
std::vector<RustItemRange> rust_item_ranges(TSNode root, std::string_view source,
                                            const RustMacroBindings& bindings);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_RUST_ATTRIBUTES_HPP
