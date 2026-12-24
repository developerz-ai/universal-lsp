// What a solved type is worth (doubts.hpp): a value that nothing types, a parameter any call
// may give anything, an undeclared member written two ways. Unification typed each by what
// it was equated with; from here on it has no type, nor has what holds it or is read of it.
//
// The solver is left as it is: a doubt marks variables, and zonk() answers for them. So what
// a doubtful value was equated with keeps its own type (`repo = Repo(); f(repo)`).
#include "analysis/types/solver.hpp"

#include <algorithm>
#include <span>

namespace ulsp::analysis::types {

void Solver::open_parameter(TermId parameter) {
    if (doubts_.dynamic) {
        doubts_.open.push_back(store_.term(parameter).name);
    }
}

void Solver::declare_member(TermId slot) {
    if (doubts_.dynamic && store_.term(slot).kind == TermKind::var) {
        doubts_.declared.insert(store_.term(slot).name);
    }
}

void Solver::same_parameter(TermId a, TermId b) {
    const Term& p = store_.term(a);
    const Term& q = store_.term(b);
    if (p.kind == TermKind::var) {
        doubts_.wanted.emplace(p.name, q.kind == TermKind::var ? q.name : kNoId);
    }
    if (q.kind == TermKind::var) {
        doubts_.wanted.emplace(q.name, p.kind == TermKind::var ? p.name : kNoId);
    }
}

bool Solver::doubtful(TermId t) const {
    const Term& term = store_.term(t);
    return term.kind == TermKind::var && term.name < doubts_.found.size() &&
           doubts_.found[term.name];
}

bool Solver::doubt(TermId t) {
    const Term& term = store_.term(t);
    if (term.kind != TermKind::var || doubts_.found[term.name]) {
        return false;
    }
    doubts_.found[term.name] = true;
    return true;
}

bool Solver::agrees(TermId value, TermId slot) {
    const auto v = store_.shallow(value);
    if (null_like(v)) {
        return true; // `self.repo = None` when it is closed
    }
    if (doubtful(value)) {
        return false;
    }
    const auto s = store_.shallow(slot);
    const Term& a = store_.term(v);
    const Term& b = store_.term(s);
    return v == s || (a.kind == TermKind::nominal && b.kind == a.kind && a.name == b.name);
}

bool Solver::gives_doubt(const Constraint& c) {
    const auto it = doubts_.generalized.find(store_.shallow(c.a));
    if (it == doubts_.generalized.end()) {
        return false; // what it gave is its own result (Doubts::told)
    }
    const auto function = store_.shallow(it->second);
    if (store_.term(function).kind != TermKind::function) {
        return false;
    }
    const auto result = store_.args(function).back();
    if (doubtful(result)) {
        return true;
    }
    const auto held = store_.shallow(result); // an async one: `Promise<...>` of it
    return store_.term(held).kind == TermKind::nominal &&
           store_.term(held).name == builtins_.promise &&
           std::ranges::any_of(store_.args(held), [this](TermId t) { return doubtful(t); });
}

bool Solver::spread_doubt(std::uint32_t index) {
    const Constraint& c = log_[index];
    const auto told = doubts_.told[index];
    switch (c.kind) {
    case ConstraintKind::equal: // a holds b (every Generator::equal is written so)
        return doubtful(c.b) && doubt(c.a);
    case ConstraintKind::flows:
        return false; // into what is declared, or a parameter: that says its type itself
    case ConstraintKind::member_write: {
        const auto wrote = [&](TermId slot) {
            return !doubtful(slot) && !doubts_.declared.contains(store_.term(slot).name) &&
                   !agrees(c.b, slot) && doubt(slot);
        };
        if (!doubts_.dynamic || told != kNoId) {
            return doubts_.dynamic && wrote(told);
        }
        // `def put(box): box.api = First()`: an object of any class here that has an `api`.
        const auto slots = doubts_.slots.find(c.member);
        const auto on = store_.term(subject(c.a)).kind;
        bool more = false;
        if (slots != doubts_.slots.end() && on != TermKind::nominal && on != TermKind::statics) {
            for (const auto slot : slots->second) {
                more = wrote(slot) || more;
            }
        }
        return more;
    }
    case ConstraintKind::agree:
    case ConstraintKind::narrow:
    case ConstraintKind::member_read:
    case ConstraintKind::call:
    case ConstraintKind::construct:
    case ConstraintKind::await_:
    case ConstraintKind::element:
        break;
    }
    if (doubtful(c.b)) {
        return false;
    }
    const bool chosen = c.kind == ConstraintKind::agree || c.kind == ConstraintKind::narrow;
    // Only these two have a list there: `first` of another kind may lie behind all of them.
    const auto values = chosen ? std::span<const TermId>(call_args_).subspan(c.first, c.count)
                               : std::span<const TermId>{};
    const bool in_doubt = told == kNoId || doubtful(told) ||
                          (c.kind != ConstraintKind::agree && doubtful(c.a)) ||
                          std::ranges::any_of(values, [this](TermId t) { return doubtful(t); }) ||
                          (c.kind == ConstraintKind::call && gives_doubt(c));
    return in_doubt && doubt(c.b);
}

void Solver::find_doubts() {
    zonked_.clear();
    doubts_.found.assign(store_.var_count(), false);
    const FlatSet<VarId> open(doubts_.open.begin(), doubts_.open.end());
    for (const auto parameter : doubts_.open) {
        // A function handed to where its parameters are declared is given those.
        const auto met = doubts_.wanted.find(parameter);
        if (met == doubts_.wanted.end() || open.contains(met->second)) {
            doubts_.found[parameter] = true;
        }
    }
    for (auto list : doubts_.elements.empty() ? std::vector<TermId>{} : doubts_.handed) {
        list = store_.shallow(list);
        while (store_.term(list).kind == TermKind::nominal &&
               store_.term(list).name == builtins_.array && !store_.args(list).empty()) {
            const auto element = store_.args(list).front();
            const Term& held = store_.term(element);
            if (held.kind == TermKind::var && doubts_.elements.contains(held.name) &&
                !doubt(element)) {
                break; // seen, with all that is in it
            }
            list = store_.shallow(element);
        }
    }
    // The log is in the order of the text, so a doubt is mostly found before what holds it.
    // A chain the other way round takes a pass for each link: those are paid for.
    constexpr int kFree = 2;
    bool more = true;
    for (int pass = 0; more && !exhausted_; ++pass) {
        more = false;
        for (std::uint32_t i = 0; i < log_.size(); ++i) {
            if (pass >= kFree && !step()) {
                return; // exhausted: every type is unknown
            }
            more = spread_doubt(i) || more;
        }
    }
}

} // namespace ulsp::analysis::types
