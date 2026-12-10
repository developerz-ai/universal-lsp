#ifndef ULSP_ANALYSIS_SRC_EXTRACT_JAVA_PARAMETERS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_JAVA_PARAMETERS_HPP

#include "analysis/parse/query_runner.hpp"

#include <string>
#include <string_view>

namespace ulsp::analysis::extract::detail {
namespace java {

inline void append_dimensions(std::string& out, TSNode node) {
    if (ts_node_is_null(node)) {
        return;
    }
    for (std::uint32_t i = 0; i < ts_node_child_count(node); ++i) {
        if (std::string_view(ts_node_type(ts_node_child(node, i))) == "[") {
            out += "[]";
        }
    }
}

inline bool append_type(std::string& out, TSNode node, std::string_view source) {
    if (ts_node_is_null(node)) {
        return false;
    }
    const std::string_view kind = ts_node_type(node);
    if (kind == "array_type") {
        if (!append_type(out, ts_node_child_by_field_name(node, "element", 7), source)) {
            return false;
        }
        append_dimensions(out, ts_node_child_by_field_name(node, "dimensions", 10));
        return true;
    }
    if (kind == "generic_type") {
        return append_type(out, ts_node_named_child(node, 0), source);
    }
    if (kind == "scoped_type_identifier") {
        bool first = true;
        for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
            const auto part = ts_node_named_child(node, i);
            const std::string_view part_kind = ts_node_type(part);
            if (ts_node_is_extra(part) || part_kind.ends_with("annotation")) {
                continue;
            }
            if (!first) {
                out += '.';
            }
            if (!append_type(out, part, source)) {
                return false;
            }
            first = false;
        }
        return !first;
    }
    if (kind == "type_identifier" || kind == "integral_type" || kind == "floating_point_type" ||
        kind == "boolean_type") {
        out += parse::node_text(node, source);
        return true;
    }
    return false;
}

} // namespace java

/// Erased parameter spellings. Generic methods can bind type variables with
/// different bounds, so leave their signatures unproven.
inline std::string java_static_parameters(TSNode method, std::string_view source) {
    const auto parameters = ts_node_child_by_field_name(method, "parameters", 10);
    if (ts_node_is_null(parameters) || ts_node_has_error(parameters) ||
        !ts_node_is_null(ts_node_child_by_field_name(method, "type_parameters", 15))) {
        return {};
    }
    std::string out("(");
    for (std::uint32_t i = 0; i < ts_node_named_child_count(parameters); ++i) {
        const auto parameter = ts_node_named_child(parameters, i);
        const std::string_view kind = ts_node_type(parameter);
        if (ts_node_is_extra(parameter) || kind == "receiver_parameter") {
            continue;
        }
        if (out.size() > 1) {
            out += ',';
        }
        if (kind == "formal_parameter") {
            if (!java::append_type(out, ts_node_child_by_field_name(parameter, "type", 4),
                                   source)) {
                return {};
            }
            java::append_dimensions(out, ts_node_child_by_field_name(parameter, "dimensions", 10));
        } else if (kind == "spread_parameter") {
            TSNode type{};
            for (std::uint32_t child = 0; child < ts_node_named_child_count(parameter); ++child) {
                const auto part = ts_node_named_child(parameter, child);
                const std::string_view part_kind = ts_node_type(part);
                if (!ts_node_is_extra(part) && part_kind != "modifiers" &&
                    !part_kind.ends_with("annotation")) {
                    type = part;
                    break;
                }
            }
            if (!java::append_type(out, type, source)) {
                return {};
            }
            out += "[]";
        } else {
            return {};
        }
    }
    out += ')';
    return out;
}

} // namespace ulsp::analysis::extract::detail
#endif // ULSP_ANALYSIS_SRC_EXTRACT_JAVA_PARAMETERS_HPP
