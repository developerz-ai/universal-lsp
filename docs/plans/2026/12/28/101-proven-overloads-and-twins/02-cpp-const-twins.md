# 02 — C++ `const` twins

> Part of [overview.md](overview.md). Owner agent: `analysis-dev`. Area: `analysis/src/extract/cpp_*`,
> `analysis/src/resolve/cpp_*`, `engine/src/lsp/members.cpp`, `tests/analysis/`.

## Why

Of `Row& row();` and `const Row& row() const;` the object's own `const` decides, and a type is kept
without it. The design below was settled by reading the code. None of it is built or measured.

## Facts

- **Marks behind a type's name, east const, read from the right:** `*` pointer, `%` array (as const as
  what it holds), `!` const, `?` not told, `&` last: the object's const does not reach it (a reference,
  a `mutable` or `static` field). A new `extract/cpp_marks.hpp` with the operations on them: held in a
  const object, copied, pointed to, address of, behind an alias, either of two texts.
- **New steps of a path:** `=` a copy, `!` and `?` the value is const or not told, `!*` and `?*` what it
  points to.
- `cpp_type_text` writes the marks, and has a form without them for `cpp_type_defaults`. The
  qualifiers beside the type are read up to the first declarator; `constexpr` makes the variable const;
  a macro the parser was not shown is not told. Range-`for` is read in the same place.
- **Lambda copies** (`[=]`, `[x]`) are not told: the lambda may say `mutable`.
- **`cpp_shape`** gets bits for `const`, for qualified (`&`, `volatile`, a macro or an `#if` behind the
  parameters) and for a `[*this]` lambda in the body. `const` leaves the hash of the parameters and is
  mixed back in by `Arity::types()`.
- The extractor revision goes up.

## Resolver

- New `resolve/cpp_twins.{hpp,cpp}`, free functions, for `lookup.hpp` is at the limit of 500 lines: what
  the object around a call is, and which members can be called on it.
- **On a const object** leave out the methods in the class that are not static, const or qualified. **On
  one that is not** leave out a const one whose parameters equal those of a plain, unqualified one. A
  body outside the class goes with its declaration. If nothing would be left, change nothing. A friend
  is never left out.
- Used in `cpp_step` and `cpp_typed` (`cpp_receivers.cpp`) and in `cpp_in_scope` (`cpp_bare.cpp`, calls
  alone), not for `Base::row()`.
- A field has the object's const. `vector`, `array`, `deque`, `optional`, `list` and a map's `.at()` pass
  the container's on; `span` and smart pointers do not; the elements of `set` and `initializer_list`
  are const.
- Other readers of the text: `cpp_aliases.cpp`, `c_path` in `cpp_uses.cpp`, `along()` and `value()` in
  `engine/src/lsp/members.cpp`.

## Must stay a guess

Twins that differ in `&` and `&&`, twins that are templates with different results, an object behind a
macro, a lambda's copy.

## Tests

A suite `CppConst`: variables, pointers, arrays, fields (`mutable`, `static`, references), methods, bare
members, `auto`, casts and `std::as_const`, holders of the library, aliases, results, lambda copies,
macros, other overloads beside the twins, a body outside the class, a save that adds the `const`.

These change with it: `AConstAndAPlainMemberAreTwo` and the comment of
`AQualifierInATemplateArgumentDecidesNoEdge` (`resolve_cpp_receivers_test.cpp`). These use a twin as
their example of a closed set and need overloads by type (`int& cellAt(char c);`):
`closed_sets_test.cpp`, `whole_sets_test.cpp`, `mcp_verdicts_test.cpp`.

## Done when

`known-limits.md` has no entry for twins but for what stays, and `fmt` has no fewer confirmed certain
edges than its pin.
