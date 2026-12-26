# 0034 — A change starts from what the last index saved, not from a copy of it in memory

**Status:** Accepted
**Date:** 2026-12-25

## Context

- Going live read every file's definitions back into the resolver, built its name tables and the
  graph, and only then took in a change ([0032](0032-whole-index-work-behind-answers.md) moved that
  behind the answers of a daemon). A command of the shell is a process of its own: `ulsp sync`
  after one edit paid all of it, 11 s and 1 GB for 27,000 files, and wrote every resolution again.
- So a question on the shell answered from the index as it was saved and said, in its last line,
  that files had changed. An agent that asked for the function it had just written was told
  `status: ok` and shown forty others.
- With that gone, a second cost showed that it had hidden. A file's definitions concern whoever
  asked for their names. Of `id` or `body` that is most of a repository: a new type with an `id`
  resolved ten thousand files again, and so did `import { join } from 'node:path'`.

## Decision

1. **What is saved is read where a change comes by it** (`resolve::Saved`, `graph::SavedGraph`).
   A file's record, its names, who consulted a name, a node and its edges are in the resolver and
   the graph when somebody asks for them, not before. The cache has all of it in the read model
   and RESOLVE, but for three bits: two in the summary of a file's facts, one in a row's flags.
2. **A checkpoint copies what did not change**, RESOLVE a file at a time and the graph's edges a
   node at a time, and renumbers where files came or went.
3. **A question takes in what changed first**, for its own answer, and writes nothing. Past 256
   files it takes in those that have a word of the question, or that a frame of the trace is in.
4. **An answer while files are pending is `partial`**, whichever tool gives it
   (`render::qualify`). `ok` and `not_found` speak of the files as they are: one of the pending
   may have the name that was not found, or use the one that was.
5. **Only those that could have got to a definition resolve again for it**, in ECMAScript: through
   the class or the object it is in, or an import of its file. A name with more definitions than
   are looked through is found by no other way, so one more changes nothing. Where that is not
   certain it is everyone who asked for the name, as before
   (`analysis/src/resolve/definition_readers.hpp` has the argument, case by case).

6. **What one file reads of another is found from what is saved, or the file is read at the
   start.** The table below has each way there is. A new one gets a row, and a project in
   `tests/analysis/random_saves_test.cpp`.

## What one file reads of another

By the way it gets there, and how a saved file is found for it. "At the start" is every file of
the languages that `joins()` names, whatever changes.

| What is read                                                                                                                                                                                                           | By                                                   | How a saved file gets in                                                                                   |
| ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------- | ---------------------------------------------------------------------------------------------------------- |
| A definition, by its name or its whole name: a global name, an autoloaded constant, the class of an association, every body of a class that is opened in several files, a second place that keeps a candidate set open | `QualifiedNames::by_name`, `by_qname`                | the rows of the symbol table under that name, when it is asked for                                         |
| What no other file has a name for: a method of an example group, a test by its title, a program in a string                                                                                                            | `FileRecord::is_confined`                            | it is not: `symbol_flags::confined` leaves it out of those rows                                            |
| Who includes or inherits a class (Ruby, Python), and who writes a member of it                                                                                                                                         | `Workspace::included`, `mixed_into`, `member_writes` | the files whose words have the name (`Saved::may_have`)                                                    |
| Where constants are autoloaded from: a root, what is ignored below it, an acronym, a library, which any file may set                                                                                                   | `Autoload`                                           | `FactsSummary::sets_autoload`, read at the start; a file that sets one is one in thousands                 |
| Which program a file is of, where its application and its parts are, which directories hold providers (`conftest.py`)                                                                                                  | `FileSet`                                            | it has every path from the start                                                                           |
| What a test framework hands on, by its own name, by another one, or to every test                                                                                                                                      | `Workspace::providers`                               | `FactsSummary::provides`: all of them when a test first asks                                               |
| Two languages in one package: the class of a file, whether both are there at all, accessors                                                                                                                            | `QualifiedNames::file_class`, `mixed`                | at the start                                                                                               |
| The macros that items are given to, and what a macro writes (Rust, C, C++)                                                                                                                                             | `RustPaths`, `CppNames`                              | at the start                                                                                               |
| The class a C++ test runs in, a module's callbacks and structs (Elixir), an extension, a package                                                                                                                       | the tables of those                                  | at the start                                                                                               |
| Another file's scope: the type of a definition there, what its parameters take, its bases                                                                                                                              | `Lookup` on that file's record                       | the record, when the lookup gets there; who resolves again when an import there moves, `each_mention` says |
| A module that a file hands on whole: `export * as api from`, a value with the type of `await import()`                                                                                                                 | `Lookup::in_exports`                                 | the same; `pass_on` counts all of that module's exports as shown                                           |

A saved file that has one of the marks above in its facts, and was not saved with it, throws when
it is read (`check_joins`).

## Consequences

- One changed file of 27,000: [performance.md](../../engine/performance.md) has the numbers.
- What reads a saved file at the wrong moment, or not at all, is a wrong answer that no crash
  shows. `analysis_random_saves_test` starts from a saved graph two times in three,
  `engine_one_change_test` puts a cache between any two edits, and both compare all of the graph
  with one made from nothing. A new table of the resolver has to say how a saved file gets into it
  (`Workspace::join`); one that forgets throws there for the languages that need nothing joined.
- `SaveGrowth.ACommandThatTakesInOneChangeReadsNoOtherFile` counts what a file more costs.
- Of the languages with code, all but JavaScript and TypeScript (a page's script too), Python,
  Ruby and Lua are still read whole at the start. Most have files that are found by a package, a
  crate, a header or an extension's receiver: Java, Kotlin, Go, Rust, C, C++, C#, PHP, Swift,
  Elixir. The rest (Dart, Scala, Haskell and others) wait for somebody to show that they need
  not be (`joins()`, `analysis/src/resolve/saved_files.cpp`).
- Who resolves again is found in steps that grow with the change and with what it concerns, not
  with one times the other: a generated `.d.ts` has ten thousand names
  (`tests/analysis/change_steps_test.cpp`).
- Rule 5 holds for ECMAScript alone. The others resolve everyone who asked for the name.

## Alternatives rejected

- **A daemon for every shell question.** It has the index already, and a sandbox or a CI job has
  no daemon. What one start costs would have stayed as it was.
- **A format that is searched as it lies on disk.** 0032 expected to need one. The tables the read
  model has are enough, with an index over their strings built in 20 ms.
- **To answer from the old index and say so.** It is true, and no answer to what was asked.
- **To leave crowded names out of the index.** They are what a typed receiver finds.
