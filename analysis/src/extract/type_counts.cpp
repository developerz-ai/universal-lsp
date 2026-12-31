#include "type_counts.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "argument_counts.hpp"

#include <algorithm>
#include <cstddef>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

using parse::type_of;

/// `T` of the C# `@T`, which is the same name.
std::string_view name_of(TSNode identifier, std::string_view source) {
    const auto written = parse::node_text(identifier, source);
    return written.substr(written.starts_with('@') ? 1 : 0);
}

/// The names that stand in the C# type `written` for a type of their own: not `T` of `Shop.T`,
/// which is one of Shop's, of `T.Row`, `T::Row` or `T<int>`, for a type parameter has nothing in it
/// and is given none, nor that of the pair `(int T, string U)`.
void add_named(TSNode written, std::string_view source, std::vector<std::string_view>& out) {
    std::vector<TSNode> open{written};
    while (!open.empty()) {
        const auto node = open.back();
        open.pop_back();
        const auto kind = type_of(node);
        if (kind == "identifier") {
            out.push_back(name_of(node, source));
            continue;
        }
        const bool path =
            kind == "qualified_name" || kind == "alias_qualified_name" || kind == "generic_name";
        const auto name = kind == "tuple_element" ? parse::field(node, "name") : TSNode{};
        for (const TSNode part : parse::named_children(node)) {
            if (!(path && type_of(part) == "identifier") && !ts_node_eq(part, name)) {
                open.push_back(part);
            }
        }
    }
}

/// What the types of the C# parameters `list` name, sorted: a call that writes no types has them
/// from one of these. Not from what a parameter is called, or is when it is left out.
std::vector<std::string_view> named_in(TSNode list, std::string_view source) {
    std::vector<std::string_view> out;
    for (const TSNode each : parse::named_children(list)) {
        if (type_of(each) == "parameter") {
            add_named(parse::field(each, "type"), source, out);
        }
    }
    // `params T[] rest`, which the grammar has no node for.
    if (const auto rest = parse::field(list, "type"); !ts_node_is_null(rest)) {
        add_named(rest, source, out);
    }
    std::ranges::sort(out);
    return out;
}

std::uint8_t capped(std::size_t types) {
    return static_cast<std::uint8_t>(std::min<std::size_t>(types, type_shape::count));
}

} // namespace

std::uint8_t types_written(TSNode name) {
    const auto around = parse::parent_of(name);
    auto list = child_of_type(around, "type_argument_list"); // C#'s `Get<Row>`
    if (type_of(around) != "generic_name") {
        auto call = around;
        while (type_of(call) == "navigation_suffix" || type_of(call) == "navigation_expression") {
            call = parse::parent_of(call);
        }
        list = type_of(call) == "call_expression"
                   ? child_of_type(child_of_type(call, "call_suffix"), "type_arguments")
                   : TSNode{};
    }
    if (ts_node_is_null(list)) {
        return 0;
    }
    std::size_t types = 0;
    for (const TSNode type : parse::named_children(list)) {
        types += ts_node_is_extra(type) ? 0U : 1U;
    }
    return static_cast<std::uint8_t>(kTypesWritten | capped(types));
}

void add_types(Arity& arity, TSNode function, std::string_view language, std::string_view source) {
    std::uint8_t shape = type_of(function) == "secondary_constructor" ? type_shape::of_class : 0;
    const bool csharp = language == "csharp";
    if (const auto list =
            child_of_type(function, csharp ? "type_parameter_list" : "type_parameters");
        !ts_node_is_null(list)) {
        const auto parameters = csharp ? parse::field(function, "parameters") : TSNode{};
        const auto told = named_in(parameters, source);
        std::size_t types = 0;
        for (const TSNode type : parse::named_children(list)) {
            if (type_of(type) != "type_parameter") {
                continue;
            }
            ++types;
            if (!ts_node_is_null(parameters) &&
                !std::ranges::binary_search(told, name_of(parse::field(type, "name"), source))) {
                shape |= type_shape::written;
            }
        }
        shape |= capped(types);
    }
    if (shape != 0 || !arity.shape.empty()) { // absent for a file without one
        arity.shape.resize(arity.function.size() - 1);
        arity.shape.push_back(shape);
    }
}

} // namespace ulsp::analysis::extract::detail
