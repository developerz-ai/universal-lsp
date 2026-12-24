#include "rust_macro_items.hpp"

#include "analysis/extract/rust_macro_names.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/query_runner.hpp"

#include <algorithm>
#include <array>

namespace ulsp::analysis::extract::detail {
namespace {

using Text = std::string_view;

constexpr std::array kItemWords{Text{"const"}, Text{"enum"}, Text{"extern"}, Text{"fn"},
                                Text{"impl"},  Text{"mod"},  Text{"static"}, Text{"struct"},
                                Text{"trait"}, Text{"type"}, Text{"union"},  Text{"use"}};

/// `token` starts an item. The words for a macro are identifiers among tokens.
bool item_word(TSNode token, Text source) {
    const Text type = ts_node_type(token);
    if (type == "identifier") {
        const auto word = parse::node_text(token, source);
        return word == "macro_rules" || word == "macro";
    }
    return std::ranges::find(kItemWords, type) != kItemWords.end();
}

/// Reads tokens in order, for the macros called among them.
class MacroCalls {
public:
    /// The next token is what a macro is given.
    bool given() const { return called_; }

    /// Reads `token`. True when it is what a macro is given that may write an item: any
    /// but those rust_macro_names.hpp knows.
    bool may_write(TSNode token, Text source) {
        const Text type = ts_node_type(token);
        const bool other =
            called_ && (type == "token_tree" || type == "token_repetition") &&
            (!rust_known_macro(name_) || !(crate_.empty() || rust_macro_crate(crate_)));
        called_ = type == "!" && !name_.empty();
        if (type == "::") {
            crate_ = name_;
        } else if (type == "identifier" || type == "metavariable") {
            name_ = parse::node_text(token, source);
        } else if (type != "!") {
            name_ = {};
            crate_ = {};
        }
        return other;
    }

private:
    Text crate_;          // `tracing` of `tracing::info`
    Text name_;           // the word before this token, where it can be a macro's
    bool called_ = false; // a `!` stands behind it
};

/// `tokens`, one level of what a rule writes, declare nothing beside the call. A `$( .. )*`
/// is of the same level; a `{ .. }` in it is a block, or a literal's, that keeps its names.
/// `binding`: they are in the pattern of a `let`.
bool writes_no_item(TSNode tokens, Text source, bool binding, int depth) {
    constexpr int max_depth = 16; // repetitions in repetitions
    if (depth == max_depth) {
        return false;
    }
    MacroCalls calls;
    for (const TSNode token : parse::children(tokens)) {
        const Text type = ts_node_type(token);
        if (item_word(token, source) || (binding && type == "metavariable")) {
            return false; // `let $x = ..`: the caller's `x`, from here on
        }
        const bool block =
            type == "token_tree" && !calls.given() && source[ts_node_start_byte(token)] == '{';
        if (calls.may_write(token, source)) {
            return false;
        }
        if (!block && (type == "token_repetition" || type == "token_tree") &&
            !writes_no_item(token, source, binding, depth + 1)) {
            return false;
        }
        binding = (binding || type == "let") && type != "=" && type != ";";
    }
    return true;
}

} // namespace

bool rust_writes_no_item(TSNode definition, std::string_view source) {
    bool any = false;
    for (const TSNode rule : parse::named_children(definition)) {
        if (Text(ts_node_type(rule)) != "macro_rule") {
            continue;
        }
        const auto right = ts_node_child_by_field_name(rule, "right", 5);
        if (ts_node_is_null(right) || !writes_no_item(right, source, false, 0)) {
            return false;
        }
        any = true;
    }
    return any;
}

bool rust_may_declare(TSNode tree, std::string_view source) {
    // Walked, not recursed: what a macro is given nests as deep as its author likes. A
    // call's tokens follow each other in the walk too, its name, `!` and what it is given.
    MacroCalls calls;
    parse::TreeCursor cursor(tree);
    for (bool more = true; more;) {
        const TSNode token = cursor.node();
        if (Text(ts_node_type(token)) == "let" || item_word(token, source) ||
            calls.may_write(token, source)) {
            return true;
        }
        more = ts_tree_cursor_goto_first_child(cursor.get());
        while (!more && !ts_tree_cursor_goto_next_sibling(cursor.get())) {
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                return false;
            }
        }
        more = true;
    }
    return false;
}

} // namespace ulsp::analysis::extract::detail
