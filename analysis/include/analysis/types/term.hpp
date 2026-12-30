// Tier 3 type terms: hash-consed, immutable, in a per-file arena. A type
// variable is a union-find node (path compression, union by rank) with a
// level for let-generalization: a variable created deeper than the binding
// being generalized, and never unified with anything shallower, is
// quantified.
//
// Term kinds:
//   unknown   no information, or contradicting information. Absorbing: it
//             unifies with everything and wins, so a conflict anywhere makes
//             the type unknown, never one side of it (spec §6.1).
//   var       a type variable, by VarId.
//   prim      number, string, boolean, nil, void, ... by name.
//   nominal   a class or interface by the name the file spells it, with type
//             arguments: `Store`, `Map<string, number>`, `Array<T>`.
//   statics   the static side of a class: the value `Store` in `Store.make()`.
//   function  parameters then the return type (last argument).
//   record    a structural object type: sorted labels, one type each (TS).
//   table     a Lua table by identity; its fields live in the solver.
//   union     an annotation `A | B`, arguments in a canonical order.
//   external  "whatever the callee `name` returns": a function the file does
//             not define. The resolver looks the callee up across files.
//   foreign   "the member `name` of the argument", a type from another file
//             (a nominal this file does not declare, an external, a foreign):
//             `name` is `m` for the member's value, `m()` for what calling
//             it returns, and kClassItself for the class the argument names
//             (its static members). The resolver follows the path across files.
#ifndef ULSP_ANALYSIS_TYPES_TERM_HPP
#define ULSP_ANALYSIS_TYPES_TERM_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/support/strings.hpp"
#include "analysis/types/passed.hpp"

#include <cstdint>
#include <limits>
#include <memory_resource>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::types {

using TermId = std::uint32_t;
using VarId = std::uint32_t;
/// A name interned in one store.
using Sym = std::uint32_t;

inline constexpr std::uint32_t kNoId = std::numeric_limits<std::uint32_t>::max();

using extract::kClassItself;
/// The primitive a call that does not return has (`raise`).
inline constexpr std::string_view kNever = "never";
/// Before a property's name where a method may have the same one
/// (TypeRules::properties_apart).
inline constexpr std::string_view kPropertyMark = "$";

enum class TermKind : std::uint8_t {
    unknown,
    var,
    prim,
    nominal,
    statics,
    function,
    record,
    table,
    union_,
    external,
    foreign,
};

struct Term {
    TermKind kind = TermKind::unknown;
    /// prim / nominal / statics / external: the name; foreign: the member;
    /// var: the VarId; table: the table id; function: the method scheme or zero.
    std::uint32_t name = 0;
    /// Arguments (and, for a record, labels) at [first, first + count).
    std::uint32_t first = 0;
    std::uint32_t count = 0;
};

struct VarNode {
    VarId parent = 0;
    /// The first parent this node was linked to; never compressed, so the
    /// provenance chain survives path compression.
    VarId origin = 0;
    std::uint32_t level = 0;
    /// Roots only: what the variable stands for, or kNoId while unbound.
    TermId binding = kNoId;
    /// The constraint that linked this node (non-root) or bound it (root).
    std::uint32_t reason = kNoId;
    std::uint8_t rank = 0;
};

class TypeStore {
public:
    TypeStore();
    TypeStore(const TypeStore&) = delete;
    TypeStore& operator=(const TypeStore&) = delete;
    TypeStore(TypeStore&&) = delete;
    TypeStore& operator=(TypeStore&&) = delete;
    ~TypeStore() = default;

    Sym intern(std::string_view name) { return names_.intern(name); }

    std::string_view name(Sym sym) const { return names_.str(sym); }

    Sym scoped_name(std::string_view spelling, std::uint32_t declaration);
    std::string_view display_name(Sym sym) const;

    bool is_scoped(Sym sym) const { return scoped_names_.contains(sym); }

    /// The `declaration` a scoped_name() was made with; kNoId for any other name.
    std::uint32_t declared_at(Sym sym) const;

    /// `spelling` as written in `nesting`: one name per place it is looked up
    /// from, since another place may mean another type by it.
    Sym name_in(std::string_view spelling, Sym nesting);

    /// The nesting `sym` was written in, or kNoId when that does not matter.
    Sym written_in(Sym sym) const {
        const auto it = written_in_.find(sym);
        return it == written_in_.end() ? kNoId : it->second;
    }

    /// `nesting` in the two bytes a Site has to spare; 0 is nowhere (kNoId).
    std::uint16_t place(Sym nesting);

    Sym nesting(std::uint16_t place) const { return place == 0 ? kNoId : places_[place - 1U]; }

    TermId unknown() const noexcept { return 0; }

    TermId prim(std::string_view name);
    TermId nominal(Sym name, std::span<const TermId> args = {});
    TermId statics(Sym name);
    // A nonzero scheme identifies a method's own type parameters.
    TermId function(std::span<const TermId> params, TermId result, std::uint32_t scheme = 0);
    /// Labels need not be sorted; a duplicate label keeps the last type.
    TermId record(std::span<const Sym> labels, std::span<const TermId> types);
    TermId table(std::uint32_t id);
    /// Flattened, deduplicated, canonically ordered; one member is itself.
    TermId union_of(std::span<const TermId> members);
    TermId external(Sym callee);
    /// `member` of `receiver`: `m`, or `m()` for a call's result.
    TermId foreign(Sym member, TermId receiver);
    /// `id`, a term that has some, with other arguments, as many.
    TermId with_args(TermId id, std::span<const TermId> args);
    TermId fresh_var(std::uint32_t level);

    const Term& term(TermId id) const { return terms_[id]; }

    std::span<const TermId> args(TermId id) const;
    std::span<const Sym> labels(TermId id) const;

    std::size_t term_count() const noexcept { return terms_.size(); }

    VarNode& var(VarId id) { return vars_[id]; }

    const VarNode& var(VarId id) const { return vars_[id]; }

    std::size_t var_count() const noexcept { return vars_.size(); }

    /// The root of `id`'s class, compressing the path.
    VarId find(VarId id);
    /// The root without compressing: for const readers.
    VarId find_const(VarId id) const;
    /// `id` with variables followed to their binding: a non-var term, or the
    /// var term of an unbound root.
    TermId shallow(TermId id);
    TermId shallow_const(TermId id) const;

    PassedArguments& passed() noexcept { return passed_; }

    const PassedArguments& passed() const noexcept { return passed_; }

    /// The var term of root `id`.
    TermId var_term(VarId id) const { return var_terms_[id]; }

private:
    TermId cons(TermKind kind, std::uint32_t name, std::span<const TermId> args,
                std::span<const Sym> labels);

    // One file's terms die together when the inference result does: a
    // monotonic arena, never a per-term free (plan 101 slice 20).
    std::pmr::monotonic_buffer_resource arena_;
    StringPool names_;
    FlatMap<Sym, Sym> scoped_names_;
    FlatMap<Sym, Sym> written_in_;
    std::vector<Sym> places_;
    std::pmr::vector<Term> terms_{&arena_};
    std::pmr::vector<TermId> args_{&arena_};
    std::pmr::vector<Sym> labels_{&arena_};
    std::pmr::vector<VarNode> vars_{&arena_};
    std::pmr::vector<TermId> var_terms_{&arena_};
    /// Hash-consing: hash -> newest term with it; `chain_` links older ones.
    FlatMap<std::uint64_t, TermId> by_hash_;
    std::pmr::vector<TermId> chain_{&arena_};
    PassedArguments passed_;
};

} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_TYPES_TERM_HPP
