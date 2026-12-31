# 0020 — A C/C++ definition has a `defines` edge to each declaration of it

**Status:** Accepted
**Date:** 2026-12-15

> **Amended 2026-12-24**: classes, structs and enums too. `class X;` and `class X { … }` of one
> qualified name are one entity when exactly one is written out. A header that declares a class
> above its uses made each of them end at `class X;`, or at a guess between two such lines, and
> the class itself listed no user. Unlike a call's, a use's edge goes to the definition: whoever
> names a class means what is written out, and `class X;` says nothing of it. The `defines` edges
> are the same. Where two are written out and a file sees only `class X;`, both and the declaration
> are candidates: neither may be told that nobody uses it.

> **Amended 2026-12-31**: `void setup();` of C, which does not say what `setup` takes, is a
> declaration of the one definition too. A name of C has one function with external linkage, so any
> parameters are its (C before C23). A header that C and C++ share is read as C: where C++ defines
> `setup`, only a definition that takes nothing is the header's, one that takes something is an
> overload. Parameters that an `#if` decides stay unsettled. And a function that one declaration of
> its file calls `static` is that in all of the file, as C has it: it is no second body, and no
> declaration elsewhere is its.

## Context

- A function declared in a header and defined in a source file is two definition
  rows, so two nodes. A namespaced call reached both as candidates (`1 of 2`), never
  for certain. A global or member call reached the declaration alone, and the
  definition listed no callers.
- Agents ask about either end. `rename`, `impact` and dead-code answers have to
  treat the two as one symbol.

## Decision

- Functions are one entity when they share the qualified name, the linkage and the
  parameter types as spelled (names, defaults, attributes and macros left out; a
  member's cv and ref qualifiers and a template's head and result kept), exactly one has a body and the others have
  none. Two bodies, or parameters the syntax does not settle, prove nothing: the
  nodes stay separate and the call keeps its candidates.
- The rule reads the name tables only, never whether the definition's file includes
  the header. Two programs in one workspace, one declaring and one defining the same
  external function, are joined.
- A call has one certain edge, to the entity's row in its own file, else to the
  declaration. The definition's file owns a `defines` edge to each declaration
  (kind appended to the vocabulary, a persisted tag).
- Queries merge at read time: `QueryGraph::entity` / `entity_in` / `entity_out`. One
  other end counts once, by its surest edge. `defines` itself is no dependency.

## Consequences

- Either end answers the same callers and callees; impact walks go on through
  member functions defined out of line; `rename` edits both ends.
- The definition resolves again when a row of its qualified name changes anywhere.
- Every new consumer of in/out edges has to choose `entity_in` over `in`.

## Alternatives rejected

- **One certain edge to each end.** Callees are listed twice, and "one target or
  candidates" ([0010](0010-uncertain-resolution-candidate-edges.md)) stops holding.
- **One node for both.** Ids are per file and symbol key
  ([0009](0009-symbol-key-and-wire-identity.md)); a node of two files has no owner.
- **Comparing resolved types.** `Error` and `core::Error` would join; it needs a type
  lookup per parameter in both files. Left as missing recall.
