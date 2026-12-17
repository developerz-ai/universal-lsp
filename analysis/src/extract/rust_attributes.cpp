#include "rust_attributes.hpp"

#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"

#include <cstdint>

namespace ulsp::analysis::extract::detail {
namespace {

using Text = std::string_view;

Text type_of(TSNode node) {
    return ts_node_is_null(node) ? Text{} : Text(ts_node_type(node));
}

/// The last segment of an attribute's path: `test` of `tokio::test`.
Text last_segment(TSNode path, Text source) {
    if (type_of(path) == "scoped_identifier") {
        path = ts_node_child_by_field_name(path, "name", 4);
    }
    return ts_node_is_null(path) ? Text{} : parse::node_text(path, source);
}

bool removes(Text name, TSNode arguments, Text source, int depth);

/// `cfg_attr(pred, a, b(..), ..)`: whether one of the attributes after the
/// predicate can remove the item.
bool applies_removal(TSNode list, Text source, int depth) {
    constexpr int max_depth = 16; // nobody nests cfg_attr this deep
    if (depth > max_depth) {
        return true; // unread: not proven built
    }
    int segment = 0;
    Text name;          // the attribute of this segment
    TSNode arguments{}; // and its list, if any
    const auto closes = [&] {
        const bool removed = segment > 0 && removes(name, arguments, source, depth);
        name = {};
        arguments = {};
        return removed;
    };
    for (std::uint32_t i = 0; i < ts_node_child_count(list); ++i) {
        const auto child = ts_node_child(list, i);
        const auto type = type_of(child);
        if (type == ",") {
            if (closes()) {
                return true;
            }
            ++segment;
        } else if (type == "identifier" && name.empty() && ts_node_is_null(arguments)) {
            name = parse::node_text(child, source);
        } else if (type == "token_tree" && !name.empty() && ts_node_is_null(arguments)) {
            arguments = child;
        }
    }
    return closes();
}

/// Attribute `name` with `arguments` (null when it has none) can remove its item.
bool removes(Text name, TSNode arguments, Text source, int depth) {
    if (name == "cfg" || name == "test" || name == "bench") {
        return true;
    }
    return name == "cfg_attr" && !ts_node_is_null(arguments) &&
           applies_removal(arguments, source, depth + 1);
}

bool removes(TSNode attribute_item, Text source) {
    const auto attribute = ts_node_named_child(attribute_item, 0);
    if (type_of(attribute) != "attribute") {
        return false;
    }
    const auto name = last_segment(ts_node_named_child(attribute, 0), source);
    return removes(name, ts_node_child_by_field_name(attribute, "arguments", 9), source, 0);
}

bool comment(Text type) {
    return type == "line_comment" || type == "block_comment";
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

} // namespace ulsp::analysis::extract::detail
