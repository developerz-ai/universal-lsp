#include "analysis/types/solver.hpp"

#include <algorithm>

namespace ulsp::analysis::types {
namespace {

bool same_shape(const TypeStore& s, TermId x, TermId y) {
    const Term& a = s.term(x);
    const Term& b = s.term(y);
    if (a.kind != b.kind || a.name != b.name || a.count != b.count) {
        return false;
    }
    switch (a.kind) {
    case TermKind::nominal:
    case TermKind::function:
        return true;
    case TermKind::record:
        return std::ranges::equal(s.labels(x), s.labels(y));
    case TermKind::unknown:
    case TermKind::var:
    case TermKind::prim:
    case TermKind::statics:
    case TermKind::table:
    case TermKind::union_:
    case TermKind::external:
        return false; // equal ones are the same hash-consed term
    }
    return false;
}

} // namespace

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
                               const Provenance& why) {
    const auto first = static_cast<std::uint32_t>(call_args_.size());
    call_args_.insert(call_args_.end(), args.begin(), args.end());
    return add({.kind = ConstraintKind::call,
                .a = callee,
                .b = result,
                .member = 0,
                .first = first,
                .count = static_cast<std::uint32_t>(args.size()),
                .why = why});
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

void Solver::poison(VarId root, std::uint32_t reason) {
    if (root == kNoId) {
        return;
    }
    root = store_.find(root);
    bind(root, store_.unknown(), reason);
}

bool Solver::occurs_and_adjust(VarId root, TermId t) {
    return scan(t, store_.var(root).level, root);
}

bool Solver::scan(TermId t, std::uint32_t level, VarId root) {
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

void Solver::poison_cycle(VarId root, TermId t, std::uint32_t reason) {
    // Every variable on a cycle through `root` becomes unknown, not just the
    // one whose binding closed it: which one that is depends on constraint
    // order, and the result must not.
    std::vector<VarId> reach;
    stack_.clear();
    seen_.clear();
    stack_.push_back(t);
    while (!stack_.empty() && step()) {
        const auto cur = stack_.back();
        stack_.pop_back();
        if (!seen_.insert(cur).second) {
            continue;
        }
        if (store_.term(cur).kind == TermKind::var) {
            const auto r = store_.find(store_.term(cur).name);
            if (r != root && std::ranges::find(reach, r) == reach.end()) {
                reach.push_back(r);
                if (store_.var(r).binding != kNoId) {
                    stack_.push_back(store_.var(r).binding);
                }
            }
            continue;
        }
        for (const auto a : store_.args(cur)) {
            stack_.push_back(a);
        }
    }
    std::vector<VarId> cycle{root};
    auto mentions = [&](TermId term) {
        std::vector<TermId> todo{term};
        while (!todo.empty() && step()) {
            const auto cur = todo.back();
            todo.pop_back();
            if (store_.term(cur).kind == TermKind::var) {
                if (std::ranges::find(cycle, store_.find(store_.term(cur).name)) != cycle.end()) {
                    return true;
                }
                continue;
            }
            for (const auto a : store_.args(cur)) {
                todo.push_back(a);
            }
        }
        return false;
    };
    for (bool grew = true; grew && !exhausted_;) {
        grew = false;
        for (const auto r : reach) {
            const auto b = store_.var(r).binding;
            if (b != kNoId && std::ranges::find(cycle, r) == cycle.end() && mentions(b)) {
                cycle.push_back(r);
                grew = true;
            }
        }
    }
    for (const auto r : cycle) {
        poison(r, reason);
    }
}

void Solver::unify(TermId a, TermId b, std::uint32_t reason) {
    pairs_.clear();
    pairs_.push_back({.a = a, .b = b, .owner = kNoId});
    auto root_of = [this](TermId t) {
        const Term& term = store_.term(t);
        return term.kind == TermKind::var ? store_.find(term.name) : kNoId;
    };
    auto infinite = [this, reason](VarId x, TermId t, VarId y) {
        errors_.push_back({.kind = ErrorKind::infinite, .constraint = reason});
        poison_cycle(x, t, reason);
        poison(y, reason);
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
            if (rx == ry) {
                continue;
            }
            const auto bx = store_.var(rx).binding;
            const auto by = store_.var(ry).binding;
            if (bx != kNoId && by != kNoId) {
                link(rx, ry, reason);
                pairs_.push_back({.a = bx, .b = by, .owner = store_.find(rx)});
            } else if (bx == kNoId && by == kNoId) {
                link(rx, ry, reason);
            } else {
                const auto unbound = bx == kNoId ? rx : ry;
                const auto bound = bx == kNoId ? by : bx;
                if (occurs_and_adjust(unbound, bound)) {
                    infinite(unbound, bound, unbound == rx ? ry : rx);
                } else {
                    link(rx, ry, reason);
                }
            }
            continue;
        }
        if (rx != kNoId || ry != kNoId) {
            const auto r = rx != kNoId ? rx : ry;
            const auto other = rx != kNoId ? y : x;
            if (const auto bound = store_.var(r).binding; bound != kNoId) {
                pairs_.push_back({.a = bound, .b = other, .owner = r});
            } else if (other != store_.unknown() && occurs_and_adjust(r, other)) {
                infinite(r, other, kNoId);
            } else {
                bind(r, other, reason); // unknown needs no occurs check
            }
            continue;
        }
        if (x == store_.unknown() || y == store_.unknown()) {
            poison(owner, reason); // unknown absorbs: never one side of a conflict
            continue;
        }
        if (!same_shape(store_, x, y)) {
            errors_.push_back({.kind = ErrorKind::mismatch, .constraint = reason});
            poison(owner, reason);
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
    const auto sa = store_.shallow(a);
    const auto sb = store_.shallow(b);
    if (store_.term(sb).kind == TermKind::var ||
        (store_.term(sa).kind != TermKind::var && same_shape(store_, sa, sb))) {
        unify(a, b, reason);
    }
    // Otherwise a check only: a value never rewrites the declared type it
    // flows into, and a slot's type is never guessed from a value's.
}

void Solver::solve() {
    zonked_.clear();
    while (!exhausted_) {
        while (!equalities_.empty() && !exhausted_) {
            const auto i = equalities_.back();
            equalities_.pop_back();
            unify(log_[i].a, log_[i].b, i);
        }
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
        if (exhausted_) {
            break;
        }
        // Decisions may queue more constraints: keep them after the rest.
        still.insert(still.end(), waiting_.begin(), waiting_.end());
        waiting_ = std::move(still);
        if (moved || !equalities_.empty()) {
            continue;
        }
        // Stuck: a value flowing into a still-unknown slot gives it its type.
        bool forced = false;
        std::erase_if(waiting_, [&](std::uint32_t i) {
            const auto& c = log_[i];
            if (c.kind != ConstraintKind::flows ||
                store_.term(store_.shallow(c.b)).kind != TermKind::var) {
                return false;
            }
            unify(c.a, c.b, i);
            forced = true;
            return true;
        });
        if (!forced) {
            break;
        }
    }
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
        flows(c.a, c.b, index);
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
    }
    return true;
}

} // namespace ulsp::analysis::types
