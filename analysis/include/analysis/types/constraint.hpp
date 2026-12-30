// A Tier 3 constraint and its provenance: every constraint says where in the
// source it came from and which rule produced it, so a hover can answer
// "number, because of the literal at 3:9 (lua.literal)" and a mismatch can
// name both sides (docs/architecture/tiers.md: retain *why*).
#ifndef ULSP_ANALYSIS_TYPES_CONSTRAINT_HPP
#define ULSP_ANALYSIS_TYPES_CONSTRAINT_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/types/term.hpp"

#include <cstdint>
#include <string_view>

namespace ulsp::analysis::types {

struct Provenance {
    extract::Span span;
    /// 0-based start of `span`; column in bytes.
    std::uint32_t line = 0;
    std::uint32_t column = 0;
    /// The rule that generated the constraint: "ts.annotation",
    /// "lua.literal", ... Static storage.
    std::string_view rule;
};

enum class ConstraintKind : std::uint8_t {
    /// a = b.
    equal,
    /// A value of type a flows into a slot of type b (argument -> parameter,
    /// value -> annotated name). Unifies only when b is still unknown or has
    /// a's shape; a declared type is never overwritten by a value's.
    flows,
    /// b = the member `member` of a, read at `first` (Solver::enter_class).
    member_read,
    /// The member `member` of a receives a value of type b, or has that type where `first`
    /// is 1: it is written with it (Python `self.count: int = 0`).
    member_write,
    /// b = the result of calling a with the arguments [first, first + count).
    call,
    /// b = an instance of a (`new a(...)`).
    construct,
    /// b = a awaited according to the language's promise or coroutine rules.
    await_,
    /// b = the element type of the array a, read by `member` (`'[]`, `'for`).
    element,
    /// b = what the library type a hands on by the syntax `member` (extract::kSyntaxStep).
    unwrap,
    /// b = the one type every value in [first, first + count) has, the
    /// null-like ones aside; unknown when two differ or one is not known. A
    /// value never learns its type from the others.
    agree,
    /// b = the part of a that `member`, a Narrow, names. Null-like members of
    /// a declared type are kept in it (a hover shows them) and looked through
    /// by every read of a member.
    narrow,
};

enum class Narrow : std::uint8_t {
    /// a, not null: `x!!`, the left side of `x ?? y`.
    present,
    /// a, null or false: the left side of `x && y`.
    absent,
    /// The type at `first`, or null when a may be: `a?.b`.
    through,
    /// The type at `first` where a may be something but null or false, else
    /// never: the right of `a && b` runs only then.
    after_present,
    /// The type at `first` where a may be null or false, else never: the
    /// right of `a || b`, `a ?? b`, Kotlin `a ?: b`.
    after_absent,
    /// The type at `first` where a may be false as a condition reads it, else
    /// never: anything but an object may be (`0`, `''`, `[]`). The right of
    /// PHP `a ?: b`.
    after_falsy,
    /// The type at `first` where every member of a is a primitive or null,
    /// else unknown: C# `a == b`, which a user type's `operator ==` may give
    /// another result.
    built_in,
    /// a, not null, unless the value at `first`, which stands in for a null, is an object that may
    /// be of another class: `{ store = new Store() }`.
    or_default,
};

/// Constraint::member of an agree on what a function returns (Solver::agree); and of one where
/// each value that is not known waits for what another function returns (Solver::finish).
inline constexpr Sym kReturned = 1;
inline constexpr Sym kReturnedInTurn = 2;

struct Constraint {
    ConstraintKind kind = ConstraintKind::equal;
    TermId a = 0;
    TermId b = 0;
    /// agree: kReturned, kReturnedInTurn, or 0.
    Sym member = 0;
    /// call: argument types in the solver's argument pool.
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    Provenance why;
};

enum class ErrorKind : std::uint8_t {
    /// Two concrete types that cannot be equal: the variables involved
    /// become unknown.
    mismatch,
    /// The occurs check refused `T = F<T>`: an infinite type.
    infinite,
};

struct TypeError {
    ErrorKind kind = ErrorKind::mismatch;
    /// Index into the solver's constraint log.
    std::uint32_t constraint = 0;
};

} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_TYPES_CONSTRAINT_HPP
