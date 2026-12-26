// `const { load, base: { url }, ...rest } = deps`, `({ load }: Deps) => ...`, `[first] = all`
// (ECMAScript): each name is a member or an element of the value that is taken apart. The facts
// have a reference at each key, whose receiver is that value.
#include "generator.hpp"

namespace ulsp::analysis::types::detail {

void Generator::take_apart(TSNode pattern, TermId type, int depth) {
    const std::string_view kind = ts_node_type(pattern);
    if (kind == "object_pattern") {
        for (const auto part : named(pattern)) {
            take_member(part, type, depth + 1);
        }
    } else if (kind == "array_pattern") {
        for (const auto part : named(pattern)) {
            if (std::string_view(ts_node_type(part)) == "rest_pattern") {
                declare_unknown(part);
            } else {
                bind_pattern(part, element_of(type, part, kIndexStep), depth + 1);
            }
        }
    } else if (kind == "assignment_pattern") { // `[first = none]`, `{ base: put = none }`
        const auto value = expr(field(pattern, "right"), depth + 1);
        bind_pattern(field(pattern, "left"),
                     narrowed(type, Narrow::or_default, pattern, "default", value), depth + 1);
    } else {
        declare_unknown(pattern);
    }
}

void Generator::take_member(TSNode part, TermId type, int depth) {
    const std::string_view kind = ts_node_type(part);
    if (kind == "shorthand_property_identifier_pattern") { // `{ load }`
        declare_typed(part, read_member(type, part, part));
    } else if (kind == "object_assignment_pattern") { // `{ load = none }`
        const auto value = expr(field(part, "right"), depth + 1);
        const auto name = field(part, "left");
        if (std::string_view(ts_node_type(name)) != "shorthand_property_identifier_pattern") {
            declare_unknown(name);
            return;
        }
        declare_typed(name, narrowed(read_member(type, name, part), Narrow::or_default, part,
                                     "default", value));
    } else if (kind == "pair_pattern") { // `{ load: put }`
        const auto key = field(part, "key");
        const bool plain = std::string_view(ts_node_type(key)) == "property_identifier";
        bind_pattern(field(part, "value"), plain ? read_member(type, key, part) : store_.unknown(),
                     depth + 1);
    } else {
        declare_unknown(part);
    }
}

} // namespace ulsp::analysis::types::detail
