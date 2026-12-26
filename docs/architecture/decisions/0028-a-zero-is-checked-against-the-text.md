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
- A file of another language is read too when it can use the name: a page a script's
  function, any code a style sheet's class (`engine/src/index/name_pages.hpp`). Where such a
  name can stand is all that is known there, so what stands there is reported.
- A rule that drops an occurrence has to say what it means instead: a comment, another
  definition, a reference bound to another symbol, a local variable, an import from
  outside the workspace, a place the language cannot name the symbol by. "This file does
  not declare it" says nothing of the kind. No such reason: it is reported.
- Every answer that claims a zero carries the result, in one wording
  (`engine/include/engine/render/uses.hpp`).
- `rename` (MCP and LSP) and an `edit_symbol` that takes a name away refuse to write while
  one is left. The caller says what each is: `keep`, or `allow_heuristic`.
- It runs when asked, over the files on disk. What is stored is a filter per file, one byte
  for each word its code has (`analysis/include/analysis/extract/code_words.hpp`, in the
  FACTS entry): an answer leaves a file closed whose filter has none of the names, **and**
  whose size, mtime, change time and inode are still those it was indexed with. That the index
  calls itself complete is not enough: the watcher may not have told of a save yet. A file
  changed within two seconds of being indexed is read until it was looked at once more, as git
  does it.
- What is written on the strength of the scan (`rename`, `edit_symbol`) reads every file.
- `explore` is about more than the zero. It parses 64 KiB of files for it, says how many it
  did not read, and never calls that a zero; `relations` has no such bound.
- **2026-12-24:** the same holds beside a proven caller. Of 60 called methods each of two Rails
  repositories, 31 and 26 had a use no edge explains, and the first proven caller hid it.
  `relations`, `symbol`, `explore` and `trace_to_symbols` tell of them, in the same words, and say nothing
  when there are none. `impact` says that it did not look: its limit is 2 ms on a repository
  where asking the disk of each file takes 15.
- **2026-12-25:** a number of tests is such a zero too. `impact` and `explore` said "0 tests" of a
  method that three lines of a test file call, and an agent changed it without running them. They
  look for the name in test files now, and say `proven`, `possible` or `unknown`, never a bare
  number ([mcp.md](../../engine/mcp.md#what-is-known-of-the-tests)). They claim no zero, so they go
  by what the index has beside the facts of each file, its words and whether a test is in it, ask
  the disk of none, and parse at most 256 KiB.
  `impact` still says of the other files that it did not look.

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
- **A stored text index**, of which word stands where. It would outweigh the graph. Which
  files to open is all the scan needs to know, and that is a byte a word.
- **Only warn, and write.** An agent acts on `applied`; a warning under it is read after
  the damage, if at all.
- **Match against the search index's trigrams.** They are of symbol names, not of text.
