#include "type_parameters.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "collector.hpp"
#include "collector_nodes.hpp"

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
    bool named = false;
    auto children = parse::named_children(parameter);
    for (auto child = children.begin(); child != children.end(); ++child) {
        const auto* field = child.field();
        // Go: `K, V any`. Swift calls the bound of `T: Shape` a name too.
        if (field != nullptr && Text(field) == "name" && identifier(*child)) {
            add(*child);
            named = true;
        }
    }
    if (!named) {
        for (const TSNode child : parse::named_children(parameter)) {
            if (identifier(child)) {
                add(child);
                named = true;
                break;
            }
        }
    }
    if (!named && identifier(parameter)) {
        add(parameter);
    }
}

using parse::field;

/// The first named child of `node` that is no comment: `(/* receiver */ b Box[T])`.
TSNode first_named(TSNode node) {
    for (const TSNode child : parse::named_children(node)) {
        if (!is(child, "comment")) {
            return child;
        }
    }
    return {};
}

/// `T` of Go's `func (b *Box[T]) M()`: the receiver's type arguments declare it.
template <class Add>
void receiver_names(TSNode method, const Add& add) {
    auto type = first_named(field(method, "receiver"));
    type = ts_node_is_null(type) ? type : field(type, "type");
    while (!ts_node_is_null(type) && (is(type, "pointer_type") || is(type, "parenthesized_type"))) {
        type = first_named(type);
    }
    if (ts_node_is_null(type) || !is(type, "generic_type")) {
        return;
    }
    const auto arguments = field(type, "type_arguments");
    for (const TSNode argument : parse::named_children(arguments)) {
        const auto name = is(argument, "type_elem") ? first_named(argument) : argument;
        if (is(name, "type_identifier")) {
            add(name);
        }
    }
}

} // namespace

TSNode type_parameter_scope(TSNode list) {
    const auto around = parse::parent_of(list);
    if (ts_node_is_null(around) || !is(around, "generic_type")) {
        return around;
    }
    // Python's `list[T]` is a list too, and declares nothing; the left of
    // `type Box[T] = ...` declares T over the alias.
    auto left = around;
    auto statement = parse::parent_of(left);
    if (!ts_node_is_null(statement) && is(statement, "type")) {
        left = statement;
        statement = parse::parent_of(statement);
    }
    return !ts_node_is_null(statement) && is(statement, "type_alias_statement") &&
                   ts_node_eq(field(statement, "left"), left)
               ? statement
               : TSNode{};
}

bool names_a_type(RefContext context, std::string_view language, bool value) {
    switch (context) {
    case RefContext::type:
        return true;
    case RefContext::inherit:
    case RefContext::instantiate:
        return !value;
    case RefContext::read:
        return language == "rust";
    case RefContext::call:
        return language == "go" || language == "swift" || language == "python" ||
               language == "dart";
    default:
        return false;
    }
}

std::pmr::vector<TypeParameter> declared_type_parameters(std::span<const TSNode> lists,
                                                         std::string_view language,
                                                         std::string_view source,
                                                         std::pmr::memory_resource* scratch) {
    std::pmr::vector<TypeParameter> out(scratch);
    const auto declare = [&](TSNode scope) {
        return [&out, source, scope](TSNode name) {
            out.push_back({parse::node_text(name, source), span_of(scope)});
        };
    };
    // Python's list is a `type_parameter` of `type`s.
    const auto items = language == "python" ? Text("type") : Text("type_parameter");
    for (const auto list : lists) {
        if (is(list, "method_declaration")) {
            receiver_names(list, declare(list));
            continue;
        }
        // A list in another's bound (`<T extends <U>(x: U) => U>`) declares its own
        // names over what it is in, as any list does.
        const auto around = type_parameter_scope(list);
        if (ts_node_is_null(around)) {
            continue;
        }
        for (const TSNode item : parse::named_children(list)) {
            if (Text(ts_node_type(item)).starts_with(items) || is(item, "const_parameter")) {
                names_of(item, declare(around));
            }
        }
    }
    return out;
}

void Collector::find_type_parameters(std::span<const TSNode> lists, std::string_view language) {
    for (const auto& p : declared_type_parameters(lists, language, source_, scratch_)) {
        type_parameters_.add(p.name, p.scope.begin, p.scope.end, 0);
    }
}

void Collector::drop_free_receivers() {
    for (auto& d : defs_) {
        if (!ts_node_is_null(d.receiver) &&
            type_parameter(parse::node_text(d.receiver, source_), d.receiver)) {
            d.receiver = {}; // `fun <T> T.same()`: called on any value
            d.qualifier = {};
        }
    }
}

bool Collector::type_parameter(std::string_view name, TSNode at) const {
    bool found = false;
    type_parameters_.around(name, ts_node_start_byte(at), [&](const auto&) {
        found = true;
        return false;
    });
    return found;
}

} // namespace ulsp::analysis::extract::detail
