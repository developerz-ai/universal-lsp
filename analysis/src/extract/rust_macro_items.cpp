#include "rust_macro_items.hpp"

#include "analysis/extract/rust_macro_names.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/query_runner.hpp"
#include "rust_attributes.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <vector>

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

/// What is between the brackets of `tree`, comments left out: of `$( .. ),*` too. Brackets in
/// it are trees of their own.
std::vector<TSNode> inside(TSNode tree) {
    static constexpr std::array brackets{Text{"("}, Text{")"}, Text{"["},
                                         Text{"]"}, Text{"{"}, Text{"}"}};
    std::vector<TSNode> out;
    bool open = false;
    for (const TSNode child : parse::children(tree)) {
        if (std::ranges::find(brackets, Text(ts_node_type(child))) != brackets.end()) {
            if (open) {
                break;
            }
            open = true;
        } else if (open && !ts_node_is_extra(child)) {
            out.push_back(child);
        }
    }
    return out;
}

/// The name a pattern takes a list of items by, `$item` of `$($item:item)*` and `$t` of
/// `$($t:tt)*`: all it takes but for an attribute before (`#![$meta:meta] $($item:item)*`),
/// and nothing but that where it takes any token. Empty for any other.
Text items_taken(TSNode pattern, Text source) {
    const auto parts = inside(pattern);
    if (parts.empty()) {
        return {};
    }
    auto taken = parts.back();
    if (Text(ts_node_type(taken)) == "token_repetition_pattern") {
        taken = ts_node_named_child_count(taken) == 1 ? ts_node_named_child(taken, 0) : TSNode{};
    }
    if (ts_node_is_null(taken) || Text(ts_node_type(taken)) != "token_binding_pattern") {
        return {};
    }
    const auto kind =
        parse::node_text(ts_node_child_by_field_name(taken, "type", 4), source);
    const bool attributes =
        std::ranges::all_of(parts.begin(), parts.end() - 1, [](TSNode part) {
            const Text type = ts_node_type(part);
            return type == "#" || type == "!" || type == "token_tree_pattern";
        });
    return (kind == "item" && attributes) || (kind == "tt" && parts.size() == 1)
               ? parse::node_text(ts_node_child_by_field_name(taken, "name", 4), source)
               : Text{};
}

/// Follows what a rule writes to where it writes back the items it took.
class Written {
public:
    Written(Text name, Text source) : name_(name), source_(source) {}

    /// The tokens of one level, or of a repetition in it.
    void read(TSNode tokens, int depth) {
        constexpr int max_depth = 16; // repetitions in repetitions
        bool attribute = false;       // after a `#`
        for (const TSNode token : inside(tokens)) {
            const Text type = ts_node_type(token);
            if (type == "#") {
                attribute = true;
                continue;
            }
            if (type == "token_tree") {
                const bool block = source_[ts_node_start_byte(token)] == '{';
                if (attribute) {
                    built_ = built_ || rust_token_removes(token, source_);
                } else {
                    // The items in it are another scope's, or another macro's.
                    lost_ = lost_ || holds_name(token);
                    begun_ = !block;
                }
            } else if (type == "token_repetition" && depth < max_depth) {
                read(token, depth + 1); // `$( #[cfg(unix)] $item )*`, `$( #[$meta] )*`
            } else if (type == "metavariable" && parse::node_text(token, source_) == name_) {
                lost_ = lost_ || begun_ || times_++ != 0;
                conditional_ = built_;
                built_ = false;
            } else {
                begun_ = type != ";"; // a word of an item of the macro's own
            }
            built_ = built_ && (attribute || type == "token_repetition");
            attribute = false;
        }
    }

    bool in_place() const { return !lost_ && times_ == 1; }

    bool conditional() const { return conditional_; }

private:
    bool holds_name(TSNode tree) const {
        parse::TreeCursor cursor(tree);
        for (;;) {
            const auto node = cursor.node();
            if (Text(ts_node_type(node)) == "metavariable" &&
                parse::node_text(node, source_) == name_) {
                return true;
            }
            if (ts_tree_cursor_goto_first_child(cursor.get())) {
                continue;
            }
            while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
                if (!ts_tree_cursor_goto_parent(cursor.get())) {
                    return false;
                }
            }
        }
    }

    Text name_;
    Text source_;
    std::size_t times_ = 0;
    bool built_ = false;       // an attribute above may leave what comes next out
    bool begun_ = false;       // in the middle of an item
    bool lost_ = false;        // written where its items are not the caller's
    bool conditional_ = false; // written under such an attribute
};

} // namespace

std::string_view rust_hands_on(TSNode definition, std::string_view source) {
    bool any = false;
    bool conditional = false;
    for (const TSNode rule : parse::named_children(definition)) {
        if (Text(ts_node_type(rule)) != "macro_rule") {
            continue;
        }
        const auto left = ts_node_child_by_field_name(rule, "left", 4);
        const auto right = ts_node_child_by_field_name(rule, "right", 5);
        if (ts_node_is_null(left) || ts_node_is_null(right)) {
            return {};
        }
        if (inside(left).empty()) {
            continue; // `() => {}`: no rule for a call that is given something
        }
        const auto name = items_taken(left, source);
        Written written(name, source);
        written.read(right, 0);
        if (name.empty() || !written.in_place()) {
            return {};
        }
        any = true;
        conditional = conditional || written.conditional();
    }
    return !any ? std::string_view{} : conditional ? kRustHandsOnBuilt : kRustHandsOn;
}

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
