#include "type_parameters.hpp"

#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/ts_handles.hpp"

#include <algorithm>

namespace ulsp::analysis::extract::detail {
namespace {

// The names one `type_parameters` list declares. An entry names itself by its
// `name` fields (Go's `[K, T any]`) or by its first type identifier (Java's
// `<T extends Shape>`; the bound is nested, never a direct child).
template <typename Add>
void list_names(TSNode list, std::string_view source, const Add& add) {
    for (std::uint32_t i = 0; i < ts_node_named_child_count(list); ++i) {
        const auto entry = ts_node_named_child(list, i);
        if (!ts_node_is_null(ts_node_child_by_field_name(entry, "name", 4))) {
            for (std::uint32_t c = 0; c < ts_node_child_count(entry); ++c) {
                const char* field = ts_node_field_name_for_child(entry, c);
                if (field != nullptr && std::string_view(field) == "name") {
                    add(parse::node_text(ts_node_child(entry, c), source));
                }
            }
            continue;
        }
        for (std::uint32_t c = 0; c < ts_node_named_child_count(entry); ++c) {
            const auto part = ts_node_named_child(entry, c);
            const std::string_view kind = ts_node_type(part);
            if (kind == "type_identifier" || kind == "identifier") {
                add(parse::node_text(part, source));
                break;
            }
        }
    }
}

// Go's `func (b *Box[T]) Use(x T)`: the receiver's type arguments name the
// method's type parameters.
template <typename Add>
void receiver_names(TSNode receiver, std::string_view source, const Add& add) {
    std::vector<TSNode> todo{receiver};
    while (!todo.empty()) {
        const auto node = todo.back();
        todo.pop_back();
        const bool arguments = std::string_view(ts_node_type(node)) == "type_arguments";
        for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
            const auto child = ts_node_named_child(node, i);
            // `Box[T]`: the identifier, or the type element wrapping it.
            const auto named = std::string_view(ts_node_type(child)) == "type_elem" &&
                                       ts_node_named_child_count(child) == 1
                                   ? ts_node_named_child(child, 0)
                                   : child;
            if (arguments && std::string_view(ts_node_type(named)) == "type_identifier") {
                add(parse::node_text(named, source));
            } else {
                todo.push_back(child);
            }
        }
    }
}

} // namespace

TypeParameters::Scopes TypeParameters::collect(TSNode root) const {
    Scopes scopes;
    parse::TreeCursor cursor(root);
    for (bool more = true; more;) {
        const auto node = cursor.node();
        const std::pair range{ts_node_start_byte(node), ts_node_end_byte(node)};
        const auto add = [&](std::string_view name) { scopes[std::string(name)].push_back(range); };
        if (const auto list = ts_node_child_by_field_name(node, "type_parameters", 15);
            !ts_node_is_null(list)) {
            list_names(list, source_, add);
        }
        if (std::string_view(ts_node_type(node)) == "method_declaration") {
            if (const auto receiver = ts_node_child_by_field_name(node, "receiver", 8);
                !ts_node_is_null(receiver)) {
                receiver_names(receiver, source_, add);
            }
        }
        if (ts_tree_cursor_goto_first_child(cursor.get())) {
            continue;
        }
        while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                more = false;
                break;
            }
        }
    }
    return scopes;
}

bool TypeParameters::declares(TSNode type, std::string_view name) {
    auto at = by_tree_.find(type.tree);
    if (at == by_tree_.end()) {
        at = by_tree_.emplace(type.tree, collect(ts_tree_root_node(type.tree))).first;
    }
    const auto found = at->second.find(std::string(name));
    if (found == at->second.end()) {
        return false;
    }
    const auto begin = ts_node_start_byte(type);
    return std::ranges::any_of(found->second,
                               [&](const auto& r) { return r.first <= begin && begin < r.second; });
}

} // namespace ulsp::analysis::extract::detail
