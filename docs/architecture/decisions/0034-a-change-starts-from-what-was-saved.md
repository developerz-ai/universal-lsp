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
   and RESOLVE, but for what the summary of a file's facts says (three bits and its package) and
   two bits of a row's flags.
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
   (`analysis/src/resolve/definition_readers.hpp` has the argument, case by case). In Python it
   holds of such a member of a class alone: a module is reached where no import names it, and
   pytest hands a fixture to whoever has its name for a parameter.

6. **What one file reads of another is found from what is saved, or the file is read at the
   start.** The table below has each way there is. A new one gets a row, and a project in
   `tests/analysis/random_saves_test.cpp`.

## What one file reads of another

By the way it gets there, and how a saved file is found for it. "At the start" is every file whose
facts say that no name of it leads there (`resolve::found_by_no_name`, a bit of their summary): all
of C and C++, few of any other language.

**What decides is what a file has, not which language it is of.** Until 1.5 a list of languages did,
and it was wrong about what one file holds: `Class.new do def call` in a Ruby test has the mark of an
extension, and a README with a fence of Go says a package. Reading such a file threw, every saved
resolution was thrown away, and the next edit found it as it was. It did not take an edit of that
file: a call added in a C# file looks up a name that the README defines, and a README that calls a
name is resolved again when the definition goes. So a table has rows only for the
languages that ask it, by family, and a document's fence adds none to those.

| What is read                                                                                                                                                                                                           | By                                                                         | How a saved file gets in                                                                                                                                             |
| ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| A definition, by its name or its whole name: a global name, an autoloaded constant, the class of an association, every body of a class that is opened in several files, a second place that keeps a candidate set open | `QualifiedNames::by_name`, `by_qname`                                      | the rows of the symbol table under that name, when it is asked for                                                                                                   |
| An extension (Kotlin, C#, Dart, Scala), and a method that a Go interface asks for                                                                                                                                      | `QualifiedNames::extensions`, `interface_methods`                          | the same rows: `symbol_flags::extension`, and a method whose parent is an interface. What an extension is written on, its file says, when somebody asks for the name |
| What no other file has a name for: a method of an example group, a test by its title, a program in a string                                                                                                            | `FileRecord::is_confined`                                                  | it is not: `symbol_flags::confined` leaves it out of those rows                                                                                                      |
| Who includes or inherits a class (Ruby, Python, PHP), and who writes a member of it                                                                                                                                    | `Workspace::included`, `mixed_into`, `member_writes`                       | the files whose words have the name (`Saved::may_have`)                                                                                                              |
| A package (Java, Kotlin, Scala)                                                                                                                                                                                        | `Workspace::in_package`                                                    | `FactsSummary::package`, a hash of its name, when somebody asks for one                                                                                              |
| The class of a Kotlin file                                                                                                                                                                                             | `Workspace::file_class`                                                    | by its path; one that says another name (`@file:JvmName`) at the start                                                                                               |
| Whether two languages are in one package at all                                                                                                                                                                        | `QualifiedNames::mixed`                                                    | how many files there are of each, from the start: no file is read for it                                                                                             |
| Where constants are autoloaded from: a root, what is ignored below it, an acronym, a library, which any file may set                                                                                                   | `Autoload`                                                                 | `FactsSummary::sets_autoload`, read at the start; a file that sets one is one in thousands                                                                           |
| Which program a file is of, where its application and its parts are, which directories hold providers (`conftest.py`)                                                                                                  | `FileSet`                                                                  | it has every path from the start                                                                                                                                     |
| What a test framework hands on, by its own name, by another one, or to every test                                                                                                                                      | `Workspace::providers`                                                     | `FactsSummary::provides`: all of them when a test first asks                                                                                                         |
| A `global using` (C#), a module that a `#[path]` moves (Rust), a function with a capital in its name (PHP, which finds it by any case)                                                                                 | `QualifiedNames::project_usings`, `RustPaths::moves`, `FileRecord::folded` | at the start: few files have one                                                                                                                                     |
| Macros, `using`s, hidden names, specializations (C, C++), and what a C++ definition outside its class is a member of                                                                                                   | `CppNames`, `OwnerKinds`                                                   | at the start, every file                                                                                                                                             |
| What a Rust macro makes of the items it is given, a crate's root, an Elixir module's callbacks and structs, a Swift module                                                                                             | the record of a file that a path or a name leads to                        | the record, when the lookup gets there                                                                                                                               |
| Another file's scope: the type of a definition there, what its parameters take, its bases                                                                                                                              | `Lookup` on that file's record                                             | the record, when the lookup gets there; who resolves again when an import there moves, `each_mention` says                                                           |
| A module that a file hands on whole: `export * as api from`, a value with the type of `await import()`                                                                                                                 | `Lookup::in_exports`                                                       | the same; `pass_on` counts all of that module's exports as shown                                                                                                     |

A saved file that has one of the marks above in its facts, and was not saved with it, throws when
it is read (`check_saved`, `analysis/src/resolve/saved_files.cpp`). A name that is in no table yet
is still known to be one (`StringPool::also_finds`): the saved definitions', a package's, a class's
of a file.

## Consequences

- One changed file of 27,000: [performance.md](../../engine/performance.md) has the numbers.
- What reads a saved file at the wrong moment, or not at all, is a wrong answer that no crash
  shows. `analysis_random_saves_test` starts from a saved graph two times in three,
  `engine_one_change_test` puts a cache between any two edits, and both compare all of the graph
  with one made from nothing. A new table of the resolver has to say how a saved file gets into it
  (`Workspace::join`); one that forgets throws there for the languages that need nothing joined.
- `SaveGrowth.ACommandThatTakesInOneChangeReadsNoOtherFile` counts what a file more costs.
- Of the languages with code, C and C++ alone are still read whole at the start.
  `analysis_saved_files_test` (`SavedLanguages`) changes one file of forty in thirteen languages and
  names those that may be read for it; `analysis_plugin_saves_test` puts the samples of every official
  plugin through a save and a change, as files, in a document's fences and in a string.
- Who resolves again is found in steps that grow with the change and with what it concerns, not
  with one times the other: a generated `.d.ts` has ten thousand names
  (`tests/analysis/change_steps_test.cpp`).
- Rule 5 holds for ECMAScript, and for the crowded members of Python's classes. The others resolve
  everyone who asked for the name. `bin/qa pull` counts both: files `resolved`, and those that
  `had to`.

## Alternatives rejected

- **A daemon for every shell question.** It has the index already, and a sandbox or a CI job has
  no daemon. What one start costs would have stayed as it was.
- **A format that is searched as it lies on disk.** 0032 expected to need one. The tables the read
  model has are enough, with an index over their strings built in 20 ms.
- **To answer from the old index and say so.** It is true, and no answer to what was asked.
- **To leave crowded names out of the index.** They are what a typed receiver finds.
