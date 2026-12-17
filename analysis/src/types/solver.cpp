#include "analysis/types/solver.hpp"

#include "engine/core/error.hpp"

#include <algorithm>

namespace ulsp::analysis::types {
Solver::Solver(TypeStore& store, std::uint64_t budget, Builtins builtins)
    : store_(store), budget_(budget), builtins_(std::move(builtins)) {}

bool Solver::step() {
    if (exhausted_) {
        return false;
    }
    if (++steps_ > budget_) {
        exhausted_ = true;
        equalities_.clear();
        waiting_.clear();
        checks_.clear();
        return false;
    }
    return true;
}

std::uint32_t Solver::add(Constraint constraint) {
    const auto index = static_cast<std::uint32_t>(log_.size());
    const auto kind = constraint.kind;
    log_.push_back(constraint);
    if (exhausted_) {
        return index;
    }
    (kind == ConstraintKind::equal ? equalities_ : waiting_).push_back(index);
    return index;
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

std::uint32_t Solver::agree(std::span<const TermId> values, TermId result, const Provenance& why) {
    return add_call(result, values, result, why, ConstraintKind::agree);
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
}

void Solver::bind(VarId root, TermId t, std::uint32_t reason) {
    auto& v = store_.var(root);
    v.binding = t;
    v.reason = reason;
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
                pairs_.push_back({.a = flat_binding(r), .b = other, .owner = r});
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
        for (std::size_t i = xs.size(); i-- > 0;) {
            pairs_.push_back({.a = xs[i], .b = ys[i], .owner = owner});
        }
    }
}

void Solver::flows(TermId a, TermId b, std::uint32_t reason) {
    if (store_.term(store_.shallow(b)).kind == TermKind::var || shares_shape(a, b)) {
        unify(a, b, reason);
    }
    // Otherwise a check only: a value never rewrites the declared type it
    // flows into, and a slot's type is never guessed from a value's.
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
        bool moved = false;
        std::vector<std::uint32_t> still;
        const auto pass = std::move(waiting_);
        waiting_.clear();
        for (const auto i : pass) {
            if (exhausted_) {
                break;
            }
            if (try_waiting(i)) {
                moved = true;
            } else {
                still.push_back(i);
            }
        }
        // A flow decided as a check only is retried while classes grow: it
        // unifies once its sides share a shape, whenever that happens.
        // Budget exhaustion clears the live queues, so filter a detached pass.
        auto checks = std::move(checks_);
        std::erase_if(checks, [&](std::uint32_t i) {
            if (!step() || !shares_shape(log_[i].a, log_[i].b)) {
                return false;
            }
            unify(log_[i].a, log_[i].b, i);
            moved = true;
            return true;
        });
        if (exhausted_) {
            break;
        }
        checks_ = std::move(checks);
        // Decisions may queue more constraints: keep them after the rest.
        still.insert(still.end(), waiting_.begin(), waiting_.end());
        waiting_ = std::move(still);
        if (moved || !equalities_.empty()) {
            continue;
        }
        if (final_ && !generic_reads_) {
            generic_reads_ = true;
            continue;
        }
        // Stuck: a value flowing into a still-unknown slot gives it its type.
        // Every such flow is chosen before any is forced: two values flowing
        // into one slot meet in it, neither wins by being first.
        std::vector<std::uint32_t> forced;
        std::erase_if(waiting_, [&](std::uint32_t i) {
            const auto& c = log_[i];
            if (c.kind != ConstraintKind::flows ||
                store_.term(store_.shallow(c.b)).kind != TermKind::var) {
                return false;
            }
            forced.push_back(i);
            return true;
        });
        for (const auto i : forced) {
            unify(log_[i].a, log_[i].b, i);
        }
        if (forced.empty()) {
            break;
        }
    }
}

void Solver::finish() {
    final_ = true;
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
        // A variable side waits: an unknown slot takes the value's type when
        // the solver is stuck (solve()); an unknown value is never typed from
        // its slot, but is checked once something else gives it a shape.
        if (store_.term(sb).kind == TermKind::var || store_.term(sa).kind == TermKind::var) {
            return false;
        }
        if (shares_shape(c.a, c.b)) {
            unify(c.a, c.b, index);
        } else {
            checks_.push_back(index);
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
        return decide_call(c, index);
    case ConstraintKind::agree:
        return decide_agree(c, index);
    case ConstraintKind::narrow:
        return decide_narrow(c, index);
    }
    return true;
}

} // namespace ulsp::analysis::types
