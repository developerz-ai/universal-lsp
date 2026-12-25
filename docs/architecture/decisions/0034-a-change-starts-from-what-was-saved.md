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
   the graph when somebody asks for them, not before. The format of the cache is as it was: the
   read model and RESOLVE have all of it.
2. **A checkpoint copies what did not change**, RESOLVE a file at a time and the graph's edges a
   node at a time, and renumbers where files came or went.
3. **A question takes in what changed first**, for its own answer, and writes nothing. Past 256
   files it takes in those that have a word of the question, or that a frame of the trace is in.
4. **A name not found while files are pending is `partial`.** `ok` and `not_found` speak of the
   files as they are.
5. **Only those that could have got to a definition resolve again for it**, in ECMAScript: through
   the class or the object it is in, or an import of its file. A name with more definitions than
   are looked through is found by no other way, so one more changes nothing. Where that is not
   certain it is everyone who asked for the name, as before
   (`analysis/src/resolve/definition_readers.hpp` has the argument, case by case).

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
