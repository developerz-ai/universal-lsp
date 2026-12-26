# 0029 — The parser reads spaces for the macros in front of a C or C++ declaration

**Status:** Accepted
**Date:** 2026-12-22

> **Amended 2026-12-24**: two more things are blanked, for the same reason and told the same way.
> In a class, a name in capitals with its arguments and no `;` behind them: `Q_PROPERTY(int size
> READ size)` was a method of that name, and took the declaration after it apart. The macro, the
> type it is given first and what a word in capitals names (`READ size`) are uses. And the texts
> in the head of a function: `TEST_CASE("reads a frame", "[net]") {`, `SECTION("empty") {`. The
> grammar has names there; without the text it is a function, as GoogleTest's `TEST(A, B) {` is.
> Such a text has no highlight.

> **Amended 2026-12-25**: Apple's macros for an enum, in Objective-C as well as in C and C++.
> `typedef NS_ENUM(NSInteger, State) { StateOn, StateOff };` was a type `StateOn`. The parser
> is given `enum` in place of the `typedef`, the name, the body, and spaces for the rest
> (`parse/enum_macros.cpp`): the first word that is another one there, and no byte moves. The
> list rejected below is right here: the eight names are a platform's, no project's. An editor
> colours the whole `typedef` as the keyword.

> **Amended 2026-12-26**: Go's `new(limit + 1)`, a pointer to a value since Go 1.26. The grammar
> has a type there, and so has the newest one; `kubernetes` writes a value more than 2 000 times,
> each of them an error. The parser is given spaces for that `new` (`parse/go_new.cpp`), and reads
> an expression in parentheses. What may be a type, `new(limit)`, stays. That `new` has no highlight.

## Context

- tree-sitter runs no preprocessor. `API void f();` reads as a declaration of type
  `API` with an error in it; `API X(int n) : a_(n), b_{n} {}` takes the class around it
  apart, and its initializers come out as fields, functions and globals.
- Since variables, fields and macros are definitions in C and C++, a torn declaration
  is wrong answers, not only missing ones.
- Real code does this everywhere: `FMT_CONSTEXPR`, `LUA_API`, `REDISMODULE_API`.

## Decision

- `parse::parse()`, the one place a text becomes a tree, gives the C and C++ grammars a
  copy with those words as spaces (`parse/prefix_macros.cpp`). Every byte keeps its
  offset, so ranges, positions and edits are the file's own.
- Which words they are is told from the file's text alone: a name in capitals where a
  declaration is complete without it. What may be a type stays (`DWORD f(int)`), and a
  statement or a value does.
- A text that has or had one is parsed in full, never from the last tree: an edit can
  make a word far from it a macro, or no longer one.
- What the tree does not show is added back: a definition starts at the macro in front
  of it, and the macro is a use, looked up like any other.

Parse errors, before and after, by the scratch harness of this change:

| tree                      | files | before | after | files with more |
| ------------------------- | ----: | -----: | ----: | --------------: |
| fmt 11 (C++)              |    66 |    943 |   343 |               0 |
| Lua 5.4.7 (C)             |    68 |    666 |   287 |               0 |
| Redis 7.2.5 (C, jemalloc) |   692 |  3 255 | 1 964 |               0 |

## Consequences

- Highlighting, folding and structural search see the same tree as extraction: a blanked
  macro has no highlight, and a structural pattern cannot match one.
- A signature no longer shows the macro; the definition's source does.
- An edit to such a file costs a whole parse, as one to a file with a syntax error does.
- What a macro opens is not opened: definitions between `LIB_BEGIN` (`namespace lib {`) and
  `LIB_END` have no `lib::` in their names. A file does not say what the macros of another stand
  for, and a definition's name is part of its id
  ([0009](0009-symbol-key-and-wire-identity.md)). A path into `lib` finds them all the same: the
  resolver sees both files (`resolve/cpp_opened.cpp`, 2026-12-24).
- A macro in lower case, one with arguments outside a class (`DEPRECATED("x") void f();`) or
  one after a declarator is read as before. So is `TYPE(int) f();`, whose macro is a type.

## Alternatives rejected

- **The macros a workspace defines.** The tree of a file would depend on other files:
  facts are cached by one file's content alone.
- **A list in the plugin or the configuration.** Every project has its own names.
- **Mending the tree after the parse.** Each shape of wreckage is another special case,
  and highlighting would still read the broken tree.
- **Expanding macros.** A preprocessor needs the build's flags and system headers, and
  one file then has many texts.
