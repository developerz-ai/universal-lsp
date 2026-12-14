// C# records: which positional parameters declare a property.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CSHARP_RECORDS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CSHARP_RECORDS_HPP

#include "analysis/parse/query_runner.hpp"

#include <cstdint>
#include <string_view>

namespace ulsp::analysis::extract::detail {
namespace csharp {

/// Some named child of `node` for which `fn` holds; of type `type`, when given.
template <class Fn>
bool any_child(TSNode node, std::string_view type, Fn&& fn) {
    for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
        const auto child = ts_node_named_child(node, i);
        if (ts_node_type(child) == type && fn(child)) {
            return true;
        }
    }
    return false;
}

} // namespace csharp

/// `parameter`, called `name`, is a record's and its property is another's:
/// the body declares one, or `record Item(int Id) : Entity(Id)` hands it to
/// the base, whose `Id` the record then has.
inline bool record_property_elsewhere(TSNode parameter, TSNode name, std::string_view source) {
    if (std::string_view(ts_node_type(parameter)) != "parameter") {
        return false;
    }
    const auto record = ts_node_parent(ts_node_parent(parameter));
    if (ts_node_is_null(record) || std::string_view(ts_node_type(record)) != "record_declaration") {
        return false;
    }
    const auto text = parse::node_text(name, source);
    const auto named = [&](TSNode node) {
        const auto found = ts_node_child_by_field_name(node, "name", 4);
        return !ts_node_is_null(found) && parse::node_text(found, source) == text;
    };
    const auto handed = [&](TSNode argument) {
        const auto value = ts_node_named_child(argument, ts_node_named_child_count(argument) - 1);
        return !ts_node_is_null(value) && std::string_view(ts_node_type(value)) == "identifier" &&
               parse::node_text(value, source) == text;
    };
    using csharp::any_child;
    return any_child(record, "declaration_list",
                     [&](TSNode body) {
                         return any_child(body, "property_declaration", named) ||
                                any_child(body, "field_declaration", [&](TSNode field) {
                                    return any_child(field, "variable_declaration", [&](TSNode v) {
                                        return any_child(v, "variable_declarator", named);
                                    });
                                });
                     }) ||
           any_child(record, "base_list", [&](TSNode bases) {
               return any_child(bases, "primary_constructor_base_type", [&](TSNode base) {
                   return any_child(base, "argument_list", [&](TSNode arguments) {
                       return any_child(arguments, "argument", handed);
                   });
               });
           });
}

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CSHARP_RECORDS_HPP
