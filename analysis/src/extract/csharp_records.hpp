// C# records: which positional parameters declare a property.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CSHARP_RECORDS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CSHARP_RECORDS_HPP

#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/ts_handles.hpp"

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

inline bool named(TSNode node, std::string_view name, std::string_view source) {
    const auto found = ts_node_child_by_field_name(node, "name", 4);
    return !ts_node_is_null(found) && parse::node_text(found, source) == name;
}

/// The body of `type` declares a property or field `name`.
inline bool declares(TSNode type, std::string_view name, std::string_view source) {
    const auto is = [&](TSNode node) { return named(node, name, source); };
    return any_child(type, "declaration_list", [&](TSNode body) {
        return any_child(body, "property_declaration", is) ||
               any_child(body, "field_declaration", [&](TSNode field) {
                   return any_child(field, "variable_declaration", [&](TSNode v) {
                       return any_child(v, "variable_declarator", is);
                   });
               });
    });
}

/// `no`: this file has the whole record `base` beside `record` or around it,
/// and no `name` in it, so the base does not have that property. `yes`: the
/// property is there. `unknown`: the base is here but incomplete, or not here
/// at all (it may live in another file). A record with a base of its own, or in
/// parts, proves nothing either.
enum class BaseProperty : std::uint8_t { no, yes, unknown };

inline BaseProperty base_property(TSNode record, std::string_view base, std::string_view name,
                                  std::string_view source) {
    bool found = false;
    for (auto scope = parse::parent_of(record); !ts_node_is_null(scope);
         scope = parse::parent_of(scope)) {
        parse::TreeCursor cursor(scope);
        for (bool more = ts_tree_cursor_goto_first_child(cursor.get()); more;
             more = ts_tree_cursor_goto_next_sibling(cursor.get())) {
            const auto node = cursor.node();
            if (std::string_view(ts_node_type(node)) != "record_declaration" ||
                !named(node, base, source)) {
                continue;
            }
            const auto any = [](TSNode) { return true; };
            if (found || any_child(node, "base_list", any) ||
                any_child(node, "modifier",
                          [&](TSNode m) { return parse::node_text(m, source) == "partial"; }) ||
                any_child(node, "parameter_list", [&](TSNode list) {
                    return any_child(list, "parameter",
                                     [&](TSNode p) { return named(p, name, source); });
                })) {
                return BaseProperty::unknown;
            }
            if (declares(node, name, source)) {
                return BaseProperty::yes;
            }
            found = true;
        }
    }
    return found ? BaseProperty::no : BaseProperty::unknown;
}

} // namespace csharp

/// `parameter`, called `name`, is a record's and its property is another's:
/// the body declares one, or `record Item(int Id) : Entity(Id)` hands it to
/// the base, whose `Id` the record then has unless the base is seen without it.
inline bool record_property_elsewhere(TSNode parameter, TSNode name, std::string_view source) {
    if (std::string_view(ts_node_type(parameter)) != "parameter") {
        return false;
    }
    const auto record = parse::parent_of(parse::parent_of(parameter));
    if (ts_node_is_null(record) || std::string_view(ts_node_type(record)) != "record_declaration") {
        return false;
    }
    const auto text = parse::node_text(name, source);
    const auto handed = [&](TSNode argument) {
        const auto value = ts_node_named_child(argument, ts_node_named_child_count(argument) - 1);
        return !ts_node_is_null(value) && std::string_view(ts_node_type(value)) == "identifier" &&
               parse::node_text(value, source) == text;
    };
    using csharp::any_child;
    if (csharp::declares(record, text, source)) {
        return true;
    }
    auto verdict = csharp::BaseProperty::unknown;
    bool handed_to_base = false;
    any_child(record, "base_list", [&](TSNode bases) {
        return any_child(bases, "primary_constructor_base_type", [&](TSNode base) {
            const auto type = ts_node_child_by_field_name(base, "type", 4);
            if (!any_child(base, "argument_list", [&](TSNode arguments) {
                    return any_child(arguments, "argument", handed);
                })) {
                return false;
            }
            handed_to_base = true;
            // An unseen base may be another file's record with this property:
            // keep the parameter so its definition is not lost.
            if (ts_node_is_null(type)) {
                verdict = csharp::BaseProperty::unknown;
            } else {
                verdict =
                    csharp::base_property(record, parse::node_text(type, source), text, source);
            }
            return verdict != csharp::BaseProperty::no;
        });
    });
    return handed_to_base && verdict != csharp::BaseProperty::no;
}

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CSHARP_RECORDS_HPP
