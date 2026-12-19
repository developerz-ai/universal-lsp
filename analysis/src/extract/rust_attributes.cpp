#include "rust_attributes.hpp"

#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "interner.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <tuple>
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
    for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
        if (const auto child = ts_node_named_child(node, i); !comment(type_of(child))) {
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
    for (std::uint32_t i = 0; i < ts_node_child_count(list); ++i) {
        const auto child = ts_node_child(list, i);
        const auto type = type_of(child);
        if (comment(type)) {
            continue; // `cfg_attr(unix, /* why */ cfg(..))`
        }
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

/// `#[cfg]`, or a `#[test]`/`#[bench]` only `cfg(test)` builds.
bool removes(TSNode attribute_item, Text source) {
    static constexpr std::array names{Text{"cfg"}, Text{"test"}, Text{"bench"}};
    return applies(standalone(attribute_item, source), source, names, 0);
}

/// The standard macros, which expand to an expression or a statement and write no
/// item. Any other may write one: `thread_local!` and `include!` do.
bool standard(Text name) {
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

RustPath rust_relocated(TSNode item, std::string_view source) {
    static constexpr std::array names{Text{"path"}};
    const auto name = parse::node_text(ts_node_child_by_field_name(item, "name", 4), source);
    // `#[path = "a.rs"]` on `mod a`, spelled plainly: the file of its name.
    const auto beside = [&](TSNode attribute_item) {
        const auto attribute = first_named(attribute_item);
        const auto value = ts_node_child_by_field_name(attribute, "value", 5);
        if (type_of(value) != "string_literal" || ts_node_named_child_count(value) != 1 ||
            type_of(ts_node_named_child(value, 0)) != "string_content") {
            return false;
        }
        auto path = parse::node_text(ts_node_named_child(value, 0), source);
        if (path.starts_with("./")) {
            path.remove_prefix(2);
        }
        return !name.empty() && path.starts_with(name) &&
               (path.substr(name.size()) == ".rs" || path.substr(name.size()) == "/mod.rs");
    };
    auto out = RustPath::none;
    for (auto before = ts_node_prev_named_sibling(item); !ts_node_is_null(before);
         before = ts_node_prev_named_sibling(before)) {
        const auto type = type_of(before);
        if (type == "attribute_item") {
            const auto attribute = standalone(before, source);
            if (attribute.path.size() == 1 && attribute.path.front() == "path" && beside(before)) {
                out = out == RustPath::none ? RustPath::beside : out;
            } else if (applies(attribute, source, names, 0)) {
                out = RustPath::elsewhere;
            }
        } else if (!comment(type)) {
            break;
        }
    }
    return out;
}

std::string rust_restriction(TSNode item, std::string_view source) {
    for (std::uint32_t i = 0; i < ts_node_named_child_count(item); ++i) {
        const auto visibility = ts_node_named_child(item, i);
        if (type_of(visibility) != "visibility_modifier") {
            continue;
        }
        // `pub(super)` has the word as a child; `pub(in a::b)` the path, named.
        std::vector<Text> path;
        for (std::uint32_t k = 0; k < ts_node_child_count(visibility) && path.empty(); ++k) {
            const auto child = ts_node_child(visibility, k);
            const auto type = type_of(child);
            if (type == "self" || type == "super" || type == "crate" || type == "identifier" ||
                type == "scoped_identifier") {
                segments_of(child, source, path);
            }
        }
        if (path.empty() || (path.size() == 1 && path.front() == "crate")) {
            return {}; // `pub`, `pub(crate)`, `pub(in crate)`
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

void rust_macro_blocks_into(FileFacts& facts, TSNode root, std::string_view source,
                            std::pmr::memory_resource* scratch) {
    Interner intern(facts.strings, scratch);
    std::vector<std::pair<Span, StrRef>> calls;
    parse::TreeCursor cursor(root);
    for (bool more = true; more;) {
        const auto node = cursor.node();
        if (type_of(node) == "macro_invocation") {
            // Where an item may stand: a statement (`m!(..);`, `m! { .. }`). A block's
            // value (`{ m!(..) }`) is an expression, and writes none.
            auto around = parse::parent_of(node);
            const auto list = ts_node_named_child(node, ts_node_named_child_count(node) - 1);
            const auto next = type_of(ts_node_next_sibling(node));
            const bool statement = next == ";" || next == "empty_statement" ||
                                   (type_of(list) == "token_tree" &&
                                    source.substr(ts_node_start_byte(list), 1) == "{");
            if (type_of(around) == "expression_statement") {
                around = parse::parent_of(around);
            } else if (!statement) {
                around = {};
            }
            std::vector<Text> name;
            segments_of(ts_node_child_by_field_name(node, "macro", 5), source, name);
            if (type_of(around) == "block" && !name.empty()) {
                // A path (`a::m!`) names no standard macro; a bare one may.
                const bool bare = name.size() == 1 && standard(name.back());
                calls.push_back({{ts_node_start_byte(around), ts_node_end_byte(around)},
                                 bare ? intern(name.back()) : StrRef{}});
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
