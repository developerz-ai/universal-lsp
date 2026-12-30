// The one type that several values have, and the part of a type that is left where it is not null:
// decided once each has a shape (solver.hpp).
#include "analysis/types/solver.hpp"

#include <algorithm>

namespace ulsp::analysis::types {

bool Solver::decide_agree(const Constraint& c, std::uint32_t index) {
    const auto result = store_.shallow(c.b);
    const bool returned = c.member != 0;
    TermId kept = kNoId;
    TermId open = kNoId;       // one that is not known yet
    std::vector<TermId> nulls; // a path may give null: so may the value
    bool pending = false;
    bool widened = false;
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
        const Term t = store_.term(value); // merged() makes others
        if (t.kind == TermKind::var) {
            // `same<T>(a: T, b: T)`: whatever it is, the two are one.
            pending = pending || !returned || (open != kNoId && open != value);
            open = value;
            continue;
        }
        if (null_like(value)) {
            nulls.push_back(value);
            continue;
        }
        if (never(value)) {
            continue; // a path that never ends here
        }
        if (const auto both = kept == kNoId ? kNoId : wider(kept, value); both != kNoId) {
            kept = both;
            widened = true;
            continue;
        }
        if (returned && kept != kNoId && kept != value) {
            if (const auto one = merged(kept, value, index); one != kNoId) {
                kept = one;
                continue;
            }
        }
        const bool same = kept != kNoId && same_class(kept, value);
        if (value == store_.unknown() || (kept != kNoId && kept != value && !same)) {
            unify(c.b, store_.unknown(), index);
            return true;
        }
        kept = same && t.kind == TermKind::nominal ? kept : value;
    }
    // `result` is known before all it rests on where a function that gives this one says it.
    const bool round = open != kNoId && (pending || kept != kNoId ||
                                         (returned && store_.term(result).kind != TermKind::var));
    if (round && c.member != kReturnedInTurn) {
        if (returned) {
            late_.push_back(index);
        }
        return false; // one never known leaves the result unknown
    }
    kept = kept == kNoId ? open : kept;
    if (kept != kNoId) {
        nulls.push_back(kept);
    }
    if (!nulls.empty()) {
        unify(c.b, store_.union_of(nulls), index);
        if (const Term& to = store_.term(c.b); widened && to.kind == TermKind::var) {
            widened_.push_back(to.name);
        }
    } else if (returned) {
        doubts_.told[index] = c.b; // every value is what another function said already
    }
    // `a() { if (x) return this.b(); return new Row(); }`, whose `b` gives `this.a()`: each waits
    // for the other. What is not known by now is what the rest is, and doubted if nobody says so.
    for (std::uint32_t i = 0; round && i < c.count; ++i) {
        if (const auto value = call_args_[c.first + i];
            store_.term(store_.shallow(value)).kind == TermKind::var) {
            unify(value, c.b, index);
        }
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

TermId Solver::wider(TermId a, TermId b) {
    const Term x = store_.term(a);
    const Term y = store_.term(b);
    if (!builtins_.own_self || x.kind != TermKind::nominal || y.kind != TermKind::nominal ||
        x.name == y.name || real(x.name) != real(y.name) ||
        !std::ranges::equal(store_.args(a), store_.args(b))) {
        return kNoId;
    }
    const auto args = store_.args(a);
    return store_.nominal(real(x.name), std::vector<TermId>(args.begin(), args.end()));
}

TermId Solver::merged(TermId a, TermId b, std::uint32_t reason) {
    if (!same_shape(a, b) || store_.term(a).name != store_.term(b).name) {
        return kNoId;
    }
    meet(a, b, reason); // `[]` learns what the other holds
    FlatMap<VarId, TermId> none;
    const auto one = instantiate_at(a, none, 0);
    const auto other = instantiate_at(b, none, 0);
    const auto had = store_.args(one);
    if (had.size() != store_.args(other).size()) {
        return kNoId; // out of steps
    }
    std::vector<TermId> args(had.begin(), had.end());
    for (std::size_t i = 0; i < args.size(); ++i) {
        args[i] = args[i] == store_.args(other)[i] ? args[i] : store_.unknown();
    }
    return store_.with_args(one, args);
}

bool Solver::either(TermId t) const {
    const auto is_it = [&](TermId each) {
        const Term& term = store_.term(each);
        return term.kind == TermKind::var && doubts_.widened.contains(store_.find_const(term.name));
    };
    return is_it(t) ||
           (store_.term(t).kind == TermKind::nominal && std::ranges::any_of(store_.args(t), is_it));
}

bool Solver::lacks(TermId value, std::string_view member) const {
    if (value == kNoId || doubtful(value)) {
        return false;
    }
    const Term& t = store_.term(store_.shallow_const(value));
    const auto* info = t.kind == TermKind::nominal ? find_class(real(t.name)) : nullptr;
    const auto is_it = [&](const auto& has) {
        const auto name = store_.name(has.first);
        return name == member || name == "__getattr__" || name == "__getattribute__";
    };
    return info != nullptr && info->bases.empty() && std::ranges::none_of(info->members, is_it) &&
           std::ranges::none_of(info->statics, is_it);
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
    if (builtins_.python_mro && !final_ && p.rest.empty()) {
        return false; // None so far: what it is given may still be found (beside_none)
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
        // Python's `self.api or Api()`: it is written of what may be None, which a variable that
        // holds an `Api` too does not say (beside_none).
        const bool variable = builtins_.python_mro && store_.term(c.a).kind == TermKind::var;
        const bool runs = narrow == Narrow::after_present
                              ? std::ranges::any_of(p.rest, [&](TermId m) { return !never(m); })
                          : narrow == Narrow::after_absent ? variable || !absent_part(p).empty()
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
        const bool same =
            held == value || (was.kind == TermKind::nominal && other.kind == was.kind &&
                              (other.name == was.name || real(other.name) == was.name));
        unify(c.b, object && !same ? store_.unknown() : held, index);
        return true;
    }
    }
    return true;
}

} // namespace ulsp::analysis::types
