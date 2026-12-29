// What a conflict does to the solver's classes.
//
// A conflict never drops an equation: unification is a congruence closure,
// and every equation links the classes it equates whatever failed before it.
// A class that meets two shapes, `unknown`, or itself (the occurs check) is
// poisoned: its binding becomes `unknown` for every reader, and `shapes_`
// keeps one term per shape the class met, so a later equation still
// decomposes against the term of its own shape. A binding is flattened (each
// constructor argument put behind a variable) before it is decomposed, so a
// clash below a constructor poisons that argument's class, not a whole term
// some other order would have kept.
// Which classes merge and which are poisoned is then a function of the
// constraint set, never of its order.
#include "analysis/types/solver.hpp"

#include <algorithm>
#include <span>
#include <tuple>
#include <utility>

namespace ulsp::analysis::types {

bool Solver::same_shape(TermId x, TermId y) const {
    const Term& a = store_.term(x);
    const Term& b = store_.term(y);
    if (a.kind != b.kind || a.count != b.count ||
        (a.kind != TermKind::function && a.name != b.name)) {
        return false;
    }
    switch (a.kind) {
    case TermKind::nominal:
    case TermKind::function:
        return true;
    case TermKind::record:
        return std::ranges::equal(store_.labels(x), store_.labels(y));
    case TermKind::unknown:
    case TermKind::var:
    case TermKind::prim:
    case TermKind::statics:
    case TermKind::table:
    case TermKind::union_:
    case TermKind::external:
    case TermKind::foreign:
        return false; // equal ones are the same hash-consed term
    }
    return false;
}

bool Solver::before(TermId x, TermId y) const {
    const Term& a = store_.term(x);
    const Term& b = store_.term(y);
    const auto key = [](TermId id, const Term& t) {
        const bool by_name = t.kind == TermKind::nominal || t.kind == TermKind::record;
        return std::tuple{t.kind, t.count,
                          by_name                        ? t.name
                          : t.kind == TermKind::function ? 0U
                                                         : id};
    };
    const auto ka = key(x, a);
    const auto kb = key(y, b);
    return ka != kb ? ka < kb
                    : a.kind == TermKind::record &&
                          std::ranges::lexicographical_compare(store_.labels(x), store_.labels(y));
}

std::span<const TermId> Solver::alike(std::span<const TermId> shapes, TermId t) const {
    const auto found =
        std::ranges::equal_range(shapes, t, [this](TermId x, TermId y) { return before(x, y); });
    return {found.begin(), found.end()};
}

TermId Solver::flatten(TermId t, std::uint32_t level, std::uint32_t reason) {
    const Term term = store_.term(t);
    if (term.kind != TermKind::nominal && term.kind != TermKind::function &&
        term.kind != TermKind::record) {
        return t;
    }
    const auto old = store_.args(t);
    std::vector<TermId> args(old.begin(), old.end());
    bool changed = false;
    for (auto& a : args) {
        if (store_.term(a).kind != TermKind::var && step()) {
            const auto fresh = store_.fresh_var(level);
            bind(store_.term(fresh).name, a, reason);
            a = fresh;
            changed = true;
        }
    }
    if (!changed) {
        return t;
    }
    if (term.kind == TermKind::nominal) {
        return store_.nominal(term.name, args);
    }
    if (term.kind == TermKind::function) {
        const auto result = args.back();
        args.pop_back();
        return store_.function(args, result, term.name);
    }
    const auto labels = store_.labels(t);
    const std::vector<Sym> ls(labels.begin(), labels.end());
    return store_.record(ls, args);
}

TermId Solver::flat_binding(VarId root) {
    auto& v = store_.var(root);
    const auto b = v.binding;
    const auto flat = flatten(b, v.level, v.reason);
    if (flat != b) {
        store_.var(root).binding = flat;
        changed(root);
    }
    return flat;
}

bool Solver::beside_none(TermId x, TermId y, VarId owner, std::uint32_t reason) {
    if (!builtins_.python_mro || owner == kNoId) {
        return false;
    }
    const auto root = store_.find(owner);
    const auto held = store_.var(root).binding;
    if (held != x && held != y) {
        return false; // an argument of what the variable holds
    }
    const auto given = held == x ? y : x;
    const auto had = parts(held);
    const auto more = parts(given);
    if (had.null_like.empty() && more.null_like.empty()) {
        return false;
    }
    if (had.rest.empty() && !more.rest.empty()) {
        const bool cycle = occurs_and_adjust(root, given);
        bind(root, given, reason);
        if (cycle) {
            infinite(root, given, reason);
        }
    } else if (had.rest.size() == 1 && more.rest.size() == 1) {
        pairs_.push_back({.a = had.rest.front(), .b = more.rest.front(), .owner = owner});
    } else {
        return more.rest.empty();
    }
    return true;
}

bool Solver::beside_self(TermId x, TermId y, VarId owner, std::uint32_t reason) {
    const auto plain = owner == kNoId ? kNoId : wider(x, y);
    if (plain == kNoId) {
        return false;
    }
    const auto root = store_.find(owner);
    const auto held = store_.var(root).binding;
    if (held == x || held == y) {
        bind(root, plain, reason);
    } else {
        auto had = parts(held); // `self`, or None
        if (had.null_like.empty() || had.rest.size() != 1 ||
            (had.rest.front() != x && had.rest.front() != y)) {
            return false; // an argument of what the variable holds
        }
        had.null_like.push_back(plain);
        bind(root, store_.union_of(had.null_like), reason);
    }
    widened_.push_back(root);
    return true;
}

void Solver::poison(VarId root, std::uint32_t reason) {
    if (root == kNoId) {
        return;
    }
    root = store_.find(root);
    const auto b = store_.var(root).binding;
    if (b != kNoId && b != store_.unknown()) {
        absorb(root, flat_binding(root), reason); // a poisoned class still decomposes
    }
    bind(root, store_.unknown(), reason);
}

void Solver::absorb(VarId root, TermId t, std::uint32_t reason) {
    root = store_.find(root);
    if (t == store_.unknown()) {
        return;
    }
    if (const auto met = alike(shapes_[root], t); !met.empty()) {
        if (met.front() != t) {
            const auto xs = store_.args(met.front());
            const auto ys = store_.args(t);
            for (std::size_t i = xs.size(); i-- > 0;) {
                pairs_.push_back({.a = xs[i], .b = ys[i], .owner = root});
            }
        }
        return;
    }
    const auto flat = flatten(t, store_.var(root).level, reason);
    auto& shapes = shapes_[root];
    shapes.insert(
        std::ranges::upper_bound(shapes, flat, [this](TermId x, TermId y) { return before(x, y); }),
        flat);
    changed(root); // a check reads the shapes
}

void Solver::join(VarId rx, VarId ry, std::uint32_t reason) {
    const auto unknown = store_.unknown();
    const auto bx = store_.var(rx).binding;
    const auto by = store_.var(ry).binding;
    if ((bx == kNoId) != (by == kNoId)) {
        const auto unbound = bx == kNoId ? rx : ry;
        const auto bound = bx == kNoId ? by : bx;
        if (bound != unknown && occurs_and_adjust(unbound, bound)) {
            link(rx, ry, reason);
            infinite(store_.find(rx), bound, reason);
            return;
        }
    }
    // The side with more shapes keeps them; the other's are met again, one by one.
    std::vector<TermId> kept;
    std::vector<TermId> moved;
    for (const auto r : {rx, ry}) {
        if (const auto it = shapes_.find(r); it != shapes_.end()) {
            if (it->second.size() > kept.size()) {
                kept.swap(it->second);
            }
            moved.insert(moved.end(), it->second.begin(), it->second.end());
            shapes_.erase(it);
        }
    }
    link(rx, ry, reason);
    const auto root = store_.find(rx);
    if (!kept.empty()) {
        shapes_[root] = std::move(kept);
    }
    if (bx != kNoId && by != kNoId) {
        if (bx != unknown && by != unknown) {
            const auto other = store_.var(root).binding == bx ? by : bx;
            const auto flat = flat_binding(root);
            pairs_.push_back({.a = flat, .b = other, .owner = root});
            // The merge itself can close a cycle, through either binding,
            // with no unbound variable bound on the way to catch it.
            for (const auto t : {flat, other}) {
                if (occurs_and_adjust(root, t)) {
                    infinite(root, t, reason);
                    break;
                }
            }
            return;
        }
        bind(root, unknown, reason);
        for (const auto b : {bx, by}) {
            if (b != unknown) {
                moved.push_back(b);
            }
        }
    }
    for (const auto t : moved) {
        if (!step()) {
            return;
        }
        absorb(root, t, reason);
    }
}

void Solver::infinite(VarId root, TermId t, std::uint32_t reason) {
    errors_.push_back({.kind = ErrorKind::infinite, .constraint = reason});
    poison_cycle(root, t, reason);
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

bool Solver::shares_shape(TermId a, TermId b) {
    // The shapes a side's class has met: its binding, or every shape a
    // poisoned class keeps. An unbound side or `unknown` has none.
    const auto shapes_of = [this](const TermId& t) -> std::span<const TermId> {
        if (store_.term(t).kind != TermKind::var) {
            return {&t, t == store_.unknown() ? 0U : 1U};
        }
        const auto root = store_.find(store_.term(t).name);
        const TermId& bound = store_.var(root).binding;
        if (bound == store_.unknown()) {
            const auto it = shapes_.find(root);
            return it == shapes_.end() ? std::span<const TermId>{} : it->second;
        }
        return {&bound, bound == kNoId ? 0U : 1U};
    };
    auto few = shapes_of(a);
    auto many = shapes_of(b);
    if (few.size() > many.size()) {
        std::swap(few, many);
    }
    return std::ranges::any_of(few, [&](TermId x) {
        return step() && !store_.args(x).empty() &&
               std::ranges::any_of(alike(many, x), [&](TermId y) { return same_shape(x, y); });
    });
}

} // namespace ulsp::analysis::types
