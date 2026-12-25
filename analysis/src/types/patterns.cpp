// What a library type hands on (TypeRules::wrappers): `Option<Row>` a `Row` to `?`, to the `r`
// of `Some(r)`, to the function given to its `map`. Here it is only said by what syntax a value
// is taken: a step of a path, which the resolver follows once it knows that the `Option` is no
// type of the workspace.
#include "generator.hpp"

#include <algorithm>
#include <cctype>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::types::detail {
namespace {

/// `Some` of `Option::Some`.
std::string last_name(std::string_view path) {
    return std::string(path.substr(path.find_last_of(":.") + 1)); // npos + 1 is 0
}

} // namespace

TermId Generator::unwrap(TermId value, std::string_view step, TSNode at) {
    const auto out = store_.fresh_var(solver_.level());
    solver_.add({.kind = ConstraintKind::unwrap,
                 .a = value,
                 .b = out,
                 .member = store_.intern(extract::kSyntaxStep + std::string(step)),
                 .first = 0,
                 .count = 0,
                 .why = why(at, "unwrap")});
    return out;
}

TermId Generator::awaited(TermId value, TSNode at, std::string_view rule) {
    const auto out = store_.fresh_var(solver_.level());
    solver_.add({.kind = ConstraintKind::await_,
                 .a = value,
                 .b = out,
                 .member = store_.intern(kAwaitStep),
                 .first = 0,
                 .count = 0,
                 .why = why(at, rule)});
    return out;
}

void Generator::declare_typed(TSNode name, TermId type) {
    declare(text(name), {.type = type,
                         .annotated = !holds_anything(), // `for (let x of xs) { x = other; }`
                         .scheme = std::nullopt,
                         .arity = kNoId});
    site(name, SiteKind::name, type);
}

void Generator::bind_pattern(TSNode pattern, TermId type, int depth) {
    if (ts_node_is_null(pattern)) {
        return;
    }
    if (too_deep(depth) || cancelled()) {
        incomplete_ = true;
        declare_unknown(pattern);
        return;
    }
    const auto* r = rule(pattern);
    if (r != nullptr && r->role == Role::identifier) {
        declare_typed(pattern, type);
        return;
    }
    if (script()) {
        take_apart(pattern, type, depth);
        return;
    }
    if (r != nullptr && r->role == Role::transparent) { // `ref r`, `&r`, `Some(r) if r.ok()`
        const auto inner = named(pattern);
        const auto held = !r->value.empty() ? field(pattern, r->value)
                          : inner.empty()   ? TSNode{}
                                            : inner.front();
        bind_pattern(held, type, depth + 1);
        for (const auto c : inner) {
            if (!ts_node_eq(c, held)) {
                visit(c, depth + 1);
            }
        }
        return;
    }
    if (r == nullptr || r->role != Role::pattern) {
        declare_unknown(pattern);
        return;
    }
    // `Some(r)`, `(i, r)`: `_` is no node of its own, so a part's place is counted in commas.
    const auto callee = field(pattern, r->callee);
    std::size_t place = 0;
    std::vector<std::pair<TSNode, std::size_t>> parts;
    bool rest = false; // `..` stands for any number of them
    for (const auto& [part, held] : all(pattern)) {
        place += text(part) == "," ? 1U : 0U;
        rest = rest || text(part) == "..";
        if (ts_node_is_named(part) && !ts_node_is_extra(part) && !ts_node_eq(part, callee)) {
            parts.emplace_back(part, place);
        }
    }
    const bool tuple = r->callee.empty();
    for (const auto& [part, at] : parts) {
        if (rest || (!tuple && place != 0)) {
            declare_unknown(part);
        } else {
            bind_pattern(
                part,
                unwrap(type, tuple ? "." + std::to_string(at) : last_name(text(callee)), part),
                depth + 1);
        }
    }
}

TermId Generator::passed_by(TermId object, std::string_view method, std::size_t place,
                            TSNode argument) {
    if (object == kNoId || !index_.passes(method, place)) {
        return kNoId;
    }
    // The function itself, not one inside another call: `xs.map(f(|x| x))`.
    const auto* r = rule(argument);
    constexpr int kAround = 3; // C#'s `argument` has no row
    for (int hops = 0; hops < kAround && (r == nullptr || r->role == Role::transparent); ++hops) {
        const auto inner = named(argument);
        argument = r != nullptr && !r->value.empty() ? field(argument, r->value)
                   : inner.size() == 1               ? inner.front()
                                                     : TSNode{};
        if (ts_node_is_null(argument)) {
            return kNoId;
        }
        r = rule(argument);
    }
    return r != nullptr && r->role == Role::function
               ? unwrap(object, passed_step(method, place), argument)
               : kNoId;
}

TermId Generator::path_receiver(TSNode n, const NodeRule& r) {
    auto head = n;
    for (const auto* at = &r; at != nullptr && at->role == Role::member; at = rule(head)) {
        head = field(head, at->object);
    }
    const auto path = text(n);
    const bool plain = std::ranges::all_of(path, [](unsigned char c) {
        return std::isalnum(c) != 0 || c == '_' || c == ':' || c >= 0x80;
    });
    return plain && !ts_node_is_null(head) && lookup(text(head)) == nullptr
               ? solver_.foreign_class(store_.intern(path))
               : kNoId;
}

} // namespace ulsp::analysis::types::detail
