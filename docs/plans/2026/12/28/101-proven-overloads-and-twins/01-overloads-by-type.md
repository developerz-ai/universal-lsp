# 01 — Overloads of one arity by argument type

> Part of [overview.md](overview.md). Owner agent: `analysis-dev`. Area: `analysis/src/resolve/`,
> `analysis/src/types/`, `analysis/src/extract/`, `tests/analysis/`.

## Why

Arguments are counted (`extract/argument_counts.cpp`, `resolve/overloads.cpp`,
`resolve/constructors.cpp`), their types are not read. `save(User)` beside `save(Order)` is a guess
whatever is passed.

## Work

1. **The parameters first, for they are lost today.** In `run(Kit k)` beside `run(Other o)` neither
   parameter's type is proven inside its own body: `types/members_gen.cpp` makes the type of every
   method of a name equal to one slot of the class, so `Kit` and `Other` contradict each other.
   Java, Kotlin, C#, Swift, and functions of a file (`Generator::named_function`). About 490 single
   guesses in the seven typed projects of the overview. Give each overload its own parameters, and
   the slot what they agree on.
2. **Measure before building the rest:** of the calls in the overview, in how many does Tier 3 know
   the type of every argument that tells the overloads apart?
3. Record the argument types where they are known, and leave out an overload only when a known type
   cannot be passed to its parameter.

## Must stay a guess

An unknown argument, `null`, a lambda, a number that widens, boxing, a type parameter, a type whose
bases are not all here, a C# or Kotlin implicit conversion, and C++ (its conversions are another job).

## Done when

`OverloadsOfOneArityStayCandidates` (`resolve_constructors_test.cpp`) is split into what is proven now
and what stays, and the entry in `known-limits.md` says the same.
