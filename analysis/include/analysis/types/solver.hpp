// The Tier 3 solver: worklist unification over a TypeStore.
//
// - The occurs check is mandatory (CLAUDE.md preventive rule): `T = List<T>`
//   is an `infinite` error and T becomes unknown; the solver never recurses
//   on a term, it walks explicit stacks, so no input can overflow the stack.
// - Every unit of work spends one step of a per-file budget. An exhausted
//   budget stops the solver and makes every answer unknown: a pathological
//   file degrades, it never hangs the worker.
// - A conflict makes the classes involved unknown (the absorbing term) but
//   drops no equation: a poisoned class keeps the shapes it met and still
//   links what they equate (conflicts.cpp), so which classes merge and which
//   are unknown does not depend on which constraint came first.
// - Member, call, await and element constraints wait until their subject has
//   a shape; equalities are drained first, then the waiting constraints, in
//   passes, until nothing moves. What still waits at the end is unknown.
// - A waiting constraint is retried only when what it waits on changes
//   (wakeup.cpp): a variable its terms reach, a class or table it searched,
//   or the end of the file. Never on every solve: each function solves once,
//   and a read that waits until the end of the file would be retried by every
//   function after it. A woken constraint is tried in the pass it would have
//   been tried in had every waiting one been retried: same results, same order.
#ifndef ULSP_ANALYSIS_TYPES_SOLVER_HPP
#define ULSP_ANALYSIS_TYPES_SOLVER_HPP

#include "analysis/types/constraint.hpp"
#include "analysis/types/term.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <queue>
#include <utility>
#include <vector>

namespace ulsp::analysis::types {

/// Steps one file may spend: unifications, occurs-check visits,
/// instantiation copies, waiting-constraint retries.
inline constexpr std::uint64_t kDefaultBudget = 2'000'000;

/// A generalized type: `body` with `quantified` roots replaced afresh at
/// every use.
struct Scheme {
    TermId body = 0;
    std::vector<VarId> quantified;
};

/// A nominal class the file declares (a TS class, a Lua metatable class).
struct ClassInfo {
    /// Instance members, each a level-0 variable.
    FlatMap<Sym, TermId> members;
    FlatMap<Sym, TermId> statics;
    /// Base class names as the file spells them; searched depth-first,
    /// at most kMaxBaseDepth deep.
    std::vector<Sym> bases;
    /// Each base as applied (`Holder<boolean>`, over this class's
    /// parameters), or kNoId when it takes no arguments.
    std::vector<TermId> base_types;
    /// Lua: the class table, whose fields are the shared methods.
    TermId table = kNoId;
    /// Ruby: the class it inherits `new` from, when this file declares it.
    Sym superclass = kNoId;
    /// Ruby: it inherits from a class of another file, whose `new` may be its own.
    bool superclass_elsewhere = false;
    /// Ruby: it inherits from what a constant holds (`class Child < Alias`):
    /// which class, and whose `new`, is not known while the class is read.
    bool superclass_unknown = false;
    /// Ruby: its body hands a class or module to a call the rules do not
    /// describe (`extend Factory`), or to an ancestor call in `class << self`:
    /// the class itself may have that one's `new`. The resolver says.
    bool singleton_elsewhere = false;
    /// Python: what makes its instances, when they are not made the usual way.
    Sym metaclass = kNoId;
    /// Type parameters, in order: a member read through `C<A, B>` sees them
    /// replaced by A and B. Unknown for a bounded one.
    std::vector<TermId> params;
};

inline constexpr int kMaxBaseDepth = 8;

/// What the waiting constraints need to know about the language.
struct Builtins {
    /// The array nominal (`Array` in TS): `element` reads its argument.
    Sym array = kNoId;
    /// The promise nominal (`Promise` in TS): `await_` reads its argument.
    Sym promise = kNoId;
    /// `null`, `undefined`, `nil`: dropped from a union before a member read.
    std::vector<TermId> nullish;
    /// JavaScript recursively unwraps promises and accepts plain values.
    bool javascript_await = false;
    bool python_mro = false;
    /// `a?.b` is null too whatever `a` is (C#, Kotlin): the language types
    /// it so. Elsewhere only where `a` may be null (TypeScript, PHP).
    bool safe_calls_nullable = false;
    Sym then = kNoId;
    /// A member the file does not show is looked for in other files.
    bool open_classes = false;
    /// The arguments pick between a member and the standard scope function
    /// of that name (Kotlin `a.apply { }`), and a read does not compare them.
    bool overloads = false;
    /// The method that makes an instance of a class (Ruby `new`), or kNoId.
    Sym constructor = kNoId;
};

class Solver {
public:
    Solver(TypeStore& store, std::uint64_t budget, Builtins builtins = {});

    TypeStore& store() noexcept { return store_; }

    /// What a read of one of its members is a read of: the one member of a
    /// union that is not null-like, `t` itself when it is no union.
    TermId subject(TermId t);

    /// Queues a constraint; returns its index in the log.
    std::uint32_t add(Constraint constraint);
    /// Queues a call: `result` = `callee(args...)`; with `construct`,
    /// `result` = `new callee<args...>()`, the args being type arguments.
    std::uint32_t add_call(TermId callee, std::span<const TermId> args, TermId result,
                           const Provenance& why, ConstraintKind kind = ConstraintKind::call);

    /// What a member read gives when the type it is read of has no such
    /// member: `type`, or with `called` a function that returns it.
    struct Otherwise {
        TermId type = kNoId;
        bool called = false;
    };

    /// Queues `out` = the member `member` of `object`.
    std::uint32_t add_read(TermId object, Sym member, TermId out, const Provenance& why,
                           Otherwise otherwise);
    std::uint32_t add_read(TermId object, Sym member, TermId out, const Provenance& why);

    /// Queues `result` = the one type all of `values` have.
    std::uint32_t agree(std::span<const TermId> values, TermId result, const Provenance& why);
    /// A `narrow` constraint; `value` is read by Narrow::through and the
    /// `after_` ones only.
    std::uint32_t narrow(TermId from, Narrow part, TermId result, const Provenance& why,
                         TermId value = kNoId);

    /// The class `name` itself, not in this file: its members are its own.
    TermId foreign_class(Sym name);

    /// A call through a receiver: a result that is `self` is that receiver.
    void called_on(std::uint32_t call, TermId receiver) { receivers_.emplace(call, receiver); }

    /// What is read from now on is read in `klass` too, until leave_class():
    /// the extensions it declares are seen there.
    void enter_class(Sym klass);
    void leave_class();
    /// The same for a function's body: a local extension is seen there only.
    void enter_function();

    void leave_function() { leave_class(); }

    /// `fun Repo.find()` inside a function: where it is seen, which of the
    /// two a call means is not told; unknown.
    void local_extension(Sym klass, Sym member);

    /// The variable that is the type of the extension `member` of `klass`
    /// declared in the class around here, or in none.
    TermId extension(Sym klass, Sym member);

    /// Some type has an extension of this name: whether a member is meant is
    /// known only once all are.
    void extended(Sym member) { extended_.insert(member); }

    /// One of them takes null (Kotlin `fun Store?.size()`): on a receiver that
    /// may be null it is called, not the member, and on one that may not the
    /// member. Which the receiver is, a fact persisted without null cannot say.
    void extends_null(Sym member) { extended_for_null_.insert(member); }

    bool extended_for_null(Sym member) const { return extended_for_null_.contains(member); }

    /// The type `self` has in `klass`'s own methods: an instance of it or of
    /// a class below it, so what a method returning it gives is its receiver.
    Sym self_type(Sym klass);

    /// The class a `self` type stands for; any other name is itself.
    Sym real(Sym name) const {
        if (self_types_.empty()) {
            return name; // a language without `self_name`
        }
        const auto it = self_types_.find(name);
        return it == self_types_.end() ? name : it->second;
    }

    bool is_self(Sym name) const { return self_types_.contains(name); }

    /// Resolve bindings already equated during a walk without deciding member
    /// reads or calls before the rest of the class declarations are known.
    void solve_equalities();
    /// Solves everything queued, in passes, until nothing moves.
    void solve();
    /// The last solve, once every constraint is generated: member reads
    /// through a generic class's type arguments are decided only now, when
    /// nothing else moves, so the member's type they copy is complete.
    void finish();

    // Let-generalization.
    std::uint32_t level() const noexcept { return level_; }

    void enter() noexcept { ++level_; }

    void leave() noexcept { --level_; }

    /// Solves, then quantifies the unbound variables of `type` deeper than
    /// the current level that no waiting constraint still mentions.
    Scheme generalize(TermId type);
    TermId instantiate(const Scheme& scheme);
    TermId method(std::span<const TermId> params, TermId result,
                  std::span<const TermId> type_params);

    /// A class the file declares, created on first use. What waits on the
    /// class is retried at the next solve: change it through this reference
    /// before then, never keep it across a solve.
    ClassInfo& klass(Sym name);

    bool is_class(Sym name) const { return classes_.contains(name); }

    const ClassInfo* find_class(Sym name) const;

    /// A new Lua table identity.
    TermId new_table();

    const FlatMap<Sym, TermId>& table_fields(std::uint32_t table) const { return tables_[table]; }

    /// `t` with every bound variable replaced, deeply; unknown past a depth
    /// of 64 and for everything once the budget is exhausted.
    TermId zonk(TermId t);

    bool exhausted() const noexcept { return exhausted_; }

    /// Spends one step for work done outside the solver (the constraint
    /// generator's tree walk); false once the budget is exhausted.
    bool spend() { return step(); }

    std::uint64_t steps() const noexcept { return steps_; }

    /// Local extensions looked at by member reads: one per receiver class
    /// searched in each enclosing function, never one per declared extension.
    std::uint64_t local_extension_checks() const noexcept { return local_extension_checks_; }

    const std::vector<Constraint>& log() const noexcept { return log_; }

    const std::vector<TypeError>& errors() const noexcept { return errors_; }

    /// The constraints still waiting after solve(), in log order: a member
    /// read whose member no class gave, a call whose callee has no shape.
    std::vector<std::uint32_t> undecided() const;

    /// The class declaring `member` for a `klass` receiver (its bases
    /// searched; statics are not inherited), or kNoId.
    Sym member_owner(Sym klass, Sym member, bool statics);

    /// `t` resolved, with null-like members dropped from a union.
    /// The members of a union that are null-like, or that are not.
    struct Parts {
        std::vector<TermId> null_like;
        std::vector<TermId> rest;
        /// A member has no shape yet.
        bool open = false;
    };

    Parts parts(TermId t);
    bool null_like(TermId t) const;
    bool never(TermId t) const;
    bool null_like_or_never(TermId t) const;
    /// The members of `p` that may be null or false.
    std::vector<TermId> absent_part(const Parts& p) const;
    /// Whether a member of `p` may be false as a condition reads it.
    bool may_be_falsy(const Parts& p) const;

    /// The constraints that shaped `t`'s variable, nearest first, at most `limit`.
    std::vector<std::uint32_t> explain(TermId t, std::size_t limit = 8) const;

private:
    struct Pair {
        TermId a;
        TermId b;
        /// The variable whose binding this pair came from: a conflict below
        /// makes it unknown.
        VarId owner;
    };

    bool step();
    void unify(TermId a, TermId b, std::uint32_t reason);
    void flows(TermId a, TermId b, std::uint32_t reason);
    // conflicts.cpp
    bool same_shape(TermId x, TermId y) const;
    /// `t` with each non-variable constructor argument behind a fresh
    /// variable: a clash below the constructor poisons that argument's class.
    TermId flatten(TermId t, std::uint32_t level, std::uint32_t reason);
    /// Flattens `root`'s binding in place, before it is decomposed.
    TermId flat_binding(VarId root);
    /// Links two roots; a poisoned side's shapes move to the survivor.
    void join(VarId rx, VarId ry, std::uint32_t reason);
    /// Poisoned `root` meets `t`: decomposed against the shape it has, or
    /// kept as a new one.
    void absorb(VarId root, TermId t, std::uint32_t reason);
    void infinite(VarId root, TermId t, std::uint32_t reason);
    /// Whether some shape `a`'s class met is one `b`'s class met, and has
    /// arguments to unify. Two plain `Store`s stay apart: a slot that is later
    /// in conflict (an overload's result) says nothing of the field it was read of.
    bool shares_shape(TermId a, TermId b);
    bool occurs_and_adjust(VarId root, TermId t);
    /// Walks `t`: lowers every unbound variable to at most `level`, and says
    /// whether `root` occurs in it.
    bool scan(TermId t, std::uint32_t level, VarId root);
    void bind(VarId root, TermId t, std::uint32_t reason);
    void poison(VarId root, std::uint32_t reason);
    /// The occurs check failed for `root` in `t`: every variable on the cycle
    /// becomes unknown.
    void poison_cycle(VarId root, TermId t, std::uint32_t reason);
    void link(VarId a, VarId b, std::uint32_t reason);
    /// True when the waiting constraint `index` was decided (and can go).
    bool try_waiting(std::uint32_t index);
    void lower_waiting_levels();
    // wakeup.cpp
    /// One pass over the ready constraints, in log order; true if one was decided.
    bool run_pass();
    /// The ready checks, in the order they became checks; true if one unified.
    bool run_checks();
    /// The flows a stuck solve forces, in log order; none is waiting after.
    std::vector<std::uint32_t> forced_flows();
    bool waiting(std::uint32_t index) const;
    /// `index` waits again, until something its decision read changes.
    void park(std::uint32_t index);
    void park_check(std::uint32_t index);
    void make_check(std::uint32_t index);
    /// Registers `index` on every variable `t` reaches, bound or not; with
    /// `shape_only`, on those that give `t` its shape (subject()) only.
    void watch_term(TermId t, std::uint32_t index, bool shape_only = false);
    /// (index, parking): a parked constraint, as a watch names it.
    using Watchers = std::vector<std::pair<std::uint32_t, std::uint32_t>>;
    void wake(Watchers& watchers);
    /// The decision being tried looked for `member` in a class or a table.
    void searched_class(Sym klass, Sym member);
    void searched_table(std::uint32_t table, Sym member);
    /// What changed: a root's binding or shapes, a class, a new member or field.
    void changed(VarId root);
    void class_changed(Sym klass);
    void member_added(Sym klass, Sym member);
    void field_added(std::uint32_t table, Sym member);
    /// What only the end of the file decides: every waiting constraint again.
    void wake_parked();
    void drop_queues();
    // members.cpp
    bool read_member(const Constraint& c, std::uint32_t index);
    bool write_member(const Constraint& c, std::uint32_t index);
    bool decide_call(const Constraint& c, std::uint32_t index);
    bool decide_agree(const Constraint& c, std::uint32_t index);
    /// The member is another file's to know: the path to it, with what it is
    /// when that file has none.
    void read_elsewhere(TermId object, const Constraint& c, std::uint32_t index);
    /// No class of this file has the member.
    void read_missing(TermId object, const Constraint& c, std::uint32_t index);
    /// The extension of one of the classes last searched that is seen where
    /// `c` reads, the nearest one, or kNoId.
    TermId seen_extension(const Constraint& c);
    /// The parameter types of an extension's function, each told; nullopt
    /// when it is no function or one is a variable.
    std::optional<std::vector<TermId>> parameters(TermId extension) const;
    /// Every class last searched, and all above it, is in this file.
    bool searched_whole() const;
    /// How many bases up from `klass` `from` is, or -1 when it is none of them
    /// or the budget ran out. Each base visited is a step.
    int distance(Sym klass, Sym from);
    bool decide_narrow(const Constraint& c, std::uint32_t index);

    /// How `new` on a class makes its instance (Ruby).
    struct Constructor {
        /// What `klass` or a class above it defines itself (`def self.new`).
        TermId own = kNoId;
        /// None of this file's: a class above it is another file's.
        bool elsewhere = false;
        /// Not known here: past the search depth, or above a superclass named
        /// through a constant (`class Child < Alias`).
        bool unknown = false;
    };

    Constructor own_constructor(Sym klass);
    /// What `klass` made by a constructor another file may declare is: the
    /// resolver's to find, an instance where it finds none (`Repo . new()~.`).
    TermId made_elsewhere(Sym klass, TermId itself);
    /// A metaclass of `klass` may define `__call__` (Python): one of this file
    /// that does, or another file's; `type` never does.
    bool made_by_metaclass(Sym klass);
    /// The `self` a method returned, seen from the call's receiver.
    TermId seen_from(std::uint32_t call, TermId result);
    /// An instance of `klass`, with `c`'s type arguments when it has them all.
    TermId instance(Sym klass, const Constraint& c);
    /// `member` of a type from another file; unknown past a few hops.
    TermId foreign(TermId receiver, Sym member);
    /// `owner`: the class (`klass` or a base) declaring the member found.
    TermId find_member(Sym klass, Sym member, int depth, bool& local, Sym& owner);
    TermId javascript_awaited(TermId value, int depth);
    /// `klass`'s parameters mapped to `args` (fresh variables when absent).
    FlatMap<VarId, TermId> substitution(Sym klass, std::span<const TermId> args);
    /// `owner`'s arguments, as `klass<args>` reaches it through its bases.
    bool owner_args(Sym klass, std::span<const TermId> args, Sym owner, int depth,
                    std::vector<TermId>& out);
    /// A member of generic `owner` read through `obj`'s type arguments.
    bool read_generic(TermId obj, Sym owner, TermId found, const Constraint& c,
                      std::uint32_t index);
    TermId zonk_at(TermId t, int depth);
    TermId instantiate_at(TermId t, FlatMap<VarId, TermId>& fresh, int depth);
    TermId instantiate_method(TermId callee);

    TypeStore& store_;
    std::uint64_t budget_;
    Builtins builtins_;
    std::uint64_t steps_ = 0;
    std::uint64_t local_extension_checks_ = 0;
    bool exhausted_ = false;
    bool final_ = false;
    /// finish() got stuck once: generic member reads may now be decided.
    bool generic_reads_ = false;
    std::uint32_t level_ = 0;

    std::vector<Constraint> log_;
    std::vector<TermId> call_args_;
    std::vector<std::uint32_t> equalities_;

    /// Where each constraint of the log stands (wakeup.cpp).
    /// A check is a flow decided as a check only: it unifies once its sides
    /// share a shape. Parked: until something it watches changes.
    enum class State : std::uint8_t { done, ready, parked, check_ready, check_parked };

    std::vector<State> state_;
    /// Per constraint: times parked. A watch names its parking: one left
    /// behind by an earlier parking never wakes it.
    std::vector<std::uint32_t> parks_;
    /// Per check: the order it became one in, which is the order checks are tried.
    FlatMap<std::uint32_t, std::uint32_t> check_order_;
    std::uint32_t checks_made_ = 0;
    /// Ready constraints, smallest index first.
    std::priority_queue<std::uint32_t, std::vector<std::uint32_t>, std::greater<>> ready_;
    /// Ready checks: (order, index), first made first.
    using Ranked = std::pair<std::uint32_t, std::uint32_t>;
    std::priority_queue<Ranked, std::vector<Ranked>, std::greater<>> ready_checks_;
    /// What parked constraints watch: a root, a class, a member, a field.
    FlatMap<VarId, Watchers> var_watch_;
    FlatMap<Sym, Watchers> class_watch_;
    FlatMap<std::uint64_t, Watchers> member_watch_;
    FlatMap<std::uint64_t, Watchers> field_watch_;
    /// What the decision being tried searched: what it waits on if it waits.
    std::vector<Sym> touched_classes_;
    std::vector<std::uint64_t> touched_members_;
    std::vector<std::uint64_t> touched_fields_;
    std::vector<TermId> touched_terms_;
    /// Waiting flows a stuck solve may still force: those whose slot was a
    /// variable when last looked at. A slot with a shape never loses it.
    std::vector<std::uint32_t> open_flows_;
    /// Waiting constraints not lowered yet, and those lowered at each level.
    std::vector<std::uint32_t> unlowered_;
    std::vector<std::vector<std::uint32_t>> lowered_;
    std::vector<TermId> watch_stack_; // scratch for watch_term
    FlatSet<TermId> watch_seen_;
    /// Poisoned roots: one term per shape the class met.
    FlatMap<VarId, std::vector<TermId>> shapes_;
    std::vector<TypeError> errors_;

    FlatMap<Sym, ClassInfo> classes_;
    /// Self type -> its class.
    FlatMap<Sym, Sym> self_types_;
    /// Call constraint -> its receiver.
    FlatMap<std::uint32_t, TermId> receivers_;
    /// Call waiting for its result -> the signature its arguments went to.
    FlatMap<std::uint32_t, TermId> signatures_;
    /// Member read -> what it gives without the member.
    FlatMap<std::uint32_t, Otherwise> otherwise_;

    /// The classes around a read, innermost first: each names the next.
    struct Within {
        Sym klass = kNoId;
        std::uint32_t outer = 0;
        /// A function's body, not a class's.
        bool function = false;
    };

    std::vector<Within> within_{{}}; // the first: in no class
    std::uint32_t here_ = 0;

    struct Extension {
        Sym within = kNoId;
        TermId type = kNoId;
    };

    /// extension_key -> the functions (within_ indices) declaring it locally.
    FlatMap<std::uint64_t, FlatSet<std::uint32_t>> local_extensions_;

    /// (class << 32 | member) -> its extensions.
    FlatMap<std::uint64_t, std::vector<Extension>> extensions_;
    FlatSet<Sym> extended_;
    FlatSet<Sym> extended_for_null_;
    std::vector<std::vector<VarId>> method_params_;
    std::vector<FlatMap<Sym, TermId>> tables_;
    FlatMap<TermId, TermId> zonked_;
    // Scratch reused across calls: no allocation per unification.
    std::vector<Pair> pairs_;
    std::vector<TermId> stack_;
    FlatSet<TermId> seen_;
    /// Classes one find_member() call has searched.
    FlatMap<Sym, int> searched_;
};

} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_TYPES_SOLVER_HPP
