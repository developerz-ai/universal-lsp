#include "rust_macro_items.hpp"

#include "analysis/extract/rust_macro_names.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/time_limit.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract::detail {

bool rust_guards_items(TSNode definition) {
    parse::TreeCursor cursor(definition);
    for (bool more = true; more;) {
        parse::TimeLimit::check();
        if (std::string_view(ts_node_type(cursor.node())) == "#") {
            return true;
        }
        more = ts_tree_cursor_goto_first_child(cursor.get());
        while (!more) {
            if (ts_node_eq(cursor.node(), definition)) {
                return false;
            }
            more = ts_tree_cursor_goto_next_sibling(cursor.get());
            if (!more && !ts_tree_cursor_goto_parent(cursor.get())) {
                return false;
            }
        }
    }
    return false;
}

namespace {

using Text = std::string_view;

constexpr std::array kItemWords{Text{"const"},       Text{"enum"}, Text{"extern"}, Text{"fn"},
                                Text{"impl"},        Text{"mod"},  Text{"static"}, Text{"struct"},
                                Text{"trait"},       Text{"type"}, Text{"union"},  Text{"use"},
                                Text{"macro_rules"}, Text{"macro"}};

/// `token` starts an item. The words for a macro are identifiers among tokens.
bool item_word(TSNode token, Text source) {
    const Text type = ts_node_type(token);
    if (type == "identifier") {
        const auto word = parse::node_text(token, source);
        return word == "macro_rules" || word == "macro";
    }
    return std::ranges::find(kItemWords, type) != kItemWords.end();
}

/// The `$name` of `$name:item`, and whether a rule's matcher and body use it as an
/// item passed on. `_` marks one that is bound but never handed on.
class ItemMetavariables {
public:
    void matcher(TSNode node, Text source, const std::stop_token& stop) {
        parse::TreeCursor cursor(node);
        for (bool more = true; more;) {
            if (stop.stop_requested()) {
                return;
            }
            parse::TimeLimit::check();
            const auto token = cursor.node();
            if (Text(ts_node_type(token)) == "token_binding_pattern") {
                const auto type = ts_node_child_by_field_name(token, "type", 4);
                const auto name = ts_node_child_by_field_name(token, "name", 4);
                if (!ts_node_is_null(type) && !ts_node_is_null(name) &&
                    parse::node_text(type, source) == "item") {
                    names_.emplace_back(parse::node_text(name, source), false);
                }
            }
            more = ts_tree_cursor_goto_first_child(cursor.get());
            while (!more) {
                if (ts_node_eq(cursor.node(), node)) {
                    return;
                }
                more = ts_tree_cursor_goto_next_sibling(cursor.get());
                if (!more && !ts_tree_cursor_goto_parent(cursor.get())) {
                    return;
                }
            }
            more = true;
        }
    }

    void body(TSNode node, Text source, const std::stop_token& stop) {
        parse::TreeCursor cursor(node);
        for (bool more = true; more;) {
            if (stop.stop_requested()) {
                return;
            }
            parse::TimeLimit::check();
            const auto token = cursor.node();
            if (Text(ts_node_type(token)) == "metavariable") {
                for (auto& [name, passed] : names_) {
                    if (name == parse::node_text(token, source)) {
                        passed = true;
                    }
                }
            }
            // Only repetitions emit items at this level. A token_tree is a nested
            // block, literal or another macro's arguments, not a direct emission.
            const Text type = ts_node_type(token);
            more = (ts_node_eq(token, node) || type == "token_repetition") &&
                   ts_tree_cursor_goto_first_child(cursor.get());
            while (!more) {
                if (ts_node_eq(cursor.node(), node)) {
                    return;
                }
                more = ts_tree_cursor_goto_next_sibling(cursor.get());
                if (!more && !ts_tree_cursor_goto_parent(cursor.get())) {
                    return;
                }
            }
            more = true;
        }
    }

    bool all() const {
        return !names_.empty() &&
               std::ranges::all_of(names_, [](const auto& entry) { return entry.second; });
    }

private:
    std::vector<std::pair<Text, bool>> names_;
};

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
        parse::TimeLimit::check();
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

bool rust_passes_items(TSNode definition, std::string_view source, const std::stop_token& stop) {
    bool any = false;
    for (const TSNode rule : parse::named_children(definition)) {
        if (Text(ts_node_type(rule)) != "macro_rule") {
            continue;
        }
        const auto left = ts_node_child_by_field_name(rule, "left", 4);
        const auto right = ts_node_child_by_field_name(rule, "right", 5);
        if (ts_node_is_null(left) || ts_node_is_null(right)) {
            return false;
        }
        ItemMetavariables items;
        items.matcher(left, source, stop);
        items.body(right, source, stop);
        if (!items.all()) {
            return false;
        }
        any = true;
    }
    return any;
}

bool rust_tokens_are_items(TSNode tree, std::string_view source) {
    // A token tree's children are single tokens, including the braces and every
    // name. What makes it item-shaped is an item keyword after a delimiter.
    auto text = parse::node_text(tree, source);
    if (text.size() < 2) {
        return false;
    }
    text.remove_prefix(1);
    text.remove_suffix(1);
    for (const auto word : kItemWords) {
        for (std::size_t at = text.find(word); at != std::string_view::npos;
             at = text.find(word, at + 1)) {
            const bool head = at == 0 || text[at - 1] == '\n' || text[at - 1] == '{' ||
                              text[at - 1] == ' ' || text[at - 1] == '\t';
            const auto after = at + word.size();
            const bool whole =
                after == text.size() ||
                (!std::isalnum(static_cast<unsigned char>(text[after])) && text[after] != '_');
            if (head && whole) {
                return true;
            }
        }
    }
    return false;
}

bool rust_may_declare(TSNode tree, std::string_view source) {
    // Walked, not recursed: what a macro is given nests as deep as its author likes. A
    // call's tokens follow each other in the walk too, its name, `!` and what it is given.
    MacroCalls calls;
    parse::TreeCursor cursor(tree);
    for (bool more = true; more;) {
        parse::TimeLimit::check();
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
