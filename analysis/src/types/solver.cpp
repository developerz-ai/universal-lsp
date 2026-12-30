#include "analysis/types/solver.hpp"

#include "analysis/parse/time_limit.hpp"
#include "engine/core/error.hpp"

#include <algorithm>

namespace ulsp::analysis::types {
Solver::Solver(TypeStore& store, std::uint64_t budget, Builtins builtins)
    : store_(store), budget_(budget), builtins_(std::move(builtins)) {}

bool Solver::step() {
    if (exhausted_) {
        return false;
    }
    ++steps_;
    if (steps_ > budget_ || ((steps_ & 0xFFFU) == 0 && parse::TimeLimit::reached())) {
        exhausted_ = true;
        drop_queues();
        return false;
    }
    return true;
}

std::uint32_t Solver::add_call(TermId callee, std::span<const TermId> args, TermId result,
                               const Provenance& why, ConstraintKind kind) {
    const auto first = static_cast<std::uint32_t>(call_args_.size());
    call_args_.insert(call_args_.end(), args.begin(), args.end());
    return add({.kind = kind,
                .a = callee,
                .b = result,
                .member = 0,
                .first = first,
                .count = static_cast<std::uint32_t>(args.size()),
                .why = why});
}

std::uint32_t Solver::agree(std::span<const TermId> values, TermId result, const Provenance& why,
                            bool returned) {
    const auto index = add_call(result, values, result, why, ConstraintKind::agree);
    log_[index].member = returned ? kReturned : 0;
    return index;
}

std::uint32_t Solver::narrow(TermId from, Narrow part, TermId result, const Provenance& why,
                             TermId value) {
    if (part == Narrow::through && builtins_.safe_calls_nullable && builtins_.nullish.empty()) {
        throw core::ConfigError("types::Solver::narrow",
                                "a safe call (`a?.b`) is null whatever `a` is, but types.nullish "
                                "lists no type for it to give",
                                "list the language's null in types.nullish, e.g. { \"null\" }, "
                                "or drop `optional` from the member and call rows");
    }
    Constraint c{.kind = ConstraintKind::narrow,
                 .a = from,
                 .b = result,
                 .member = static_cast<Sym>(part),
                 .first = static_cast<std::uint32_t>(call_args_.size()),
                 .count = value == kNoId ? 0U : 1U,
                 .why = why};
    if (value != kNoId) {
        call_args_.push_back(value);
    }
    return add(c);
}

Sym Solver::self_type(Sym klass) {
    const auto name = store_.scoped_name(store_.name(klass), kNoId);
    self_types_.insert_or_assign(name, klass);
    class_changed(name);
    return name;
}

const ClassInfo* Solver::find_class(Sym name) const {
    const auto it = classes_.find(name);
    return it == classes_.end() ? nullptr : &it->second;
}

TermId Solver::new_table() {
    const auto id = static_cast<std::uint32_t>(tables_.size());
    tables_.emplace_back();
    return store_.table(id);
}

void Solver::link(VarId a, VarId b, std::uint32_t reason) {
    auto& va = store_.var(a);
    auto& vb = store_.var(b);
    // Union by rank; the surviving root takes the shallower level.
    VarId child = a;
    VarId root = b;
    if (va.rank > vb.rank) {
        child = b;
        root = a;
    }
    auto& c = store_.var(child);
    auto& r = store_.var(root);
    if (c.rank == r.rank) {
        ++r.rank;
    }
    r.level = std::min(r.level, c.level);
    if (r.binding == kNoId) {
        r.binding = c.binding;
        r.reason = c.reason;
    }
    c.parent = root;
    c.origin = root;
    c.reason = reason;
    if (doubts_.type_parameters.contains(child)) {
        doubts_.type_parameters.insert(root);
    }
    changed(a);
    changed(b);
}

/// What another file has, or a call gives that it has: of no other term it is asked by which calls
/// a variable got it (detail::CalledTypes).
static void comes(TypeStore& store, VarId variable, TermId t, std::uint32_t reason) {
    if (!store.passed().kept()) {
        return;
    }
    const auto kind = store.term(t).kind;
    if (kind == TermKind::foreign || kind == TermKind::external || kind == TermKind::nominal) {
        store.passed().comes(variable, t, reason);
    }
}

void Solver::bind(VarId root, TermId t, std::uint32_t reason) {
    auto& v = store_.var(root);
    v.binding = t;
    v.reason = reason;
    comes(store_, root, t, reason);
    changed(root);
}

bool Solver::occurs_and_adjust(VarId root, TermId t) {
    return scan(t, store_.var(root).level, root);
}

bool Solver::scan(TermId t, std::uint32_t level, VarId root) {
    // A term with nothing below it is the whole walk: most scans, and they
    // need neither the stack nor the visited set. Same answer, same one step.
    if (const Term& term = store_.term(t); term.kind == TermKind::var) {
        const auto r = store_.find(term.name);
        if (auto& v = store_.var(r); r == root || v.binding == kNoId) {
            if (!step() || r == root) {
                return true; // out of budget, or the occurs check failed
            }
            v.level = std::min(v.level, level);
            return false;
        }
    } else if (term.count == 0) {
        return !step();
    }
    stack_.clear();
    seen_.clear();
    stack_.push_back(t);
    bool found = false;
    while (!stack_.empty()) {
        if (!step()) {
            return true; // out of budget: refuse the binding; nothing is trusted now
        }
        const auto cur = stack_.back();
        stack_.pop_back();
        if (!seen_.insert(cur).second) {
            continue;
        }
        const Term& term = store_.term(cur);
        if (term.kind == TermKind::var) {
            const auto r = store_.find(term.name);
            if (r == root) {
                found = true;
                continue;
            }
            auto& v = store_.var(r);
            if (v.binding == kNoId) {
                v.level = std::min(v.level, level);
            } else {
                stack_.push_back(v.binding);
            }
            continue;
        }
        for (const auto a : store_.args(cur)) {
            stack_.push_back(a);
        }
    }
    return found;
}

void Solver::unify(TermId a, TermId b, std::uint32_t reason) {
    if (a == log_[reason].b) {
        doubts_.told[reason] = b; // the result of a read or a call
    }
    pairs_.clear();
    pairs_.push_back({.a = a, .b = b, .owner = kNoId});
    auto root_of = [this](TermId t) {
        const Term& term = store_.term(t);
        return term.kind == TermKind::var ? store_.find(term.name) : kNoId;
    };
    while (!pairs_.empty()) {
        if (!step()) {
            return;
        }
        const auto [x, y, owner] = pairs_.back();
        pairs_.pop_back();
        if (x == y) {
            continue;
        }
        const auto rx = root_of(x);
        const auto ry = root_of(y);
        if (rx != kNoId && ry != kNoId) {
            if (rx != ry) {
                join(rx, ry, reason);
            }
            continue;
        }
        if (rx != kNoId || ry != kNoId) {
            const auto r = rx != kNoId ? rx : ry;
            const auto other = rx != kNoId ? y : x;
            const auto bound = store_.var(r).binding;
            if (bound == store_.unknown()) {
                absorb(r, other, reason); // poisoned: still met, still decomposed
            } else if (bound != kNoId) {
                comes(store_, r, other, reason);
                pairs_.push_back({.a = flat_binding(r), .b = other, .owner = r});
            } else if (other != store_.unknown() && doubts_.type_parameters.contains(r)) {
                poison(r, reason); // `T` and a `Row`: two shapes, as in any conflict
                absorb(r, other, reason);
            } else if (other == store_.unknown() || !occurs_and_adjust(r, other)) {
                bind(r, other, reason); // unknown needs no occurs check
            } else {
                bind(r, other, reason);
                infinite(r, other, reason);
            }
            continue;
        }
        if (x == store_.unknown() || y == store_.unknown()) {
            poison(owner, reason); // unknown absorbs: never one side of a conflict
            continue;
        }
        if (!same_shape(x, y)) {
            if (beside_none(x, y, owner, reason) || beside_self(x, y, owner, reason)) {
                continue;
            }
            errors_.push_back({.kind = ErrorKind::mismatch, .constraint = reason});
            if (owner != kNoId) {
                poison(owner, reason);
                absorb(owner, x, reason);
                absorb(owner, y, reason);
            }
            continue;
        }
        const auto xs = store_.args(x);
        const auto ys = store_.args(y);
        const bool functions =
            doubts_.declared_functions && store_.term(x).kind == TermKind::function;
        for (std::size_t i = xs.size(); i-- > 0;) {
            pairs_.push_back({.a = xs[i], .b = ys[i], .owner = owner});
            if (functions && i + 1 < xs.size()) {
                same_parameter(xs[i], ys[i]);
            }
        }
    }
}

bool Solver::type_parameter(TermId t) {
    const Term& term = store_.term(store_.shallow(t));
    return term.kind == TermKind::var && doubts_.type_parameters.contains(term.name);
}

void Solver::flows(TermId a, TermId b, std::uint32_t reason, bool typed) {
    if (type_parameter(b)) {
        return; // declared, as any other is that a value flows into
    }
    if (store_.term(store_.shallow(b)).kind == TermKind::var || shares_shape(a, b)) {
        typed ? meet(a, b, reason) : unify(a, b, reason);
    }
    // Otherwise a check only: a value never rewrites the declared type it
    // flows into, and a slot's type is never guessed from a value's.
}

void Solver::meet(TermId a, TermId b, std::uint32_t reason) {
    // `const all: Low[] = rows()`, `log(this.rows)` with `log(x: any[])`: neither has anything to
    // learn, and a conflict would take what the list holds from everybody who has it.
    const bool value = settled(a);
    const bool slot = settled(b);
    if (value && slot) {
        return;
    }
    // Nor does the one that has nothing to learn lose anything to the other: that meets a copy.
    FlatMap<VarId, TermId> none;
    unify(value ? instantiate_at(a, none, 0) : a, slot ? instantiate_at(b, none, 0) : b, reason);
}

bool Solver::settled(TermId t) {
    stack_.clear();
    seen_.clear();
    stack_.push_back(t);
    while (!stack_.empty()) {
        const auto cur = stack_.back();
        stack_.pop_back();
        if (!step()) {
            return false;
        }
        if (!seen_.insert(cur).second) {
            continue;
        }
        const Term& term = store_.term(cur);
        if (term.kind == TermKind::var) {
            const auto& v = store_.var(store_.find(term.name));
            // Of a poisoned one the shapes it met are still to be learned.
            if (v.binding == kNoId || v.binding == store_.unknown() ||
                (v.reason != kNoId && log_[v.reason].kind == ConstraintKind::flows)) {
                return false;
            }
            stack_.push_back(v.binding);
            continue;
        }
        for (const auto a : store_.args(cur)) {
            stack_.push_back(a);
        }
    }
    return true;
}

void Solver::solve_equalities() {
    zonked_.clear();
    while (!equalities_.empty() && !exhausted_) {
        const auto i = equalities_.back();
        equalities_.pop_back();
        unify(log_[i].a, log_[i].b, i);
    }
}

void Solver::solve() {
    zonked_.clear();
    while (!exhausted_) {
        solve_equalities();
        bool moved = run_pass();
        // A flow decided as a check only unifies once its sides share a
        // shape, whenever that happens.
        moved = run_checks() || moved;
        if (exhausted_) {
            break;
        }
        if (moved || !equalities_.empty()) {
            continue;
        }
        if (final_ && !generic_reads_) {
            generic_reads_ = true;
            wake_parked();
            continue;
        }
        // Stuck: a value flowing into a still-unknown slot gives it its type.
        const auto forced = forced_flows();
        for (const auto i : forced) {
            // A copy, as Solver::give() has it: a variable handed to a parameter keeps its type,
            // whatever else is handed there.
            const auto value = log_[i].a;
            unify(builtins_.copies ? store_.shallow(value) : value, log_[i].b, i);
        }
        if (forced.empty()) {
            break;
        }
    }
}

void Solver::finish() {
    final_ = true;
    wake_parked();
    solve();
    if (late_.empty() || exhausted_) {
        return;
    }
    told_ = true;
    // What a constraint that waits would give: `this.b()`, whose `b` gives `this.a()`. Of any
    // other variable nothing is ever said: a type parameter, a name that is given no value.
    FlatSet<VarId> awaited;
    for (std::uint32_t i = 0; i < log_.size(); ++i) {
        const auto kind = log_[i].kind;
        const Term& out = store_.term(store_.shallow(log_[i].b));
        if (waiting(i) && out.kind == TermKind::var && kind != ConstraintKind::flows &&
            kind != ConstraintKind::member_write) {
            awaited.insert(out.name);
        }
    }
    const auto in_turn = [&](const Constraint& c) {
        const auto result = store_.shallow(c.b);
        for (std::uint32_t k = 0; k < c.count; ++k) {
            const auto p = parts(call_args_[c.first + k]);
            if (std::ranges::any_of(p.rest, [&](TermId m) {
                    const Term& t = store_.term(m);
                    return t.kind == TermKind::var && m != result && !awaited.contains(t.name);
                })) {
                return false;
            }
        }
        return true;
    };
    for (const auto i : late_) {
        if (wakeup_.state[i] != Wakeup::State::parked) {
            continue;
        }
        if (log_[i].kind == ConstraintKind::agree) {
            if (!in_turn(log_[i])) {
                continue; // `return x;`, a `T`: what else it returns says nothing of that one
            }
            log_[i].member = kReturnedInTurn;
        }
        wakeup_.state[i] = Wakeup::State::ready;
        wakeup_.ready.push(i);
    }
    solve();
}

bool Solver::try_waiting(std::uint32_t index) {
    if (!step()) {
        return true;
    }
    const Constraint c = log_[index];
    switch (c.kind) {
    case ConstraintKind::equal:
        unify(c.a, c.b, index);
        return true;
    case ConstraintKind::flows: {
        const auto sb = store_.shallow(c.b);
        const auto sa = store_.shallow(c.a);
        if (type_parameter(c.b)) {
            return true; // `held: T`: what is written there does not say what `T` is
        }
        // A variable side waits: an unknown slot takes the value's type when
        // the solver is stuck (solve()); an unknown value is never typed from
        // its slot, but is checked once something else gives it a shape.
        if (store_.term(sb).kind == TermKind::var || store_.term(sa).kind == TermKind::var) {
            return false;
        }
        if (shares_shape(c.a, c.b)) {
            meet(c.a, c.b, index);
        } else {
            make_check(index);
        }
        return true;
    }
    case ConstraintKind::member_read:
        return read_member(c, index);
    case ConstraintKind::member_write:
        return write_member(c, index);
    case ConstraintKind::call:
    case ConstraintKind::construct:
    case ConstraintKind::await_:
    case ConstraintKind::element:
    case ConstraintKind::unwrap:
        return decide_call(c, index);
    case ConstraintKind::agree:
        return decide_agree(c, index);
    case ConstraintKind::narrow:
        return decide_narrow(c, index);
    }
    return true;
}

} // namespace ulsp::analysis::types
