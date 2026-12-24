# 0025 — One closed vocabulary of kinds, an idea each and never a keyword

**Status:** Accepted
**Date:** 2026-12-22

## Context

- A symbol's kind and qualified name are in its key, and its key is the handle agents
  store ([0009](0009-symbol-key-and-wire-identity.md)). A kind corrected after 1.0
  changes every affected handle.
- The kinds did not agree. An enum was a `type` in C, C++, C#, Swift, TypeScript and PHP
  and a `class` in Rust, Kotlin and Java; a Rust struct and a Rust alias were a `class`; a
  Go interface was a `type`; a Java `static final` was a `field` and a PHP `const` a
  `constant`; a C++ method was a `function` where its class declares it.
- Three enums spelled them (extraction, graph, plugin API) with different words for one
  thing (`section` and `doc_section`), and a dozen places kept a private list of "the
  kinds that are types", each of which would have missed the next one.
- Names doubled: `typedef enum BinOpr { OPR_ADD } BinOpr;` gave `BinOpr.BinOpr.OPR_ADD`.
  PHP's gave `App\Models::User::find`, which nobody writes and no lookup accepted.

## Decision

- **The list is closed, and is one list**: `module`, `class`, `struct`, `interface`,
  `enum`, `type`, `function`, `method`, `enum_member`, `constant`, `variable`, `field`,
  `macro`, `section`, `route` (`engine/include/engine/plugin/definition_kinds.hpp`). The
  captures, the key, the graph, `search kind:` and the documentation read it. The graph
  adds `file`.
- **A kind is an idea.** What each construct of each language is, is the table in
  [docs/plugins/kinds.md](../../plugins/kinds.md); the signature line still shows the
  language's own word. The calls that were not obvious:
  - A trait and a protocol are an `interface`: what a type promises. A language has one of
    the two words, so a second kind would say the language again, not the idea. A C++
    concept and a Java `@interface` are interfaces too.
  - A PHP trait and a Dart mixin are a `class`: their members are copied into others, and
    no value is of their type.
  - A union and a SQL table are a `struct`: a record of fields.
  - An `object` of Kotlin or Scala is a `class`: one with a single instance.
  - A constructor is a `method`, under the name its language gives it.
  - `type` is every other name for a type: alias, typedef, delegate, associated type, a Go
    type over another. An alias owns nothing: a struct declared inside a `typedef` is beside it.
  - `constant` is a value never assigned again and not one per instance, as the declaration
    says: `const`, `static final`, a file's `let` in Swift. Python has no such declaration, so
    there it is PEP 8's spelling, `LIMIT`.
  - A Python class over the standard `Enum` or `Protocol` is an `enum` or an `interface`, by
    the name of the base. One over a class of the project that is one is a `class`: what a
    file cannot show is not claimed.
- **A qualified name is spelled as the language spells it**, and holds no segment twice
  for one thing. PHP joins a namespace with `\` (`extraction.module_qualifier`). Every
  lookup reads `.`, `::`, `\` and `#` alike (`indexer::dotted`).
- **A kind added later cannot be forgotten.** A consumer either switches over every kind with
  no `default` (`-Wswitch` is an error) or asks a predicate of `extract/vocabulary.hpp`
  that does. `scripts/lint/kind-lists.ts` refuses a private list of type kinds and a
  `default:` in such a switch. `plugins_kinds_test` states the kind and the name of every
  construct of every deep language beside it.

## Consequences

- Breaking: handles of re-kinded symbols and of PHP names change once, at 1.0; the wire's
  `doc_section` is `section`. The 1.0 migration notes list each change.
- A new kind is a major version when a definition that has another today would take it. A
  new construct, or a new language, is not.
- A plugin's unknown `@definition.<word>` is refused when the language is first used, with
  the list.

## Alternatives rejected

- **The language's own word as the kind** (`trait`, `protocol`, `record`, `object`). "Every
  interface" becomes a list the caller must know, and each new language adds a word.
- **`property` beside `field`, `namespace` beside `module`.** No language told them apart
  the way another does; the graph declared both and nothing ever produced one.
- **`constructor` as a kind.** Ruby's `initialize`, Python's `__init__`, Swift's `init` and
  Lua's `new` are methods with a name; whoever wants them asks for the name.
- **Accepting synonyms** (`kind:trait`). Two names for one thing are permanent after 1.0;
  the refusal lists the kinds instead.
- **Fixing kinds later as an addition.** It changes handles agents have stored.
