#ifndef ULSP_ANALYSIS_CPP_TEMPLATE_NAMES_HPP
#define ULSP_ANALYSIS_CPP_TEMPLATE_NAMES_HPP

#include "collector_nodes.hpp"
#include "cpp_declarators.hpp"

namespace ulsp::analysis::extract::detail {

inline bool simple_template_head(TSNode node, TSNode parameters) {
    if (ts_node_is_null(parameters) || ts_node_has_error(node))
        return false;
    for (std::uint32_t i = 0; i < ts_node_named_child_count(parameters); ++i) {
        const auto parameter = ts_node_named_child(parameters, i);
        if (!ts_node_is_extra(parameter) && type_of(parameter) != "type_parameter_declaration")
            return false;
    }
    const auto constrained = [&](const auto& self, TSNode n) -> bool {
        if (type_of(n) == "requires_clause")
            return true;
        if (type_of(n) == "compound_statement")
            return false;
        for (std::uint32_t i = 0; i < ts_node_named_child_count(n); ++i)
            if (self(self, ts_node_named_child(n, i)))
                return true;
        return false;
    };
    return !constrained(constrained, node);
}

inline TSNode template_function_name(TSNode child) {
    auto d = field_of(child, "declarator");
    while (!ts_node_is_null(d) && type_of(d) != "function_declarator") {
        auto next = field_of(d, "declarator");
        if (ts_node_is_null(next) && ts_node_named_child_count(d) == 1)
            next = ts_node_named_child(d, 0);
        d = next;
    }
    if (ts_node_is_null(d))
        return {};
    auto name = field_of(d, "declarator");
    while (type_of(name) == "qualified_identifier")
        name = field_of(name, "name");
    return name;
}

inline TSNode template_declared_name(TSNode child) {
    const auto kind = type_of(child);
    if (kind == "declaration" || kind == "function_definition")
        return template_function_name(child);
    if (kind == "class_specifier" || kind == "struct_specifier" || kind == "union_specifier")
        return field_of(child, "name");
    return {};
}

inline TSNode template_parameter_name(TSNode n) {
    const auto node_kind = type_of(n);
    if (node_kind == "template_parameter_list") {
        return {};
    }
    if (node_kind == "type_identifier" || node_kind == "identifier") {
        return n;
    }
    if (auto declarator = field_of(n, "declarator"); !ts_node_is_null(declarator)) {
        return template_parameter_name(declarator);
    }
    for (std::uint32_t j = 0; j < ts_node_named_child_count(n); ++j) {
        const auto child = ts_node_named_child(n, j);
        if (ts_node_eq(child, field_of(n, "default_type")) ||
            ts_node_eq(child, field_of(n, "type")) ||
            ts_node_eq(child, field_of(n, "default_value"))) {
            continue;
        }
        if (auto found = template_parameter_name(child); !ts_node_is_null(found)) {
            return found;
        }
    }
    return {};
}

inline TSNode template_parameter_default(TSNode parameter) {
    const auto kind = type_of(parameter);
    if (kind != "optional_type_parameter_declaration" &&
        kind != "template_template_parameter_declaration") {
        return {};
    }
    auto value = field_of(parameter, "default_type");
    if (ts_node_is_null(value) && kind == "template_template_parameter_declaration") {
        for (std::uint32_t j = 0; j < ts_node_named_child_count(parameter); ++j) {
            value = field_of(ts_node_named_child(parameter, j), "default_type");
            if (!ts_node_is_null(value)) {
                break;
            }
        }
    }
    return value;
}

} // namespace ulsp::analysis::extract::detail

#endif
