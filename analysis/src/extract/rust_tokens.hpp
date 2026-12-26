// The names a Rust macro is given, or writes: its arguments and its rules are token
// trees, which the grammar leaves unread. Read here as the expressions they are for
// `assert_eq!(limit(), LIMIT)`, and as what may be one in any other macro.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_RUST_TOKENS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_RUST_TOKENS_HPP

#include "analysis/extract/vocabulary.hpp"

#include <tree_sitter/api.h>

#include <functional>
#include <string_view>
#include <unordered_set>

namespace ulsp::analysis::extract::detail {

/// A name used in a token tree.
struct RustTokenRef {
    RefContext context = RefContext::read;
    TSNode name{};
    /// The type whose field the name is (`Config { limit: 1 }`); else null.
    TSNode owner{};
    /// Beside a read of the same name: the field of `Config { limit }`.
    bool also = false;
    /// The macro decides what becomes of it: never certain.
    bool guarded = false;
    /// A bare name a local variable may have.
    bool maybe_local = false;
};

/// The uses in `tree`: the arguments of a macro or an attribute, or a `macro_rules!`
/// arm's right side. Certain are the arguments of the standard macros that take
/// expressions, and what a rule spells from `$crate`.
void rust_token_refs(TSNode tree, std::string_view source,
                     const std::function<void(const RustTokenRef&)>& use);

/// The names the tokens of `tree` bind, wherever in it: `|x|`, `let x`, `for x in`,
/// `Some(x) =>`.
std::unordered_set<std::string_view> rust_token_bindings(TSNode tree, std::string_view source);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_RUST_TOKENS_HPP
