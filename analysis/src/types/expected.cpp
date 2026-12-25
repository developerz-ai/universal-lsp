// What the code around an object literal says its type is: `{ tick() {} }` returned where a
// `Clock` is declared, kept in a variable of that type, or given to a parameter of it. Its keys
// are that type's members, its methods implement them (resolve/overrides.hpp) and take what
// they take; no word at them says so.
#include "analysis/extract/type_hints.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "generator.hpp"

#include <algorithm>
#include <array>

namespace ulsp::analysis::types {
namespace detail {
namespace {

/// Nodes a type is looked for through, `({ ... } as const) satisfies Clock`, and literals one
/// inside another whose types are not known yet.
constexpr int kMostAround = 16;

std::string_view type_of(TSNode n) {
    return ts_node_is_null(n) ? std::string_view{} : std::string_view(ts_node_type(n));
}

/// `run(0)`: what parameter 0 of `run` takes (extract::Taken).
std::string takes(std::string_view function, std::ptrdiff_t parameter) {
    return std::string(function) + '(' + std::to_string(parameter) + ')';
}

} // namespace

void Generator::written_as(TSNode n, const NodeRule& r, int depth) {
    const auto type = script() ? written_for(n, depth) : kNoId;
    if (type == kNoId) {
        return;
    }
    for (const auto c : named(n)) {
        const auto* cr = rule(c);
        const bool entry = type_of(c) == r.field;
        const auto name = entry                                         ? field(c, r.key)
                          : cr != nullptr && cr->role == Role::function ? field(c, cr->name)
                          : type_of(c) == r.shorthand                   ? c
                                                                        : TSNode{};
        const auto* vr = entry ? rule(field(c, r.value)) : cr;
        if (ts_node_is_null(name)) {
            continue;
        }
        if (vr != nullptr && vr->role == Role::function) { // a definition of its own
            implemented_.push_back(
                {.name = {.begin = ts_node_start_byte(name), .end = ts_node_end_byte(name)},
                 .type = type});
        } else {
            site(name, SiteKind::receiver, type);
        }
    }
}

TermId Generator::read_step(TermId of, std::string_view step, TSNode at) {
    const auto out = store_.fresh_var(solver_.level());
    solver_.add_read(of, store_.intern(step), out, why(at, "expected"));
    return narrowed(out, Narrow::present, at, "expected");
}

TermId Generator::written_for(TSNode literal, int depth, int around) {
    if (const auto known = written_for_.find(literal.id); known != written_for_.end()) {
        return known->second;
    }
    const auto type = around < kMostAround ? expected(literal, depth, around) : kNoId;
    written_for_.insert_or_assign(literal.id, type);
    return type;
}

TermId Generator::expected(TSNode n, int depth, int around) {
    const auto literal = n;
    const auto said = [&](TSNode note) {
        return ts_node_is_null(note) ? kNoId
                                     : narrowed(same_members(annotation(note, depth + 1)),
                                                Narrow::present, literal, "expected");
    };
    const auto returned = [&] {
        return fns_.empty() || !fns_.back().annotated
                   ? kNoId
                   : narrowed(same_members(fns_.back().result), Narrow::present, literal,
                              "expected");
    };
    for (int up = 0; up < kMostAround; ++up) {
        const auto outer = parse::parent_of(n);
        if (ts_node_is_null(outer)) {
            return kNoId;
        }
        const auto* r = rule(outer);
        if (r == nullptr) { // an entry of an object around it, or a list of arguments
            const auto holder = parse::parent_of(outer);
            const auto* hr = ts_node_is_null(holder) ? nullptr : rule(holder);
            if (hr == nullptr || hr->role != Role::record || type_of(outer) != hr->field) {
                return hr == nullptr ? kNoId : taken_by(outer, n);
            }
            const auto key = field(outer, hr->key);
            const auto on = type_of(key) == "property_identifier"
                                ? written_for(holder, depth, around + 1)
                                : kNoId; // a computed one, or one no path can hold
            return on == kNoId ? kNoId : read_step(on, text(key), literal);
        }
        switch (r->role) {
        case Role::transparent: // `{ ... } satisfies Clock`
            for (const auto c : named(outer)) {
                if (annotation_rule(c) != nullptr && !ts_node_eq(c, n)) {
                    return said(c);
                }
            }
            break;
        case Role::cast:
            if (const auto parts = named(outer); parts.size() > 1) {
                return said(parts.back());
            }
            break; // `as const`
        case Role::binding:
        case Role::field:
        case Role::parameter:
            return r->assign ? kNoId : said(field(outer, r->annotation));
        case Role::return_:
            return returned();
        case Role::function: // `(): Clock => ({ ... })`
            return ts_node_eq(field(outer, r->body), n) ? returned() : kNoId;
        case Role::array: {
            const auto on = written_for(outer, depth, around + 1);
            if (on == kNoId) {
                return kNoId;
            }
            // One for all it holds: a table of ten thousand rows is written this way.
            const auto [held, fresh] = held_by_.try_emplace(outer.id, kNoId);
            if (fresh) {
                held->second = read_step(on, extract::kElement, outer);
            }
            return held->second;
        }
        default:
            return kNoId;
        }
        n = outer;
    }
    return kNoId;
}

TermId Generator::same_members(TermId type) {
    static constexpr auto kSame = std::to_array<std::string_view>(
        {"NonNullable", "Omit", "Partial", "Pick", "Readonly", "Required"});
    constexpr int kDeepest = 4;
    for (int i = 0; i < kDeepest; ++i) {
        const auto t = store_.term(store_.shallow(type));
        if (t.kind != TermKind::nominal || t.count == 0 || solver_.is_class(t.name) ||
            std::ranges::find(kSame, store_.name(t.name)) == kSame.end()) {
            break;
        }
        type = store_.args(store_.shallow(type))[0];
    }
    return type;
}

TermId Generator::taken_by(TSNode arguments, TSNode n) {
    const auto call = parse::parent_of(arguments);
    const auto* r = rule(call);
    if ((r->role != Role::call && r->role != Role::construct) ||
        !ts_node_eq(field(call, r->arguments), arguments)) {
        return kNoId;
    }
    const auto given = named(arguments);
    const auto at = std::ranges::find_if(given, [&](TSNode a) { return ts_node_eq(a, n); });
    if (std::any_of(given.begin(), at, [](TSNode a) { return type_of(a) == "spread_element"; })) {
        return kNoId; // which one it is, only the values say
    }
    const auto parameter = at - given.begin();
    const auto callee = field(call, r->callee);
    const auto* cr = rule(callee);
    if (cr == nullptr) {
        return kNoId;
    }
    const auto* bound = cr->role == Role::identifier ? lookup(text(callee)) : nullptr;
    if (r->role == Role::construct) {
        const auto known = bound == nullptr ? store_.nominal(store_.intern(text(callee)))
                                            : store_.shallow(bound->type);
        const auto& t = store_.term(known);
        if (cr->role != Role::identifier || (bound != nullptr && t.kind != TermKind::statics)) {
            return kNoId;
        }
        return read_step(store_.nominal(t.name), takes("constructor", parameter), n);
    }
    if (cr->role == Role::identifier && (bound == nullptr || bound->arity != kNoId)) {
        return store_.nominal(store_.intern(takes(text(callee), parameter)));
    }
    if (cr->role != Role::member || calling_.empty() || !ts_node_eq(calling_.back().first, call) ||
        calling_.back().second == kNoId) {
        return kNoId; // what a variable holds is called
    }
    return read_step(calling_.back().second, takes(text(field(callee, cr->property)), parameter),
                     n);
}

TermId Generator::handed_to(TSNode function, std::size_t at, int depth) {
    if (!script() || ts_node_is_null(function)) {
        return kNoId;
    }
    auto name = field(function, "name"); // `{ run(ctx) {} }`
    auto object = parse::parent_of(function);
    if (type_of(object) == "pair") {
        name = field(object, "key"); // `{ run: (ctx) => {} }`
        object = parse::parent_of(object);
    }
    const auto* r = ts_node_is_null(object) ? nullptr : rule(object);
    if (r == nullptr || r->role != Role::record || type_of(name) != "property_identifier") {
        return kNoId;
    }
    const auto type = written_for(object, depth);
    return type == kNoId
               ? kNoId
               : read_step(type, takes(text(name), static_cast<std::ptrdiff_t>(at)), function);
}

} // namespace detail
} // namespace ulsp::analysis::types
