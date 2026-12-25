// `const { load, base: { url }, ...rest } = deps`, `({ load }: Deps) => ...`, `[first] = all`
// (ECMAScript): each name is a member or an element of the value that is taken apart. The facts
// have a reference at each key, whose receiver is that value.
#include "generator.hpp"

namespace ulsp::analysis::types::detail {

void Generator::take_apart(TSNode pattern, TermId type, int depth) {
    if (ts_node_is_null(pattern)) {
        return;
    }
    const std::string_view kind = ts_node_type(pattern);
    const auto* r = rule(pattern);
    if (too_deep(depth) || cancelled()) {
        incomplete_ = true;
        declare_unknown(pattern);
    } else if (r != nullptr && r->role == Role::identifier) {
        declare_part(pattern, type);
    } else if (kind == "object_pattern") {
        for (const auto part : named(pattern)) {
            take_member(part, type, depth + 1);
        }
    } else if (kind == "array_pattern") {
        for (const auto part : named(pattern)) {
            if (std::string_view(ts_node_type(part)) == "rest_pattern") {
                declare_unknown(part);
            } else {
                take_apart(part, element_of(type, part), depth + 1);
            }
        }
    } else if (kind == "assignment_pattern") { // `[first = none]`, `{ base: put = none }`
        (void)expr(field(pattern, "right"), depth + 1);
        take_apart(field(pattern, "left"), narrowed(type, Narrow::present, pattern, "default"),
                   depth + 1);
    } else {
        declare_unknown(pattern);
    }
}

void Generator::take_member(TSNode part, TermId type, int depth) {
    const std::string_view kind = ts_node_type(part);
    if (kind == "shorthand_property_identifier_pattern") { // `{ load }`
        declare_part(part, read_member(type, part, part));
    } else if (kind == "object_assignment_pattern") { // `{ load = none }`
        (void)expr(field(part, "right"), depth + 1);
        const auto name = field(part, "left");
        if (std::string_view(ts_node_type(name)) != "shorthand_property_identifier_pattern") {
            declare_unknown(name);
            return;
        }
        declare_part(name,
                     narrowed(read_member(type, name, part), Narrow::present, part, "default"));
    } else if (kind == "pair_pattern") { // `{ load: put }`
        const auto key = field(part, "key");
        const bool plain = std::string_view(ts_node_type(key)) == "property_identifier";
        take_apart(field(part, "value"), plain ? read_member(type, key, part) : store_.unknown(),
                   depth + 1);
    } else {
        declare_unknown(part);
    }
}

void Generator::declare_part(TSNode name, TermId type) {
    declare(text(name), {.type = type,
                         .annotated = !holds_anything(), // `let { a } = x; a = other;`
                         .scheme = std::nullopt,
                         .arity = kNoId});
    if (rule(name) != nullptr) { // a shorthand is the key's site
        site(name, SiteKind::name, type);
    }
}

} // namespace ulsp::analysis::types::detail
