# 0028 — A zero, and a write that leaves none, are checked against the text

**Status:** Accepted
**Date:** 2026-12-22

## Context

- An edge is a use a plugin's query recorded and the resolver bound. A use neither
  covers (a constant read, a template calling a script's function, a receiver of unknown
  type) leaves nothing behind: no edge, no candidate, no count.
- "0 callers" was printed the same for a function nothing uses and for one whose uses were
  not recorded. `rename` edited the proven sites and left the others: code that no longer
  compiles, reported as `applied`.
- Each gap can be closed in a plugin, and each new language and idiom opens another. An
  answer has to stay true while they are open.

## Decision

- One scan (`engine/include/engine/index/name_uses.hpp`) reads the indexed files of the
  symbol's languages for whole-word occurrences of its name and drops each one that it can
  show means something else. What is left is an **unexplained use**.
- A rule that drops an occurrence has to say what it means instead: a comment, another
  definition, a reference bound to another symbol, a local variable, an import from
  outside the workspace, a place the language cannot name the symbol by. "This file does
  not declare it" says nothing of the kind. No such reason: it is reported.
- Every answer that claims a zero carries the result, in one wording
  (`engine/include/engine/render/uses.hpp`).
- `rename` (MCP and LSP) and an `edit_symbol` that takes a name away refuse to write while
  one is left. The caller says what each is: `keep`, or `allow_heuristic`.
- It runs when asked, over the files on disk. Nothing of it is stored.

## Consequences

- Recording more in a plugin makes the list shorter and changes nothing else: a use moves
  from "unexplained" to an edge.
- A common name (`get`, `name`) in a dynamic language can list uses that mean something
  else. That is the honest state of the index; it costs the caller a look, where the
  opposite error costs a broken build.
- The cost is one read of the files that can spell the name. Numbers and the bound:
  [performance.md](../../engine/performance.md).
- A name built at run time, and a user outside the workspace, stay invisible. The answers
  say so.
- The rules read syntax, so they can be wrong, and a wrong one hides a use in silence. They
  were checked against text the scan had no part in: take names that one definition has,
  strip comments and strings with another tokenizer, and read every line left that a
  rename neither edits nor lists. Seven samples, the last four of 740 to 860 names over
  eight repositories in Python, Ruby, Go, Rust, Java, TypeScript and C++, found some
  thirty such mistakes, the last sample one; each is a case in
  `tests/engine/index/name_uses_test.cpp`. Hence the wording: "none found in the indexed
  files", never "none". The other languages have the shared rules and no such check.
- An import can give a definition another name (`export default`, `module.exports =`, Lua's
  `return`), and then no text search finds its uses. The scan lists the import itself
  (`engine/src/index/name_exports.cpp`).
- Known to be hidden still: code inside a string (a template in a heredoc), a method
  redefined on an outside constant (`def YAML.load`), and the members of a C++ class
  whose head has a macro the parser stumbles over.

## Alternatives rejected

- **A candidate edge per unexplained occurrence, at index time.** Every common word would
  fan out to every definition of it (ADR 0010 caps that at 32 for a reason), in memory and
  in the cache, for a question few symbols are ever asked.
- **A stored text index.** The scan is a substring search over mapped files the page cache
  already holds; an index of their text would outweigh the graph and have to be kept
  fresh.
- **Only warn, and write.** An agent acts on `applied`; a warning under it is read after
  the damage, if at all.
- **Match against the search index's trigrams.** They are of symbol names, not of text.
