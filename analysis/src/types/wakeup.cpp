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

std::uint32_t Solver::add(Constraint constraint) {
    const auto index = static_cast<std::uint32_t>(log_.size());
    const auto kind = constraint.kind;
    log_.push_back(constraint);
    state_.push_back(State::done);
    parks_.push_back(0);
    if (exhausted_) {
        return index;
    }
    if (kind == ConstraintKind::equal) {
        equalities_.push_back(index);
        return index;
    }
    state_[index] = State::ready;
    ready_.push(index);
    unlowered_.push_back(index);
    if (kind == ConstraintKind::flows) {
        open_flows_.push_back(index);
    }
    return index;
}

ClassInfo& Solver::klass(Sym name) {
    class_changed(name);
    return classes_[name];
}

bool Solver::waiting(std::uint32_t index) const {
    return state_[index] == State::ready || state_[index] == State::parked;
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
    while (!ready_.empty() && !exhausted_) {
        const auto i = ready_.top();
        ready_.pop();
        if (state_[i] != State::ready) {
            continue; // forced while it was queued
        }
        if (i < next || i >= end) {
            later.push_back(i);
            continue;
        }
        next = i + 1;
        touched_classes_.clear();
        touched_members_.clear();
        touched_fields_.clear();
        touched_terms_.clear();
        if (!try_waiting(i)) {
            park(i);
            continue;
        }
        if (state_[i] == State::ready) {
            state_[i] = State::done;
        }
        moved = true;
    }
    if (!exhausted_) {
        for (const auto i : later) {
            ready_.push(i);
        }
    }
    return moved;
}

bool Solver::run_checks() {
    std::vector<Ranked> later;
    bool moved = false;
    std::uint32_t next = 0;
    while (!ready_checks_.empty() && !exhausted_) {
        const auto [order, i] = ready_checks_.top();
        ready_checks_.pop();
        if (state_[i] != State::check_ready) {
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
        state_[i] = State::done;
        unify(log_[i].a, log_[i].b, i);
        moved = true;
    }
    if (!exhausted_) {
        for (const auto& r : later) {
            ready_checks_.push(r);
        }
    }
    return moved;
}

std::vector<std::uint32_t> Solver::forced_flows() {
    // Every such flow is chosen before any is forced: two values flowing
    // into one slot meet in it, neither wins by being first.
    std::vector<std::uint32_t> forced;
    for (const auto i : open_flows_) {
        if (waiting(i) && store_.term(store_.shallow(log_[i].b)).kind == TermKind::var) {
            state_[i] = State::done;
            forced.push_back(i);
        }
    }
    open_flows_.clear(); // forced, decided, or a slot with a shape: never forced again
    return forced;
}

void Solver::make_check(std::uint32_t index) {
    state_[index] = State::check_ready;
    const auto order = checks_made_++;
    check_order_.emplace(index, order);
    ready_checks_.emplace(order, index);
}

void Solver::park_check(std::uint32_t index) {
    // A side's shapes are its root's binding, or a poisoned root's shapes.
    state_[index] = State::check_parked;
    const auto park = ++parks_[index];
    for (const auto t : {log_[index].a, log_[index].b}) {
        if (const Term& term = store_.term(t); term.kind == TermKind::var) {
            var_watch_[store_.find(term.name)].emplace_back(index, park);
        }
    }
}

void Solver::park(std::uint32_t index) {
    state_[index] = State::parked;
    const auto park = ++parks_[index];
    const auto& c = log_[index];
    if (c.kind == ConstraintKind::member_read || c.kind == ConstraintKind::member_write) {
        watch_term(c.a, index, true); // decided by subject(c.a) alone
    } else {
        watch_term(c.a, index);
        watch_term(c.b, index);
    }
    for (std::uint32_t k = 0; k < c.count; ++k) {
        watch_term(call_args_[c.first + k], index);
    }
    if (const auto it = signatures_.find(index); it != signatures_.end()) {
        watch_term(it->second, index);
    }
    for (const auto t : touched_terms_) {
        watch_term(t, index);
    }
    for (const auto k : touched_classes_) {
        class_watch_[k].emplace_back(index, park);
    }
    for (const auto m : touched_members_) {
        member_watch_[m].emplace_back(index, park);
    }
    for (const auto f : touched_fields_) {
        field_watch_[f].emplace_back(index, park);
    }
}

void Solver::watch_term(TermId t, std::uint32_t index, bool shape_only) {
    const auto park = parks_[index];
    watch_stack_.clear();
    watch_seen_.clear();
    watch_stack_.push_back(t);
    while (!watch_stack_.empty() && step()) {
        const auto cur = watch_stack_.back();
        watch_stack_.pop_back();
        if (!watch_seen_.insert(cur).second) {
            continue;
        }
        const Term& term = store_.term(cur);
        if (term.kind == TermKind::var) {
            const auto root = store_.find(term.name);
            auto& watchers = var_watch_[root];
            if (watchers.empty() || watchers.back() != std::pair{index, park}) {
                watchers.emplace_back(index, park);
            }
            if (const auto b = store_.var(root).binding; b != kNoId) {
                watch_stack_.push_back(b);
            }
            continue;
        }
        if (shape_only && term.kind != TermKind::union_) {
            continue;
        }
        for (const auto a : store_.args(cur)) {
            watch_stack_.push_back(a);
        }
    }
}

void Solver::wake(Watchers& watchers) {
    for (const auto [index, park] : watchers) {
        if (parks_[index] != park) {
            continue; // parked again since, on what it watches now
        }
        if (state_[index] == State::parked) {
            state_[index] = State::ready;
            ready_.push(index);
        } else if (state_[index] == State::check_parked) {
            state_[index] = State::check_ready;
            ready_checks_.emplace(check_order_.at(index), index);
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
    if (!var_watch_.empty()) {
        auto watchers = take(var_watch_, root);
        wake(watchers);
    }
}

void Solver::class_changed(Sym klass) {
    auto watchers = take(class_watch_, klass);
    wake(watchers);
}

void Solver::member_added(Sym klass, Sym member) {
    auto watchers = take(member_watch_, slot(klass, member));
    wake(watchers);
}

void Solver::field_added(std::uint32_t table, Sym member) {
    auto watchers = take(field_watch_, slot(table, member));
    wake(watchers);
}

void Solver::searched_class(Sym klass, Sym member) {
    touched_classes_.push_back(klass); // its bases, table or self type may change
    touched_members_.push_back(slot(klass, member));
}

void Solver::searched_table(std::uint32_t table, Sym member) {
    touched_fields_.push_back(slot(table, member));
}

void Solver::wake_parked() {
    for (std::uint32_t i = 0; i < state_.size(); ++i) {
        if (state_[i] == State::parked) {
            state_[i] = State::ready;
            ready_.push(i);
        }
    }
}

void Solver::drop_queues() {
    equalities_.clear();
    ready_ = {};
    ready_checks_ = {};
    var_watch_.clear();
    class_watch_.clear();
    member_watch_.clear();
    field_watch_.clear();
    open_flows_.clear();
    unlowered_.clear();
    lowered_.clear();
}

void Solver::lower_waiting_levels() {
    // A constraint lowered at level L reaches no variable deeper than L:
    // a binding lowers what it brings to its variable's level (scan), and a
    // link keeps the shallower. It is lowered again only at a shallower level.
    auto todo = std::move(unlowered_);
    unlowered_.clear();
    for (auto l = lowered_.size(); l > level_ + 1U;) {
        --l;
        todo.insert(todo.end(), lowered_[l].begin(), lowered_[l].end());
        lowered_[l].clear();
    }
    if (lowered_.size() <= level_) {
        lowered_.resize(level_ + 1U);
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
        lowered_[level_].push_back(i);
    }
}

} // namespace ulsp::analysis::types
