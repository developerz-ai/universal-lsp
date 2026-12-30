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

#include "analysis/types/class_info.hpp"
#include "analysis/types/constraint.hpp"
#include "analysis/types/doubts.hpp"
#include "analysis/types/term.hpp"
#include "analysis/types/wakeup.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace ulsp::analysis::types {

/// Steps one file may spend: unifications, occurs-check visits,
/// instantiation copies, waiting-constraint retries.
inline constexpr std::uint64_t kDefaultBudget = 2'000'000;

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

    /// Queues `result` = the one type all of `values` have. `returned`: by a function of a script,
    /// whose `[]` and `this.rows` are one (merged).
    std::uint32_t agree(std::span<const TermId> values, TermId result, const Provenance& why,
                        bool returned = false);
    /// A `narrow` constraint; `value` is what the part has at `first`, where it has one.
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

    /// `t`, or what a promise of it holds, is `self` or another object of its class (wider).
    /// Asked once find_doubts() ran.
    bool either(TermId t) const;

    /// Resolve bindings already equated during a walk without deciding member
    /// reads or calls before the rest of the class declarations are known.
    void solve_equalities();
    /// Solves everything queued, in passes, until nothing moves.
    void solve();
    /// The last solve, once every constraint is generated: member reads
    /// through a generic class's type arguments are decided only now, when
    /// nothing else moves, so the member's type they copy is complete.
    void finish();

    Doubts& doubts() noexcept { return doubts_; }

    const Doubts& doubts() const noexcept { return doubts_; }

    void open_parameter(TermId parameter); // Doubts::open
    void declare_member(TermId slot);      // Doubts::declared

    /// After finish(): marks every variable whose type rests on a value nothing typed, or on
    /// an open member (doubts.cpp). zonk() gives none for the first, but a primitive.
    void find_doubts(Style style);

    bool doubtful(TermId t) const { return doubts_.doubtful(store_.term(t)); }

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

    /// A class the file declares, created on first use. What waits on the class is retried at the
    /// next solve: change it through this reference before then, never keep it across a solve.
    ClassInfo& klass(Sym name);

    bool is_class(Sym name) const { return classes_.contains(name); }

    const ClassInfo* find_class(Sym name) const;

    /// A new Lua table identity.
    TermId new_table();

    const FlatMap<Sym, TermId>& table_fields(std::uint32_t table) const { return tables_[table]; }

    /// `t` with every bound variable replaced, deeply; unknown past a depth of 64 and for
    /// everything once the budget is exhausted. A term that got a name() has that.
    TermId zonk(TermId t);
    void name(TermId t, Sym as);

    bool exhausted() const noexcept { return exhausted_; }

    /// Spends one step for work done outside the solver (the constraint
    /// generator's tree walk); false once the budget is exhausted.
    bool spend() { return step(); }

    std::uint64_t steps() const noexcept { return steps_; }

    /// Local extensions looked at by member reads: one per receiver class
    /// searched in each enclosing function, never one per declared extension.
    std::uint64_t local_extension_checks() const noexcept { return local_extension_checks_; }

    const std::vector<Constraint>& log() const noexcept { return log_; }

    std::span<const TermId> call_args() const noexcept { return call_args_; }

    const std::vector<TypeError>& errors() const noexcept { return errors_; }

    /// The constraints still waiting after solve(), in log order: a member
    /// read whose member no class gave, a call whose callee has no shape.
    std::vector<std::uint32_t> undecided() const;

    /// The class declaring `member` for `klass`: itself or a base, never for statics; or kNoId.
    Sym member_owner(Sym klass, Sym member, bool statics);

    /// The members of a union that are null-like, or that are not.
    struct Parts {
        std::vector<TermId> null_like;
        std::vector<TermId> rest;
        /// A member has no shape yet.
        bool open = false;
    };

    Parts parts(TermId t);
    bool null_like(TermId t) const;
    /// Python: `Store()` and an annotation `Store`, of a class that another file has.
    bool same_class(TermId a, TermId b) const;
    /// An object of the class, for `self` beside another object of it; else kNoId.
    TermId wider(TermId a, TermId b);
    /// The type of two values with one shape, with what only one says left unknown; else kNoId.
    TermId merged(TermId a, TermId b, std::uint32_t reason);
    /// `value` is of a class of this file with no base, and that has no `member`.
    bool lacks(TermId value, std::string_view member) const;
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
    /// `t` is a type parameter (Doubts::type_parameters), or a variable that has come to be one.
    bool type_parameter(TermId t);
    /// `typed`: `b` has a type of its own, and no other value might have come first.
    void flows(TermId a, TermId b, std::uint32_t reason, bool typed);
    /// The value `a` in `b`, of one shape: what either does not know yet, it learns of the other.
    void meet(TermId a, TermId b, std::uint32_t reason);
    /// `t` is known in all its parts, and none of them is known by what flowed there: another
    /// value might have come first.
    bool settled(TermId t);
    // conflicts.cpp
    bool same_shape(TermId x, TermId y) const;
    /// The order shapes_ is in: terms of one shape are neither before the other, and
    /// nor is one term of a kind without shapes before itself.
    bool before(TermId x, TermId y) const;
    /// Those of `shapes`, one of shapes_, that are `t` or have its shape: one at most.
    std::span<const TermId> alike(std::span<const TermId> shapes, TermId t) const;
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
    /// Python: `x` and `y`, one of which `owner` holds, differ in no more than None, which says
    /// nothing of what else a variable is given: it holds the other then.
    bool beside_none(TermId x, TermId y, VarId owner, std::uint32_t reason);
    /// The same of `self` and another object of its class (wider): `owner` holds that.
    bool beside_self(TermId x, TermId y, VarId owner, std::uint32_t reason);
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
    void wake(Wakeup::Watchers& watchers);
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
    // doubts.cpp
    /// `a` and `b` are one parameter of two functions that are one value.
    void same_parameter(TermId a, TermId b);
    class DoubtWalk;
    // members.cpp
    bool read_member(const Constraint& c, std::uint32_t index);
    bool write_member(const Constraint& c, std::uint32_t index);
    bool decide_call(const Constraint& c, std::uint32_t index);
    bool decide_agree(const Constraint& c, std::uint32_t index);
    /// Python's `Low.far`: what an instance of the class would read, but for a method and for what
    /// objects alone are given.
    bool read_class_attribute(Sym klass, const Constraint& c, std::uint32_t index);
    /// Another file knows what the member is: the path to it, or what it is where that has none.
    void read_elsewhere(TermId object, const Constraint& c, std::uint32_t index);
    /// The same where class `owner` has several of the name behind `slot`; else false, and nothing.
    bool read_several(Sym owner, TermId on, TermId slot, const Constraint& c, std::uint32_t index);
    /// No class of this file has the member.
    void read_missing(TermId object, const Constraint& c, std::uint32_t index);
    /// The nearest extension, of the classes last searched, that is seen where `c` reads; or kNoId.
    TermId seen_extension(const Constraint& c);
    /// The parameter types of an extension's function, each told; nullopt
    /// when it is no function or one is a variable.
    std::optional<std::vector<TermId>> parameters(TermId extension) const;
    /// Every class last searched, and all above it, is in this file.
    bool searched_whole() const;
    /// Whether a write to `member` of `klass` is to a slot of its own, new where there is none;
    /// else a base's, whose declaration says its type. nullopt: it may be declared further down.
    std::optional<bool> adds_member(Sym klass, Sym member, bool is_static);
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
    TermId seen_on(TermId object, TermId result);
    TermId seen_on(TermId object, TermId result, int& left);
    /// Equates the call `index` with what it gives, the function's `result`; false: not told yet.
    bool give(const Constraint& c, std::uint32_t index, TermId result);
    /// `list` with an element of its own (Doubts::parts), where that of the function is known.
    TermId apart(TermId list);
    /// The variable whose type the constraint `reason` copied, or kNoId.
    VarId copy_of(std::uint32_t reason) const;
    /// `from` is the class, or one above it that this file has.
    bool descends(Sym klass, Sym from, int depth);
    /// Not told yet: it, or what a promise is of. None in Python: more may be told.
    bool open(TermId result);
    /// `object` is of a class that has a base, whose `self` it is too.
    bool below(TermId object);
    /// `[this.me()]`, read of an object below: a part of `result` is not known yet, and may be
    /// `self`. The constraint `index` waits for it, until told_.
    bool late_self(TermId object, TermId result, std::uint32_t index);
    /// An instance of `klass`, with `c`'s type arguments when it has them all.
    TermId instance(Sym klass, const Constraint& c);
    /// `member` of a type from another file; unknown past a few hops.
    TermId foreign(TermId receiver, Sym member);
    /// What `value` hands on by `c.member`: of a type of no class here, the resolver's to say.
    bool hands_on(TermId value, const Constraint& c, std::uint32_t index);
    /// A value whose type is not this file's to know: of no class here.
    bool elsewhere(TermId value) const;
    /// `owner`: the class (`klass` or a base) declaring the member found.
    TermId find_member(Sym klass, Sym member, int depth, bool& local, Sym& owner);
    TermId javascript_awaited(TermId value, int depth);
    /// `klass`'s parameters mapped to `args` (fresh variables when absent).
    FlatMap<VarId, TermId> substitution(Sym klass, std::span<const TermId> args);
    /// `owner`'s arguments, as `klass<args>` reaches it through its bases.
    bool owner_args(Sym klass, std::span<const TermId> args, Sym owner, int depth,
                    std::vector<TermId>& out);
    /// `run(0)`, what `run` of `obj` takes first: said here, or a path for the resolver.
    bool read_parameter(TermId obj, const Constraint& c, std::uint32_t index);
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
    /// finish() got stuck for good: what is not known by now never is.
    bool told_ = false;
    /// What waits for that.
    std::vector<std::uint32_t> late_;
    /// What a class reads of its own members, `this.me`, where it has a base (below).
    FlatSet<TermId> own_members_;
    std::uint32_t level_ = 0;

    std::vector<Constraint> log_;
    std::vector<TermId> call_args_;
    std::vector<std::uint32_t> equalities_;

    Wakeup wakeup_;
    Doubts doubts_;
    /// Poisoned roots: one term per shape the class met, sorted by before(). A class
    /// may meet thousands (a parameter of thousands of overloads).
    FlatMap<VarId, std::vector<TermId>> shapes_;
    std::vector<TypeError> errors_;
    /// What beside_self() made of `self` an object of its class.
    std::vector<VarId> widened_;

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
    FlatMap<TermId, Sym> names_;
    // Scratch reused across calls: no allocation per unification.
    std::vector<Pair> pairs_;
    std::vector<TermId> stack_;
    FlatSet<TermId> seen_;
    /// Classes one find_member() call has searched.
    FlatMap<Sym, int> searched_;
};

} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_TYPES_SOLVER_HPP
