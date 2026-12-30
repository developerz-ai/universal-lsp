#include "type_counts.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "argument_counts.hpp"

#include <algorithm>
#include <cstddef>

namespace ulsp::analysis::extract::detail {
namespace {

using parse::type_of;

constexpr bool in_word(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

/// `name` stands in `text`, and in no longer name.
bool names(std::string_view text, std::string_view name) {
    for (auto at = text.find(name); at != std::string_view::npos; at = text.find(name, at + 1)) {
        const auto end = at + name.size();
        if ((at == 0 || !in_word(text[at - 1])) && (end == text.size() || !in_word(text[end]))) {
            return true;
        }
    }
    return false;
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
        const auto parameters = parse::field(function, "parameters");
        std::size_t types = 0;
        for (const TSNode type : parse::named_children(list)) {
            if (type_of(type) != "type_parameter") {
                continue;
            }
            ++types;
            if (csharp && !ts_node_is_null(parameters) &&
                !names(parse::node_text(parameters, source),
                       parse::node_text(parse::field(type, "name"), source))) {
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
