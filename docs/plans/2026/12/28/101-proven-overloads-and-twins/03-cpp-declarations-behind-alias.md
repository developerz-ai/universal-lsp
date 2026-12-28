# 03 — C++ declarations behind an alias

> Part of [overview.md](overview.md). Owner agent: `analysis-dev`. Area: `analysis/src/extract/cpp_spelling.cpp`,
> `analysis/src/resolve/cpp_entities.cpp`, `cpp_aliases.cpp`, ADR 0020.

## Why

`void put(Text t);` in the header and `void put(std::string_view t) {}` in the source stay two, and
every use is a candidate of both. 89 of 3 300 pairs of this repository, 23 of them in one third-party
header.

## Work

The facts keep a hash of the spelled parameter types, without their paths, so `Text` and
`std::string_view` cannot be compared (`Members::join_spellings`, `of_one`, `extract::cpp_alike`). It
takes the spelled types themselves, or the names in them, and a lookup of each alias from where it is
written. [ADR 0020](../../../../../architecture/decisions/0020-one-cpp-function-several-declarations.md) refused to
compare resolved types: amend it first, or leave this slice out.

## Must stay two

An alias with two meanings in view, one behind a macro or an `#if`, and overloads that differ in the
aliased type alone.

## Done when

The pairs that stay two in this repository are counted again, and each kind that is left has a line in
`known-limits.md`.
