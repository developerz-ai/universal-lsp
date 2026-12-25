// What the code around an object literal says its type is: `{ tick() {} }` returned where a
// `Clock` is declared, kept in a variable of that type, or given to a parameter of it. Its
// methods implement that type's (resolve/overrides.hpp), which no word at them says.
#include "analysis/extract/type_hints.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "generator.hpp"

#include <algorithm>
#include <array>

namespace ulsp::analysis::types {
namespace detail {
namespace {

/// Literals one inside another that a type is looked for through.
constexpr int kMostAround = 16;

/// Puts `step` in front of what is read of it.
void lead(std::string& path, std::string_view step) {
    path.insert(0, path.empty() ? std::string(step) : std::string(step) + ' ');
}

} // namespace

void Generator::implement(TSNode n, const NodeRule& r, int depth) {
    const auto as = rules_.style == Style::typescript ? expected(n, depth) : std::nullopt;
    if (!as) {
        return;
    }
    for (const auto c : named(n)) {
        const auto* cr = rule(c);
        const bool entry = std::string_view(ts_node_type(c)) == r.field;
        const auto name = entry                                         ? field(c, r.key)
                          : cr != nullptr && cr->role == Role::function ? field(c, cr->name)
                                                                        : TSNode{};
        if (!ts_node_is_null(name)) {
            implemented_.push_back(
                {.name = {.begin = ts_node_start_byte(name), .end = ts_node_end_byte(name)},
                 .type = as->type,
                 .path = as->path});
        }
    }
}

std::optional<Implemented> Generator::expected(TSNode n, int depth) {
    std::string path;
    const auto said = [&](TSNode note) -> std::optional<Implemented> {
        if (ts_node_is_null(note)) {
            return std::nullopt;
        }
        return Implemented{.name = {}, .type = annotation(note, depth + 1), .path = path};
    };
    const auto returned = [&]() -> std::optional<Implemented> {
        if (fns_.empty() || !fns_.back().annotated) {
            return std::nullopt;
        }
        return Implemented{.name = {}, .type = fns_.back().result, .path = path};
    };
    for (int up = 0; up < kMostAround; ++up) {
        const auto around = parse::parent_of(n);
        if (ts_node_is_null(around)) {
            return std::nullopt;
        }
        const auto* r = rule(around);
        if (r == nullptr) { // an entry of an object around it, or a list of arguments
            const auto holder = parse::parent_of(around);
            const auto* hr = ts_node_is_null(holder) ? nullptr : rule(holder);
            if (hr == nullptr || hr->role != Role::record || ts_node_type(around) != hr->field) {
                auto as = hr == nullptr ? std::nullopt : taken_by(around, n);
                if (as && !path.empty()) {
                    as->path += ' ' + path;
                }
                return as;
            }
            const auto key = text(field(around, hr->key));
            if (key.empty() || key.find_first_of(" ()'\"[") != std::string_view::npos) {
                return std::nullopt; // a computed one, or one no path can hold
            }
            lead(path, key);
            n = holder;
            continue;
        }
        switch (r->role) {
        case Role::transparent: // `{ ... } satisfies Clock`
            for (const auto c : named(around)) {
                if (annotation_rule(c) != nullptr && !ts_node_eq(c, n)) {
                    return said(c);
                }
            }
            break;
        case Role::cast:
            if (const auto parts = named(around); parts.size() > 1) {
                return said(parts.back());
            }
            break; // `as const`
        case Role::binding:
        case Role::field:
        case Role::parameter:
            return r->assign ? std::nullopt : said(field(around, r->annotation));
        case Role::return_:
            return returned();
        case Role::function: // `(): Clock => ({ ... })`
            return ts_node_eq(field(around, r->body), n) ? returned() : std::nullopt;
        case Role::array:
            lead(path, extract::kElement);
            break;
        default:
            return std::nullopt;
        }
        n = around;
    }
    return std::nullopt;
}

std::optional<Implemented> Generator::taken_by(TSNode arguments, TSNode n) {
    const auto call = parse::parent_of(arguments);
    const auto* r = rule(call);
    if ((r->role != Role::call && r->role != Role::construct) ||
        !ts_node_eq(field(call, r->arguments), arguments)) {
        return std::nullopt;
    }
    const auto given = named(arguments);
    const auto at = std::ranges::find_if(given, [&](TSNode a) { return ts_node_eq(a, n); });
    const bool spread = std::any_of(given.begin(), at, [](TSNode a) {
        return std::string_view(ts_node_type(a)) == "spread_element";
    });
    if (spread) {
        return std::nullopt; // which one it is, only the values say
    }
    const auto step = [&](std::string_view callee) {
        return std::string(callee) + '(' + std::to_string(at - given.begin()) + ')';
    };
    const auto callee = field(call, r->callee);
    const auto* cr = rule(callee);
    if (cr == nullptr) {
        return std::nullopt;
    }
    const auto* bound = cr->role == Role::identifier ? lookup(text(callee)) : nullptr;
    if (r->role == Role::construct) {
        const auto known = bound == nullptr ? store_.nominal(store_.intern(text(callee)))
                                            : store_.shallow(bound->type);
        const auto& t = store_.term(known);
        if (cr->role != Role::identifier || (bound != nullptr && t.kind != TermKind::statics)) {
            return std::nullopt;
        }
        return Implemented{.name = {}, .type = store_.nominal(t.name), .path = step("constructor")};
    }
    if (cr->role == Role::identifier && (bound == nullptr || bound->arity != kNoId)) {
        return Implemented{.name = {}, .type = kNoId, .path = step(text(callee))};
    }
    if (cr->role != Role::member || calling_.empty() || !ts_node_eq(calling_.back().first, call) ||
        calling_.back().second == kNoId) {
        return std::nullopt; // what a variable holds is called
    }
    return Implemented{.name = {},
                       .type = calling_.back().second,
                       .path = step(text(field(callee, cr->property)))};
}

} // namespace detail

TermId FileTypes::unwrapped(TermId type) const {
    static constexpr auto kSame = std::to_array<std::string_view>(
        {"NonNullable", "Omit", "Partial", "Pick", "Readonly", "Required"});
    constexpr int kDeepest = 4;
    for (int i = 0; i < kDeepest; ++i) {
        type = present(type);
        const auto& t = store_.term(type);
        if (t.kind != TermKind::nominal || t.count == 0 || solver_.is_class(t.name) ||
            std::ranges::find(kSame, store_.name(t.name)) == kSame.end()) {
            break;
        }
        type = store_.args(type)[0];
    }
    return present(type);
}

TermId FileTypes::element(TermId type) const {
    type = unwrapped(type);
    const auto& t = store_.term(type);
    const auto name =
        t.kind == TermKind::nominal && t.count == 1 ? store_.name(t.name) : std::string_view{};
    return name == rules_.array_type || name == "ReadonlyArray" ? store_.args(type)[0] : kNoId;
}

} // namespace ulsp::analysis::types
