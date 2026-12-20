// Where each constraint of a Solver's log stands, and what a parked one waits
// on: the bookkeeping behind "a waiting constraint is retried only when what
// it waits on changes" (solver.hpp). Solver's own; the rules are wakeup.cpp's.
#ifndef ULSP_ANALYSIS_TYPES_WAKEUP_HPP
#define ULSP_ANALYSIS_TYPES_WAKEUP_HPP

#include "analysis/support/strings.hpp"
#include "analysis/types/term.hpp"

#include <cstdint>
#include <functional>
#include <queue>
#include <utility>
#include <vector>

namespace ulsp::analysis::types {

struct Wakeup {
    /// A check is a flow decided as a check only: it unifies once its sides
    /// share a shape. Parked: until something it watches changes.
    enum class State : std::uint8_t { done, ready, parked, check_ready, check_parked };
    /// (index, parking): a parked constraint, as a watch names it.
    using Watchers = std::vector<std::pair<std::uint32_t, std::uint32_t>>;
    /// (order, index): a ready check, as the queue ranks it.
    using Ranked = std::pair<std::uint32_t, std::uint32_t>;

    std::vector<State> state;
    /// Per constraint: times parked. A watch names its parking: one left
    /// behind by an earlier parking never wakes it.
    std::vector<std::uint32_t> parks;
    /// Per check: the order it became one in, which is the order checks are tried.
    FlatMap<std::uint32_t, std::uint32_t> check_order;
    std::uint32_t checks_made = 0;
    /// Ready constraints, smallest index first.
    std::priority_queue<std::uint32_t, std::vector<std::uint32_t>, std::greater<>> ready;
    /// Ready checks, first made first.
    std::priority_queue<Ranked, std::vector<Ranked>, std::greater<>> ready_checks;
    /// What parked constraints watch: a root, a class, a member, a field.
    FlatMap<VarId, Watchers> var_watch;
    FlatMap<Sym, Watchers> class_watch;
    FlatMap<std::uint64_t, Watchers> member_watch;
    FlatMap<std::uint64_t, Watchers> field_watch;
    /// What the decision being tried searched: what it waits on if it waits.
    std::vector<Sym> touched_classes;
    std::vector<std::uint64_t> touched_members;
    std::vector<std::uint64_t> touched_fields;
    std::vector<TermId> touched_terms;
    /// Waiting flows a stuck solve may still force: those whose slot was a
    /// variable when last looked at. A slot with a shape never loses it.
    std::vector<std::uint32_t> open_flows;
    /// Waiting constraints not lowered yet, and those lowered at each level.
    std::vector<std::uint32_t> unlowered;
    std::vector<std::vector<std::uint32_t>> lowered;
    std::vector<TermId> watch_stack; // scratch for watch_term
    FlatSet<TermId> watch_seen;
};

} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_TYPES_WAKEUP_HPP
