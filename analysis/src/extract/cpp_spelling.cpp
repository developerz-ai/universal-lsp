#include "cpp_spelling.hpp"

#include "analysis/parse/children.hpp"
#include "cpp_declarators.hpp"

#include <string>

namespace ulsp::analysis::extract::detail {
namespace {

constexpr int max_depth = 64; // `A<A<A<...`: from there on as it is written

/// The name a declarator declares, or the place of one left out.
bool names_itself(TSNode inner) {
    return ts_node_is_null(inner) || type_of(inner) == "identifier";
}

} // namespace

TSNode inner_declarator(TSNode node) {
    const auto inner = field_of(node, Field::declarator);
    const bool unnamed = ts_node_is_null(inner) && (type_of(node) == "reference_declarator" ||
                                                    type_of(node) == "parenthesized_declarator");
    return unnamed ? ts_node_named_child(node, 0) : inner;
}

void Spelling::type(TSNode node, Part part, int depth) {
    const auto kind = type_of(node);
    if (kind == "attribute_declaration" || kind == "attribute_specifier") {
        return;
    }
    if (kind == "qualified_identifier" && depth < max_depth) {
        path(node, part, depth);
        return;
    }
    const auto count = depth == max_depth ? 0 : ts_node_child_count(node);
    if (count == 0) {
        if (part == Part::other || kind != "identifier") {
            out_ += parse::node_text(node, source_);
            out_ += ' ';
        }
        return;
    }
    const bool parameter = kind.ends_with("parameter_declaration");
    const auto inner = parameter ? type_of(field_of(node, Field::declarator)) : std::string_view{};
    const bool by_value = parameter && (inner.empty() || inner == "identifier");
    // `int* const at`: the pointer is the value.
    const bool pointer = part == Part::parameter && kind.ends_with("pointer_declarator") &&
                         names_itself(field_of(node, Field::declarator));
    for (const TSNode child : parse::children(node)) {
        if (parameter && !by_value && type_of(child) == "type_qualifier") {
            type(child, Part::other, depth + 1);
        }
    }
    auto children = parse::children(node);
    for (auto it = children.begin(); it != children.end(); ++it) {
        const TSNode child = *it;
        const char* const name = it.field();
        const std::string_view field = name == nullptr ? std::string_view{} : name;
        if (ts_node_is_extra(child) || field == "default_value" ||
            (parameter && type_of(child) == "=") ||
            ((parameter || pointer) && type_of(child) == "type_qualifier")) {
            continue;
        }
        const bool declares = field == "declarator" || (part != Part::other && field.empty());
        type(child,
             !declares                              ? Part::other
             : parameter || part == Part::parameter ? Part::parameter
                                                    : Part::declarator,
             depth + 1);
    }
}

std::string Spelling::in_full(std::string_view first) const {
    const auto alias = aliases_.find(first);
    std::string out(alias == aliases_.end() ? first : std::string_view(alias->second));
    out += "::";
    if (out.starts_with("::")) {
        out.erase(0, 2);
    }
    if (out.starts_with("std::")) {
        out.erase(0, 5);
    }
    return out;
}

void Spelling::path(TSNode node, Part part, int depth) {
    bool first = true;
    for (; type_of(node) == "qualified_identifier" && depth < max_depth; ++depth) {
        const auto scope = field_of(node, Field::scope);
        if (!bare_ && !ts_node_is_null(scope)) { // null: `::shop::Row`
            if (type_of(scope) == "namespace_identifier") {
                const auto name = parse::node_text(scope, source_);
                out_ += first ? in_full(name) : std::string(name) + "::";
            } else {
                type(scope, Part::other, depth + 1);
                out_ += "::";
            }
        }
        first = false;
        node = field_of(node, Field::name);
    }
    type(node, part, depth);
}

void Spelling::head(TSNode list, int depth) {
    constexpr int max_heads = 16; // `template <template <template <...`
    if (depth == max_heads) {
        out_ += parse::node_text(list, source_);
        return;
    }
    out_ += '<';
    for (const TSNode parameter : parse::named_children(list)) {
        const auto kind = type_of(parameter);
        if (ts_node_is_extra(parameter)) {
            continue;
        }
        if (kind == "template_template_parameter_declaration") {
            head(field_of(parameter, Field::parameters), depth + 1);
            out_ += "class";
        } else if (kind.ends_with("type_parameter_declaration")) {
            out_ += kind.starts_with("variadic") ? "class..." : "class";
        } else {
            type(parameter);
        }
        out_ += ',';
    }
    out_ += '>';
}

void Spelling::result(TSNode node) {
    auto children = parse::children(node);
    for (auto it = children.begin(); it != children.end(); ++it) {
        const char* const field = it.field();
        const TSNode child = *it;
        if (type_of(child) == "type_qualifier" ||
            (field != nullptr && std::string_view(field) == "type")) {
            type(child);
        }
    }
    TSNode function{};
    for (auto at = field_of(node, Field::declarator); !ts_node_is_null(at);
         at = inner_declarator(at)) {
        function = type_of(at) == "function_declarator" ? at : function;
    }
    for (auto at = field_of(node, Field::declarator); !ts_node_is_null(at);
         at = inner_declarator(at)) {
        if (type_of(at) == "operator_cast" || type_of(at) == "qualified_identifier") {
            return; // what a conversion returns is in its name
        }
        const bool own = ts_node_eq(at, function);
        const auto inner = inner_declarator(at);
        for (const TSNode child : parse::children(at)) {
            if (own ? type_of(child) == "trailing_return_type" : !ts_node_eq(child, inner)) {
                type(child);
            }
        }
        if (own) {
            return;
        }
    }
}

} // namespace ulsp::analysis::extract::detail
