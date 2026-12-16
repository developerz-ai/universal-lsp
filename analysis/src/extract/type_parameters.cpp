// Declared type parameters (`class Box<T>`, `func F[T any]`): inside their
// declaration the name is no type of the workspace, whatever has it there.
#include "analysis/parse/ts_handles.hpp"
#include "collector.hpp"
#include "collector_nodes.hpp"

#include <algorithm>
#include <array>

namespace ulsp::analysis::extract::detail {
namespace {

using Text = std::string_view;

bool is(TSNode node, Text type) {
    return Text(ts_node_type(node)) == type;
}

/// The names `parameter` declares: its `name` fields, or else the first
/// identifier right in it, after a Java annotation or a Python `*`.
template <class Add>
void names_of(TSNode parameter, const Add& add) {
    const auto identifier = [](TSNode n) {
        const Text type = ts_node_type(n);
        return type == "identifier" || type == "type_identifier";
    };
    const auto count = ts_node_named_child_count(parameter);
    bool named = false;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto* field = ts_node_field_name_for_named_child(parameter, i);
        // Go: `K, V any`. Swift calls the bound of `T: Shape` a name too.
        if (const auto child = ts_node_named_child(parameter, i);
            field != nullptr && Text(field) == "name" && identifier(child)) {
            add(child);
            named = true;
        }
    }
    for (std::uint32_t i = 0; i < count && !named; ++i) {
        if (const auto child = ts_node_named_child(parameter, i); identifier(child)) {
            add(child);
            named = true;
        }
    }
    if (!named && identifier(parameter)) {
        add(parameter);
    }
}

TSNode field(TSNode node, Text name) {
    return ts_node_child_by_field_name(node, name.data(), static_cast<std::uint32_t>(name.size()));
}

/// `T` of Go's `func (b *Box[T]) M()`: the receiver's type arguments declare it.
template <class Add>
void receiver_names(TSNode method, const Add& add) {
    auto type = ts_node_named_child(field(method, "receiver"), 0);
    type = ts_node_is_null(type) ? type : field(type, "type");
    while (!ts_node_is_null(type) && (is(type, "pointer_type") || is(type, "parenthesized_type"))) {
        type = ts_node_named_child(type, 0);
    }
    if (ts_node_is_null(type) || !is(type, "generic_type")) {
        return;
    }
    const auto arguments = field(type, "type_arguments");
    for (std::uint32_t i = 0; i < ts_node_named_child_count(arguments); ++i) {
        auto name = ts_node_named_child(arguments, i);
        name = is(name, "type_elem") ? ts_node_named_child(name, 0) : name;
        if (is(name, "type_identifier")) {
            add(name);
        }
    }
}

} // namespace

void Collector::find_type_parameters(TSNode root, std::string_view language) {
    if (language == "cpp") { // CppLookup reads its templates
        return;
    }
    const auto* grammar = ts_node_language(root);
    const auto symbol = [&](Text name) {
        return ts_language_symbol_for_name(grammar, name.data(),
                                           static_cast<std::uint32_t>(name.size()), true);
    };
    // Python's list is a `type_parameter` of `type`s.
    const auto items = language == "python" ? Text("type") : Text("type_parameter");
    const std::array lists{symbol(language == "python" ? "type_parameter" : "type_parameters"),
                           symbol("type_parameter_list")};
    if (lists[0] == 0 && lists[1] == 0) {
        return;
    }
    const auto go_method = language == "go" ? symbol("method_declaration") : TSSymbol{0};
    std::pmr::vector<TSNode> around(scratch_);
    const auto visit = [&](TSNode node) {
        const auto kind = ts_node_symbol(node);
        const auto declare = [&](TSNode scope) {
            return [this, scope](TSNode name) {
                type_parameters_[parse::node_text(name, source_)].push_back(span_of(scope));
            };
        };
        if (go_method != 0 && kind == go_method) {
            receiver_names(node, declare(node));
        }
        if (kind == 0 || std::ranges::find(lists, kind) == lists.end() || around.empty() ||
            is(around.back(), "generic_type")) { // Python's `list[T]` has one too
            return true;
        }
        for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
            if (const auto item = ts_node_named_child(node, i);
                Text(ts_node_type(item)).starts_with(items)) {
                names_of(item, declare(around.back()));
            }
        }
        return false;
    };
    parse::TreeCursor cursor(root);
    for (bool more = true; more;) {
        const auto node = ts_tree_cursor_current_node(cursor.get());
        if (visit(node) && ts_tree_cursor_goto_first_child(cursor.get())) {
            around.push_back(node);
            continue;
        }
        while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
            more = ts_tree_cursor_goto_parent(cursor.get());
            if (!more) {
                break;
            }
            around.pop_back();
        }
    }
}

bool Collector::type_parameter(std::string_view name, TSNode at) const {
    const auto scopes = type_parameters_.find(name);
    return scopes != type_parameters_.end() &&
           std::ranges::any_of(scopes->second,
                               [&](const Span& scope) { return contains(scope, at); });
}

} // namespace ulsp::analysis::extract::detail
