#include "rust_attributes.hpp"

#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/ts_handles.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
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

/// The segments of a path node: `tokio::test`, `::core::prelude::v1::test`.
void segments_of(TSNode path, Text source, std::vector<Text>& out) {
    if (type_of(path) == "scoped_identifier") {
        segments_of(ts_node_child_by_field_name(path, "path", 4), source, out);
        path = ts_node_child_by_field_name(path, "name", 4);
    }
    if (!ts_node_is_null(path)) {
        out.push_back(parse::node_text(path, source));
    }
}

/// `#[path(..)]`, as the tree has it.
Attribute standalone(TSNode attribute_item, Text source) {
    Attribute out;
    const auto attribute = ts_node_named_child(attribute_item, 0);
    if (type_of(attribute) == "attribute") {
        segments_of(ts_node_named_child(attribute, 0), source, out.path);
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
    for (std::uint32_t i = 0; i < ts_node_child_count(list); ++i) {
        const auto child = ts_node_child(list, i);
        const auto type = type_of(child);
        if (type == ",") {
            ++segment;
            path_ends = false;
            continue;
        }
        if (segment == 0 || path_ends || i == 0 || i + 1 == ts_node_child_count(list)) {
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

/// What an attribute does to its item, however it is written: on its own, or
/// applied by a `cfg_attr` at any depth. The one reading of both.
bool removes(const Attribute& attribute, Text source, int depth) {
    constexpr int max_depth = 16; // nobody nests cfg_attr this deep
    const auto name = attribute.path.empty() ? Text{} : attribute.path.back();
    if (name == "cfg" || name == "test" || name == "bench") {
        return true;
    }
    if (name != "cfg_attr" || ts_node_is_null(attribute.arguments)) {
        return false;
    }
    if (depth == max_depth) {
        return true; // unread: not proven built
    }
    return std::ranges::any_of(applied(attribute.arguments, source),
                               [&](const Attribute& a) { return removes(a, source, depth + 1); });
}

bool removes(TSNode attribute_item, Text source) {
    return removes(standalone(attribute_item, source), source, 0);
}

bool comment(Text type) {
    return type == "line_comment" || type == "block_comment";
}

/// The standard macros, which expand to an expression or a statement and write no
/// item. Any other may write one: `thread_local!` and `include!` do.
bool writes_no_item(Text name) {
    static constexpr std::array names{Text{"assert"},
                                      Text{"assert_eq"},
                                      Text{"assert_ne"},
                                      Text{"debug"},
                                      Text{"debug_assert"},
                                      Text{"debug_assert_eq"},
                                      Text{"debug_assert_ne"},
                                      Text{"dbg"},
                                      Text{"eprint"},
                                      Text{"eprintln"},
                                      Text{"error"},
                                      Text{"format"},
                                      Text{"info"},
                                      Text{"panic"},
                                      Text{"print"},
                                      Text{"println"},
                                      Text{"todo"},
                                      Text{"trace"},
                                      Text{"unimplemented"},
                                      Text{"unreachable"},
                                      Text{"vec"},
                                      Text{"warn"},
                                      Text{"write"},
                                      Text{"writeln"}};
    return std::ranges::find(names, name) != names.end();
}

} // namespace

bool rust_conditional(TSNode item, std::string_view source) {
    for (auto before = ts_node_prev_named_sibling(item); !ts_node_is_null(before);
         before = ts_node_prev_named_sibling(before)) {
        const auto type = type_of(before);
        if (type == "attribute_item") {
            if (removes(before, source)) {
                return true;
            }
        } else if (!comment(type)) {
            break;
        }
    }
    // `mod a { #![cfg(windows)] ... }`: an inner attribute at the head of its body.
    const auto body = ts_node_child_by_field_name(item, "body", 4);
    for (std::uint32_t i = 0; !ts_node_is_null(body) && i < ts_node_named_child_count(body); ++i) {
        const auto child = ts_node_named_child(body, i);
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

void rust_macro_blocks_into(FileFacts& facts, TSNode root, std::string_view source) {
    parse::TreeCursor cursor(root);
    for (bool more = true; more;) {
        const auto node = cursor.node();
        if (type_of(node) == "macro_invocation") {
            auto around = parse::parent_of(node);
            around = type_of(around) == "expression_statement" ? parse::parent_of(around) : around;
            std::vector<Text> name;
            segments_of(ts_node_child_by_field_name(node, "macro", 5), source, name);
            if (type_of(around) == "block" && !name.empty() && !writes_no_item(name.back())) {
                facts.macro_blocks.push_back(
                    {ts_node_start_byte(around), ts_node_end_byte(around)});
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
    std::ranges::sort(facts.macro_blocks, {}, [](Span s) { return std::pair{s.begin, s.end}; });
    const auto again = std::ranges::unique(facts.macro_blocks);
    facts.macro_blocks.erase(again.begin(), again.end());
}

} // namespace ulsp::analysis::extract::detail
