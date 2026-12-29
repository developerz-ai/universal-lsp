// Which waiting constraint is tried when (solver.hpp).
//
// A decision that waits parks its constraint on what could change its
// answer: every variable its terms reach, bound or not (a binding is
// flattened or poisoned, a root is linked under another), every class it
// searched and the member it looked for there (or a table's field), and the
// end of the file (finish(), then generic reads), which wakes them all. A
// change wakes what watches it, and only that: a new member its readers, not
// every read of its class. A member read or write waits on its receiver's
// shape alone, never on what a `C<A, B>` receiver's arguments are.
//
// The order is the one retrying every waiting constraint in every pass would
// give: a pass tries the ready constraints in log order; one woken ahead of
// the pass's cursor is tried in it, one woken behind it, or added during it,
// in the next. A constraint that is not woken would have waited again, with
// nothing done; it costs nothing now instead of a step per pass.
#include "analysis/types/solver.hpp"

#include <algorithm>

namespace ulsp::analysis::types {

using State = Wakeup::State;

std::uint32_t Solver::add(Constraint constraint) {
    const auto index = static_cast<std::uint32_t>(log_.size());
    const auto kind = constraint.kind;
    log_.push_back(constraint);
    wakeup_.state.push_back(State::done);
    wakeup_.parks.push_back(0);
    doubts_.told.push_back(kNoId);
    if (exhausted_) {
        return index;
    }
    if (kind == ConstraintKind::equal) {
        equalities_.push_back(index);
        return index;
    }
    wakeup_.state[index] = State::ready;
    wakeup_.ready.push(index);
    wakeup_.unlowered.push_back(index);
    if (kind == ConstraintKind::flows) {
        wakeup_.open_flows.push_back(index);
    }
    return index;
}

ClassInfo& Solver::klass(Sym name) {
    class_changed(name);
    return classes_[name];
}

bool Solver::waiting(std::uint32_t index) const {
    return wakeup_.state[index] == State::ready || wakeup_.state[index] == State::parked;
}

std::vector<std::uint32_t> Solver::undecided() const {
    std::vector<std::uint32_t> out;
    if (exhausted_) {
        return out;
    }
    for (std::uint32_t i = 0; i < log_.size(); ++i) {
        if (waiting(i)) {
            out.push_back(i);
        }
    }
    return out;
}

bool Solver::run_pass() {
    // A constraint added during the pass is first tried in the next one.
    const auto end = static_cast<std::uint32_t>(log_.size());
    std::vector<std::uint32_t> later;
    bool moved = false;
    std::uint32_t next = 0; // the smallest index this pass may still try
    while (!wakeup_.ready.empty() && !exhausted_) {
        const auto i = wakeup_.ready.top();
        wakeup_.ready.pop();
        if (wakeup_.state[i] != State::ready) {
            continue; // forced while it was queued
        }
        if (i < next || i >= end) {
            later.push_back(i);
            continue;
        }
        next = i + 1;
        wakeup_.touched_classes.clear();
        wakeup_.touched_members.clear();
        wakeup_.touched_fields.clear();
        wakeup_.touched_terms.clear();
        if (!try_waiting(i)) {
            park(i);
            continue;
        }
        if (wakeup_.state[i] == State::ready) {
            wakeup_.state[i] = State::done;
        }
        moved = true;
    }
    if (!exhausted_) {
        for (const auto i : later) {
            wakeup_.ready.push(i);
        }
    }
    return moved;
}

bool Solver::run_checks() {
    std::vector<Wakeup::Ranked> later;
    bool moved = false;
    std::uint32_t next = 0;
    while (!wakeup_.ready_checks.empty() && !exhausted_) {
        const auto [order, i] = wakeup_.ready_checks.top();
        wakeup_.ready_checks.pop();
        if (wakeup_.state[i] != State::check_ready) {
            continue;
        }
        if (order < next) {
            later.emplace_back(order, i); // woken behind the cursor
            continue;
        }
        next = order + 1;
        if (!step()) {
            break;
        }
        if (!shares_shape(log_[i].a, log_[i].b)) {
            park_check(i);
            continue;
        }
        wakeup_.state[i] = State::done;
        unify(log_[i].a, log_[i].b, i);
        moved = true;
    }
    if (!exhausted_) {
        for (const auto& r : later) {
            wakeup_.ready_checks.push(r);
        }
    }
    return moved;
}

std::vector<std::uint32_t> Solver::forced_flows() {
    // Every such flow is chosen before any is forced: two values flowing
    // into one slot meet in it, neither wins by being first.
    std::vector<std::uint32_t> forced;
    for (const auto i : wakeup_.open_flows) {
        if (waiting(i) && store_.term(store_.shallow(log_[i].b)).kind == TermKind::var) {
            wakeup_.state[i] = State::done;
            forced.push_back(i);
        }
    }
    wakeup_.open_flows.clear(); // forced, decided, or a slot with a shape: never forced again
    return forced;
}

void Solver::make_check(std::uint32_t index) {
    wakeup_.state[index] = State::check_ready;
    const auto order = wakeup_.checks_made++;
    wakeup_.check_order.emplace(index, order);
    wakeup_.ready_checks.emplace(order, index);
}

void Solver::park_check(std::uint32_t index) {
    // A side's shapes are its root's binding, or a poisoned root's shapes.
    wakeup_.state[index] = State::check_parked;
    const auto park = ++wakeup_.parks[index];
    for (const auto t : {log_[index].a, log_[index].b}) {
        if (const Term& term = store_.term(t); term.kind == TermKind::var) {
            wakeup_.var_watch[store_.find(term.name)].emplace_back(index, park);
        }
    }
}

void Solver::park(std::uint32_t index) {
    wakeup_.state[index] = State::parked;
    const auto park = ++wakeup_.parks[index];
    const auto& c = log_[index];
    if (const auto it = signatures_.find(index); it != signatures_.end()) {
        watch_term(store_.args(it->second).back(), index); // the result alone decides it
        return;
    }
    if (c.kind == ConstraintKind::member_read || c.kind == ConstraintKind::member_write) {
        watch_term(c.a, index, true); // decided by subject(c.a) alone
    } else {
        watch_term(c.a, index);
        watch_term(c.b, index);
    }
    for (std::uint32_t k = 0; k < c.count; ++k) {
        watch_term(call_args_[c.first + k], index);
    }
    for (const auto t : wakeup_.touched_terms) {
        watch_term(t, index);
    }
    for (const auto k : wakeup_.touched_classes) {
        wakeup_.class_watch[k].emplace_back(index, park);
    }
    for (const auto m : wakeup_.touched_members) {
        wakeup_.member_watch[m].emplace_back(index, park);
    }
    for (const auto f : wakeup_.touched_fields) {
        wakeup_.field_watch[f].emplace_back(index, park);
    }
}

void Solver::watch_term(TermId t, std::uint32_t index, bool shape_only) {
    const auto park = wakeup_.parks[index];
    wakeup_.watch_stack.clear();
    wakeup_.watch_seen.clear();
    wakeup_.watch_stack.push_back(t);
    while (!wakeup_.watch_stack.empty() && step()) {
        const auto cur = wakeup_.watch_stack.back();
        wakeup_.watch_stack.pop_back();
        if (!wakeup_.watch_seen.insert(cur).second) {
            continue;
        }
        const Term& term = store_.term(cur);
        if (term.kind == TermKind::var) {
            const auto root = store_.find(term.name);
            auto& watchers = wakeup_.var_watch[root];
            if (watchers.empty() || watchers.back() != std::pair{index, park}) {
                watchers.emplace_back(index, park);
            }
            if (const auto b = store_.var(root).binding; b != kNoId) {
                wakeup_.watch_stack.push_back(b);
            }
            continue;
        }
        if (shape_only && term.kind != TermKind::union_) {
            continue;
        }
        for (const auto a : store_.args(cur)) {
            wakeup_.watch_stack.push_back(a);
        }
    }
}

void Solver::wake(Wakeup::Watchers& watchers) {
    for (const auto& [index, park] : watchers) {
        if (wakeup_.parks[index] != park) {
            continue; // parked again since, on what it watches now
        }
        if (wakeup_.state[index] == State::parked) {
            wakeup_.state[index] = State::ready;
            wakeup_.ready.push(index);
        } else if (wakeup_.state[index] == State::check_parked) {
            wakeup_.state[index] = State::check_ready;
            wakeup_.ready_checks.emplace(wakeup_.check_order.at(index), index);
        }
    }
    watchers.clear();
}

namespace {

std::uint64_t slot(std::uint32_t owner, Sym member) {
    return (std::uint64_t{owner} << 32U) | member;
}

/// What watches `key`, no longer watching it.
template <typename Key>
std::vector<std::pair<std::uint32_t, std::uint32_t>>
take(FlatMap<Key, std::vector<std::pair<std::uint32_t, std::uint32_t>>>& watches, Key key) {
    const auto it = watches.find(key);
    if (it == watches.end()) {
        return {};
    }
    auto out = std::move(it->second);
    watches.erase(it);
    return out;
}

} // namespace

void Solver::changed(VarId root) {
    if (!wakeup_.var_watch.empty()) {
        auto watchers = take(wakeup_.var_watch, root);
        wake(watchers);
    }
}

void Solver::class_changed(Sym klass) {
    auto watchers = take(wakeup_.class_watch, klass);
    wake(watchers);
}

void Solver::member_added(Sym klass, Sym member) {
    auto watchers = take(wakeup_.member_watch, slot(klass, member));
    wake(watchers);
}

void Solver::field_added(std::uint32_t table, Sym member) {
    auto watchers = take(wakeup_.field_watch, slot(table, member));
    wake(watchers);
}

void Solver::searched_class(Sym klass, Sym member) {
    wakeup_.touched_classes.push_back(klass); // its bases, table or self type may change
    wakeup_.touched_members.push_back(slot(klass, member));
}

void Solver::searched_table(std::uint32_t table, Sym member) {
    wakeup_.touched_fields.push_back(slot(table, member));
}

void Solver::wake_parked() {
    for (std::uint32_t i = 0; i < wakeup_.state.size(); ++i) {
        if (wakeup_.state[i] == State::parked) {
            wakeup_.state[i] = State::ready;
            wakeup_.ready.push(i);
        }
    }
}

void Solver::drop_queues() {
    equalities_.clear();
    wakeup_.ready = {};
    wakeup_.ready_checks = {};
    wakeup_.var_watch.clear();
    wakeup_.class_watch.clear();
    wakeup_.member_watch.clear();
    wakeup_.field_watch.clear();
    wakeup_.open_flows.clear();
    wakeup_.unlowered.clear();
    wakeup_.lowered.clear();
}

void Solver::lower_waiting_levels() {
    // A constraint lowered at level L reaches no variable deeper than L:
    // a binding lowers what it brings to its variable's level (scan), and a
    // link keeps the shallower. It is lowered again only at a shallower level.
    auto todo = std::move(wakeup_.unlowered);
    wakeup_.unlowered.clear();
    for (auto l = wakeup_.lowered.size(); l > level_ + 1U;) {
        --l;
        todo.insert(todo.end(), wakeup_.lowered[l].begin(), wakeup_.lowered[l].end());
        wakeup_.lowered[l].clear();
    }
    if (wakeup_.lowered.size() <= level_) {
        wakeup_.lowered.resize(level_ + 1U);
    }
    for (const auto i : todo) {
        if (!waiting(i)) {
            continue;
        }
        const auto& c = log_[i];
        (void)scan(c.a, level_, kNoId);
        (void)scan(c.b, level_, kNoId);
        for (std::uint32_t k = 0; k < c.count; ++k) {
            (void)scan(call_args_[c.first + k], level_, kNoId);
        }
        if (exhausted_) {
            return; // step() dropped the queues, `lowered` with them
        }
        wakeup_.lowered[level_].push_back(i);
    }
}

} // namespace ulsp::analysis::types
