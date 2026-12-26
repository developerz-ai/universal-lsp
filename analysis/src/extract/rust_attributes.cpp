#include "rust_attributes.hpp"

#include "analysis/extract/rust_macro_names.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/time_limit.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "interner.hpp"
#include "rust_macro_items.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <ranges>
#include <span>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

using Text = std::string_view;

Text type_of(TSNode node) {
    return ts_node_is_null(node) ? Text{} : Text(ts_node_type(node));
}

/// One attribute as written: the segments of its path, and its list if it has one.
struct Attribute {
    std::vector<Text> path;
    TSNode arguments{};
};

/// The segments of a path node: `tokio::test`, `::core::prelude::v1::test`. A path
/// nests to the left one node per segment, so it is walked, not recursed.
void segments_of(TSNode path, Text source, std::vector<Text>& out) {
    const auto first = out.size();
    for (; type_of(path) == "scoped_identifier";
         path = ts_node_child_by_field_name(path, "path", 4)) {
        if (const auto name = ts_node_child_by_field_name(path, "name", 4);
            !ts_node_is_null(name)) {
            out.push_back(parse::node_text(name, source));
        }
    }
    if (!ts_node_is_null(path)) {
        out.push_back(parse::node_text(path, source));
    }
    std::reverse(out.begin() + static_cast<std::ptrdiff_t>(first), out.end());
}

bool comment(Text type) {
    return type == "line_comment" || type == "block_comment";
}

/// The first named child of `node` that is no comment: `#[/* why */ cfg(..)]`.
TSNode first_named(TSNode node) {
    for (const TSNode child : parse::named_children(node)) {
        if (!comment(type_of(child))) {
            return child;
        }
    }
    return {};
}

/// `#[path(..)]`, as the tree has it.
Attribute standalone(TSNode attribute_item, Text source) {
    Attribute out;
    const auto attribute = first_named(attribute_item);
    if (type_of(attribute) == "attribute") {
        segments_of(first_named(attribute), source, out.path);
        out.arguments = ts_node_child_by_field_name(attribute, "arguments", 9);
    }
    return out;
}

/// The attributes `cfg_attr(pred, a, b::c(..), ..)` applies, read from its token
/// list: each path as the tokens spell it (`a`, `::` and on), then its list.
std::vector<Attribute> applied(TSNode list, Text source) {
    std::vector<Attribute> out;
    int segment = 0;
    bool path_ends = false; // past the path of this segment's attribute
    const auto count = ts_node_child_count(list);
    std::uint32_t i = 0;
    for (const TSNode child : parse::children(list)) {
        const auto at = i++;
        const auto type = type_of(child);
        if (comment(type)) {
            continue; // `cfg_attr(unix, /* why */ cfg(..))`
        }
        if (type == ",") {
            ++segment;
            path_ends = false;
            continue;
        }
        if (segment == 0 || path_ends || at == 0 || at + 1 == count) {
            continue; // the predicate, what follows a path, the brackets
        }
        if (out.size() < static_cast<std::size_t>(segment)) {
            out.emplace_back();
        }
        auto& attribute = out.back();
        if (type == "identifier" || type == "crate" || type == "self" || type == "super") {
            attribute.path.push_back(parse::node_text(child, source));
        } else if (type == "token_tree") {
            attribute.arguments = child;
            path_ends = true;
        } else if (type != "::" && type != ":") {
            path_ends = true; // `doc = ".."`
        }
    }
    return out;
}

/// Whether an attribute named one of `names` is on its item, however it is written: on
/// its own, or applied by a `cfg_attr` at any depth. The one reading of both.
bool applies(const Attribute& attribute, Text source, std::span<const Text> names, int depth) {
    constexpr int max_depth = 16; // nobody nests cfg_attr this deep
    const auto name = attribute.path.empty() ? Text{} : attribute.path.back();
    if (std::ranges::find(names, name) != names.end()) {
        return true;
    }
    if (name != "cfg_attr" || ts_node_is_null(attribute.arguments)) {
        return false;
    }
    if (depth == max_depth) {
        return true; // unread: not proven absent
    }
    return std::ranges::any_of(applied(attribute.arguments, source), [&](const Attribute& a) {
        return applies(a, source, names, depth + 1);
    });
}

/// Calls `fn` for each attribute written before `item`, the nearest first, until it says
/// true: comments may stand among them.
template <class Fn>
bool any_attribute(TSNode item, Fn&& fn) {
    for (const TSNode before : parse::siblings_before(item) | std::views::reverse) {
        const auto type = type_of(before);
        if (type == "attribute_item") {
            if (fn(before)) {
                return true;
            }
        } else if (!comment(type)) {
            break;
        }
    }
    return false;
}

/// `#[cfg]`, or a `#[test]`/`#[bench]` only `cfg(test)` builds.
bool removes(TSNode attribute_item, Text source) {
    static constexpr std::array names{Text{"cfg"}, Text{"test"}, Text{"bench"}};
    return applies(standalone(attribute_item, source), source, names, 0);
}

} // namespace

bool rust_exported(TSNode item, std::string_view source) {
    static constexpr std::array names{Text{"macro_export"}, Text{"macro_use"}};
    return any_attribute(item, [&](TSNode attribute_item) {
        return applies(standalone(attribute_item, source), source, names, 0);
    });
}

Span rust_item_block(TSNode item, TSNode owner) {
    for (auto up = parse::parent_of(item); !ts_node_is_null(up) && !ts_node_eq(up, owner);
         up = parse::parent_of(up)) {
        if (std::string_view(ts_node_type(up)) == "block") {
            return {ts_node_start_byte(up), ts_node_end_byte(up)};
        }
    }
    return {};
}

std::string_view rust_aliased(TSNode item, std::string_view source) {
    if (type_of(item) != "type_item") {
        return {};
    }
    auto target = ts_node_child_by_field_name(item, "type", 4);
    if (!ts_node_is_null(target) && type_of(target) == "generic_type") {
        target = ts_node_child_by_field_name(target, "type", 4);
    }
    if (ts_node_is_null(target) ||
        (type_of(target) != "type_identifier" && type_of(target) != "scoped_type_identifier")) {
        return {};
    }
    const auto path = parse::node_text(target, source);
    // `<T as Trait>::Item` and `a::<u8>::B` are more than names.
    return path.find_first_of("<> \t\r\n/") == std::string_view::npos ? path : std::string_view{};
}

bool rust_conditional(TSNode item, std::string_view source) {
    if (any_attribute(item,
                      [&](TSNode attribute_item) { return removes(attribute_item, source); })) {
        return true;
    }
    // `mod a { #![cfg(windows)] ... }`: an inner attribute at the head of its body.
    const auto body = ts_node_child_by_field_name(item, "body", 4);
    for (const TSNode child : parse::named_children(body)) {
        if (type_of(child) == "inner_attribute_item") {
            if (removes(child, source)) {
                return true;
            }
        } else if (!comment(type_of(child))) {
            break;
        }
    }
    return false;
}

std::optional<std::string> rust_relocated(TSNode item, std::string_view source) {
    static constexpr std::array names{Text{"path"}};
    // `#[path = "a/b.rs"]`, its string without an escape; empty for any other spelling.
    const auto written = [&](TSNode attribute_item) {
        const auto value = ts_node_child_by_field_name(first_named(attribute_item), "value", 5);
        const bool plain = type_of(value) == "string_literal" &&
                           ts_node_named_child_count(value) == 1 &&
                           type_of(ts_node_named_child(value, 0)) == "string_content";
        return plain ? std::string(parse::node_text(ts_node_named_child(value, 0), source))
                     : std::string{};
    };
    std::optional<std::string> out;
    any_attribute(item, [&](TSNode attribute_item) {
        const auto attribute = standalone(attribute_item, source);
        if (applies(attribute, source, names, 0)) {
            const bool alone = attribute.path.size() == 1 && attribute.path.front() == "path";
            out = alone && !out ? written(attribute_item) : std::string{}; // two: not known
        }
        return false;
    });
    return out;
}

std::string rust_restriction(TSNode item, std::string_view source) {
    for (const TSNode visibility : parse::named_children(item)) {
        if (type_of(visibility) != "visibility_modifier") {
            continue;
        }
        // `pub(super)` has the word as a child; `pub(in a::b)` the path, named.
        std::vector<Text> path;
        for (const TSNode child : parse::children(visibility)) {
            const auto type = type_of(child);
            if (type == "self" || type == "super" || type == "crate" || type == "identifier" ||
                type == "scoped_identifier") {
                segments_of(child, source, path);
            }
            if (!path.empty()) {
                break;
            }
        }
        std::string out;
        for (const auto segment : path) {
            out += out.empty() ? "" : "::";
            out += segment;
        }
        return out;
    }
    return {};
}

/// Every `macro_rules!` in `root`, in document order.
std::vector<TSNode> macro_definitions(TSNode root) {
    std::vector<TSNode> out;
    parse::TreeCursor cursor(root);
    for (bool more = true; more;) {
        parse::TimeLimit::check();
        if (Text(ts_node_type(cursor.node())) == "macro_definition") {
            out.push_back(cursor.node());
        }
        more = ts_tree_cursor_goto_first_child(cursor.get());
        while (!more && !ts_tree_cursor_goto_next_sibling(cursor.get())) {
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                return out;
            }
        }
        more = true;
    }
    return out;
}

RustMacroBindings::RustMacroBindings(TSNode root, std::string_view source,
                                     const std::stop_token& stop) {
    using Key = std::tuple<Text, std::uint32_t, std::uint32_t>;
    std::map<Key, std::vector<std::uint32_t>> scopes;
    for (const auto definition : macro_definitions(root)) {
        const auto name = ts_node_child_by_field_name(definition, "name", 4);
        if (ts_node_is_null(name)) {
            continue;
        }
        const auto scope = parse::parent_of(definition);
        const auto row = static_cast<std::uint32_t>(bindings_.size());
        bindings_.push_back(
            {definition, rust_passes_items(definition, source, stop),
             rust_conditional(definition, source) || rust_guards_items(definition)});
        scopes[{parse::node_text(name, source), ts_node_start_byte(scope), ts_node_end_byte(scope)}]
            .push_back(row);
    }
    for (const auto& [key, rows] : scopes) {
        const auto& [name, begin, end] = key;
        for (std::size_t i = 0; i < rows.size(); ++i) {
            visible_.add(name, ts_node_end_byte(bindings_[rows[i]].node),
                         i + 1 == rows.size() ? end : ts_node_end_byte(bindings_[rows[i + 1]].node),
                         rows[i]);
        }
    }
    visible_.index();
}

const RustMacroBindings::Binding* RustMacroBindings::find(Text name, std::uint32_t at) const {
    const Binding* found = nullptr;
    visible_.around(name, at, [&](const auto& entry) {
        found = &bindings_[entry.row];
        return false;
    });
    return found;
}

std::vector<RustItemRange> rust_item_ranges(TSNode root, std::string_view source,
                                            const RustMacroBindings& bindings) {
    std::vector<RustItemRange> out;
    parse::TreeCursor cursor(root);
    for (bool more = true; more;) {
        parse::TimeLimit::check();
        const auto node = cursor.node();
        if (type_of(node) == "macro_invocation") {
            const auto list = parse::last_named_child(node);
            std::vector<Text> name;
            segments_of(ts_node_child_by_field_name(node, "macro", 5), source, name);
            if (type_of(list) == "token_tree" && !name.empty()) {
                const auto* binding = name.size() == 1
                                          ? bindings.find(name.back(), ts_node_start_byte(node))
                                          : nullptr;
                const bool pass = binding != nullptr && binding->passes && !binding->conditional;
                const bool known_path = name.size() == 1 || rust_macro_crate(name.front());
                const bool unknown =
                    (binding == nullptr || binding->conditional) &&
                    !(binding == nullptr && known_path && rust_known_macro(name.back())) &&
                    rust_tokens_are_items(list, source);
                if (pass || unknown) {
                    // The braces are the macro's delimiter, not an item: parse what is
                    // between them, on the host text, so nodes keep their offsets.
                    const auto brace = source.substr(ts_node_start_byte(list), 1);
                    if (brace == "{" || brace == "(" || brace == "[") {
                        std::string path;
                        for (std::size_t i = 0; i < name.size(); ++i) {
                            path += i == 0 ? "" : "::";
                            path += name[i];
                        }
                        auto item = node;
                        if (type_of(parse::parent_of(item)) == "expression_statement") {
                            item = parse::parent_of(item);
                        }
                        out.push_back({{ts_node_start_byte(list) + 1, ts_node_end_byte(list) - 1},
                                       pass,
                                       std::move(path),
                                       rust_item_block(node, {}),
                                       ts_node_start_byte(node),
                                       rust_conditional(item, source)});
                    }
                }
            }
        }
        more = ts_tree_cursor_goto_first_child(cursor.get());
        while (!more && !ts_tree_cursor_goto_next_sibling(cursor.get())) {
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                break;
            }
        }
        more = more || !ts_node_eq(cursor.node(), root);
    }
    const auto key = [](const RustItemRange& r) {
        return std::tuple{r.tokens.begin, r.tokens.end};
    };
    std::ranges::sort(out, {}, key);
    const auto again = std::ranges::unique(out, {}, key);
    out.erase(again.begin(), again.end());
    return out;
}

void rust_macro_blocks_into(FileFacts& facts, TSNode root, std::string_view source,
                            std::pmr::memory_resource* scratch,
                            std::span<const RustItemRange> items) {
    Interner intern(facts.strings, scratch);
    std::vector<std::pair<Span, StrRef>> calls;
    const auto extracted = [&](TSNode invocation) {
        const auto list = parse::last_named_child(invocation);
        if (type_of(list) != "token_tree") {
            return false;
        }
        const std::uint32_t begin = ts_node_start_byte(list);
        const std::uint32_t end = ts_node_end_byte(list);
        const auto item = std::ranges::lower_bound(items, begin + 1, {},
                                                   [](const auto& r) { return r.tokens.begin; });
        return item != items.end() && item->tokens.begin == begin + 1 &&
               item->tokens.end == end - 1;
    };
    parse::TreeCursor cursor(root);
    for (bool more = true; more;) {
        parse::TimeLimit::check();
        const auto node = cursor.node();
        if (type_of(node) == "macro_invocation") {
            // Where an item may stand: a statement (`m!(..);`, `m! { .. }`). A block's
            // value (`{ m!(..) }`) is an expression, and writes none.
            auto around = parse::parent_of(node);
            const auto list = parse::last_named_child(node);
            if (type_of(around) == "expression_statement") {
                around = parse::parent_of(around);
            } else if (type_of(list) != "token_tree" ||
                       source.substr(ts_node_start_byte(list), 1) != "{") {
                const auto after = parse::siblings_after(node); // `m!(..);`
                around = !after.empty() && type_of(after.front()) == "empty_statement" ? around
                                                                                       : TSNode{};
            }
            std::vector<Text> name;
            segments_of(ts_node_child_by_field_name(node, "macro", 5), source, name);
            if (type_of(around) == "block" && !name.empty()) {
                const auto list_begin = ts_node_start_byte(list) + 1;
                const auto item = std::ranges::lower_bound(
                    items, list_begin, {}, [](const auto& r) { return r.tokens.begin; });
                const bool payload = extracted(node);
                // `println!`, `tracing::info!`; any other path (`a::info!`) names its own.
                const bool known = (name.size() == 1 || rust_macro_crate(name.front())) &&
                                   rust_known_macro(name.back());
                // One of the project may write none either, given nothing that declares one.
                const bool bare = name.size() == 1 && !rust_may_declare(list, source);
                if (!payload || !item->known) {
                    calls.push_back({{ts_node_start_byte(around), ts_node_end_byte(around)},
                                     payload         ? intern(item->macro)
                                     : known || bare ? intern(name.back())
                                                     : StrRef{}});
                }
            }
        }
        more = ts_tree_cursor_goto_first_child(cursor.get());
        while (!more && !ts_tree_cursor_goto_next_sibling(cursor.get())) {
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                break;
            }
        }
        more = more || !ts_node_eq(cursor.node(), root);
    }
    const auto key = [](const auto& call) {
        return std::tuple{call.first.begin, call.first.end, call.second.offset, call.second.length};
    };
    std::ranges::sort(calls, {}, key);
    const auto again = std::ranges::unique(calls, {}, key);
    calls.erase(again.begin(), again.end());
    for (const auto& [block, name] : calls) {
        facts.macro_blocks.push_back(block);
        facts.macro_names.push_back(name);
    }
}

} // namespace ulsp::analysis::extract::detail
