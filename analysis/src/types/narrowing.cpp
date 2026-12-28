// The one type that several values have, and the part of a type that is left where it is not null:
// decided once each has a shape (solver.hpp).
#include "analysis/types/solver.hpp"

#include <algorithm>

namespace ulsp::analysis::types {

bool Solver::decide_agree(const Constraint& c, std::uint32_t index) {
    const auto result = store_.shallow(c.b);
    TermId kept = kNoId;
    std::vector<TermId> nulls; // a path may give null: so may the value
    bool pending = false;
    for (std::uint32_t i = 0; i < c.count; ++i) {
        auto value = store_.shallow(call_args_[c.first + i]);
        if (value == result) {
            continue; // `x = x`
        }
        if (store_.term(value).kind == TermKind::union_) {
            const auto p = parts(value);
            nulls.insert(nulls.end(), p.null_like.begin(), p.null_like.end());
            if (!p.null_like.empty()) {
                value =
                    p.rest.empty() ? p.null_like.front() : store_.shallow(store_.union_of(p.rest));
            }
        }
        const Term& t = store_.term(value);
        if (t.kind == TermKind::var) {
            pending = true;
            continue;
        }
        if (null_like(value)) {
            nulls.push_back(value);
            continue;
        }
        if (never(value)) {
            continue; // a path that never ends here
        }
        const bool same = kept != kNoId && same_class(kept, value);
        if (value == store_.unknown() || (kept != kNoId && kept != value && !same)) {
            unify(c.b, store_.unknown(), index);
            return true;
        }
        kept = same && t.kind == TermKind::nominal ? kept : value;
    }
    if (pending) {
        return false; // one never known leaves the result unknown
    }
    if (kept != kNoId) {
        nulls.push_back(kept);
    }
    if (!nulls.empty()) {
        unify(c.b, store_.union_of(nulls), index);
    }
    return true;
}

bool Solver::same_class(TermId a, TermId b) const {
    const Term& x = store_.term(a);
    const Term& y = store_.term(b);
    const bool one_made = (x.kind == TermKind::external && y.kind == TermKind::nominal) ||
                          (x.kind == TermKind::nominal && y.kind == TermKind::external);
    return builtins_.python_mro && one_made && x.name == y.name && x.count == y.count;
}

bool Solver::null_like(TermId t) const {
    return std::ranges::find(builtins_.nullish, t) != builtins_.nullish.end();
}

bool Solver::never(TermId t) const {
    const Term& term = store_.term(t);
    return term.kind == TermKind::prim && store_.name(term.name) == kNever;
}

bool Solver::null_like_or_never(TermId t) const {
    return null_like(t) || never(t);
}

std::vector<TermId> Solver::absent_part(const Parts& p) const {
    auto kept = p.null_like;
    for (const auto m : p.rest) {
        const Term& t = store_.term(m);
        const auto name = t.kind == TermKind::prim ? store_.name(t.name) : std::string_view{};
        const bool boolean = name == "bool" || name == "boolean" || name == "Boolean";
        if (boolean || t.kind == TermKind::external || t.kind == TermKind::foreign ||
            t.kind == TermKind::unknown) {
            kept.push_back(m); // may be false
        }
    }
    return kept;
}

bool Solver::may_be_falsy(const Parts& p) const {
    // A class or a function is true; a scalar, an array, what is not known, and
    // an object too: PHP's SimpleXMLElement is false when empty, and which
    // classes extend it is not read (the PHP rules name no base clause).
    return !p.null_like.empty() || std::ranges::any_of(p.rest, [&](TermId m) {
        const auto kind = store_.term(m).kind;
        return !never(m) && kind != TermKind::statics && kind != TermKind::function;
    });
}

Solver::Parts Solver::parts(TermId t) {
    Parts out;
    std::vector<TermId> pending{store_.shallow(t)};
    while (!pending.empty() && step()) {
        const auto m = pending.back();
        pending.pop_back();
        switch (store_.term(m).kind) {
        case TermKind::union_: // a member bound to a union since it was made
            for (const auto inner : store_.args(m)) {
                pending.push_back(store_.shallow(inner));
            }
            break;
        case TermKind::var:
            out.open = true;
            [[fallthrough]];
        default:
            (null_like(m) ? out.null_like : out.rest).push_back(m);
            break;
        }
    }
    return out;
}

bool Solver::decide_narrow(const Constraint& c, std::uint32_t index) {
    const auto from = store_.shallow(c.a);
    const auto p = parts(from);
    if (p.open) {
        return false;
    }
    const auto type_of = [this](std::span<const TermId> members) {
        return members.empty() ? store_.prim(kNever) : store_.union_of(members);
    };
    switch (static_cast<Narrow>(c.member)) {
    case Narrow::present:
        // Nothing to take away: the same value, with what explains it.
        unify(c.b, p.null_like.empty() ? c.a : type_of(p.rest), index);
        return true;
    case Narrow::absent:
        unify(c.b, type_of(absent_part(p)), index);
        return true;
    case Narrow::after_present:
    case Narrow::after_absent:
    case Narrow::after_falsy: {
        const auto narrow = static_cast<Narrow>(c.member);
        const bool runs = narrow == Narrow::after_present
                              ? std::ranges::any_of(p.rest, [&](TermId m) { return !never(m); })
                          : narrow == Narrow::after_absent ? !absent_part(p).empty()
                                                           : may_be_falsy(p);
        unify(c.b, runs ? call_args_[c.first] : store_.prim(kNever), index);
        return true;
    }
    case Narrow::built_in: {
        const bool built_in = std::ranges::all_of(
            p.rest, [&](TermId m) { return store_.term(m).kind == TermKind::prim; });
        unify(c.b, built_in ? call_args_[c.first] : store_.unknown(), index);
        return true;
    }
    case Narrow::through: {
        const auto value = store_.shallow(call_args_[c.first]);
        const auto kind = store_.term(value).kind;
        if (kind == TermKind::var) {
            return false;
        }
        // What another file says it is has no null to show: the name is kept.
        if ((p.null_like.empty() && !builtins_.safe_calls_nullable) || kind == TermKind::external ||
            kind == TermKind::foreign || kind == TermKind::unknown) {
            unify(c.b, call_args_[c.first], index);
            return true;
        }
        const std::vector<TermId> both{value, builtins_.nullish.front()};
        unify(c.b, store_.union_of(both), index);
        return true;
    }
    case Narrow::or_default: {
        const auto held = store_.shallow(p.null_like.empty() ? c.a : type_of(p.rest));
        const auto value = store_.shallow(call_args_[c.first]);
        const Term& was = store_.term(held);
        const Term& other = store_.term(value);
        if (other.kind == TermKind::var) {
            return false;
        }
        // `{ rows = [] }` is a list of whatever `rows` holds; a function or a number is no object.
        const bool object = other.kind == TermKind::external || other.kind == TermKind::foreign ||
                            (other.kind == TermKind::nominal && other.name != builtins_.array);
        const bool same = held == value || (was.kind == TermKind::nominal &&
                                            other.kind == was.kind && other.name == was.name);
        unify(c.b, object && !same ? store_.unknown() : held, index);
        return true;
    }
    }
    return true;
}

} // namespace ulsp::analysis::types
