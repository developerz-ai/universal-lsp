# 0035. What resolves again is the definition that asked, not its file

**Status:** Proposed, for 1.6. Nothing of it is built. It changes the cache format, once.

## Context

After a pull `ulsp sync` reads the files that changed, then resolves again every file that asked for
a name that came, went or changed. The first is work nobody can save. This is about the second.

CPU of a pull and of a first index (`bin/qa pull`, one run on one machine), with the share of the
bytes that changed. "Left over" is what the pull costs past its share of the bytes:

| Project | Files changed | Bytes changed | CPU of the first index | CPU of the pull | Left over |
| ------- | ------------- | ------------- | ---------------------- | --------------- | --------- |
| rails   | 22%           | 52%           | 27.5 s                 | 19.8 s (72%)    | 5.6 s     |
| laravel | 34%           | 64%           | 11.3 s                 | 9.5 s (84%)     | 2.2 s     |
| django  | 3%            | 19%           | 14.2 s                 | 4.4 s (31%)     | 1.8 s     |
| okhttp  | 8%            | 28%           | 5.2 s                  | 2.2 s (43%)     | 0.7 s     |
| tokio   | 14%           | 38%           | 5.2 s                  | 2.7 s (52%)     | 0.7 s     |

`Resolver::resolve_file` has 25% of the instructions of the pull of rails and 23% of django's.

How much of that is for nothing was estimated from the text of the two commits: a file is resolved
again when it has a word that is the name of a definition that came or went.

| Project | Files resolved again, of all | Of the words in the unchanged ones, those that are such a name |
| ------- | ---------------------------- | -------------------------------------------------------------- |
| rails   | 3,531 to 3,765 of 4,081      | 20%                                                            |
| laravel | 2,259 to 2,803 of 3,240      | 4%                                                             |
| django  | 1,329 to 1,500 of 2,943      | 2%                                                             |
| tokio   | 692 to 725 of 824            | 4%                                                             |

Two estimates, by what counts as a definition in a text. A file with the word may never have asked
for it, and one without it may have, through a type or a base: neither is a count. `resolved` and
`had to` of `bin/qa pull` are, and come before any of this is built.

Rule 5 of [ADR 0034](0034-a-change-starts-from-what-was-saved.md) makes fewer files resolve. It does
little for rails, where `new`, `value` and `with` have few enough definitions that one more is a new
candidate for whoever calls it. There the file is right and its size is wrong: one call in it has
another answer, and all of its calls are looked up.

## Proposal

1. **The unit is the definition around a reference.** An edge has it already (`from_def`), a file's
   edges are sorted by it, and `Outcome`s of one unit touch no edge of another. What stands outside
   of any definition is a unit too.
2. **A file says which of its units consulted a name**, where it says today that it did
   (`FileResolution::consulted`). A name that changes marks units; a file that changed itself, or
   whose imports did, is marked whole.
3. **What no unit can be named for marks the file whole**: its imports, what a framework hands to
   all (`Providers::to_all`), and at first C and C++, where
   one definition is spread over files and an include brings more than names.
4. **The counts are kept by unit** (`parked`, `over_cap`, `external`), or a part of a file cannot be
   counted again without the rest.
5. **A cache that outlives one reference gives back the names it rests on**, each time it answers.
   `Workspace::written_answers` does (`asked`). Most do not: they note a name when they are filled,
   which is enough while all that is noted goes to one file. Among them are `RubyLookup::members_`,
   `order_` and `bases_of_`, `PythonSuper::orders_` and `selves_`, and `Workspace::bases_proven`.

Point 5 is the work and the danger. A cache that is missed gives a stale answer, in silence. So the
guard comes first: where `stops_at()` does (a debug build), a file that is resolved in part is also
resolved whole, and the two have to say the same. `random_saves_test`, `one_change_test` and
`bin/qa pull` then look for the caches that were missed.

## Order, and where to stop

1. The exact counts, for the ten projects. If `had to` is near `resolved`, stop.
2. Units in memory, no format: a daemon has them after its first resolve. The guard, the caches one
   by one. Measured on `rails` and `django`; if the resolve does not halve, stop.
3. The format: RESOLVE has the units of each name and the counts by unit. How much larger that makes
   it is not known; measured before it is decided, against the size budgets of `cache_test.cpp`.

## Smaller, and apart from it

- **An import that binds another name** resolves everyone who asked for that name, in all languages
  but ECMAScript (`dependents_of_bindings`). A Kotlin or PHP file that imports a much used class pays
  for all its users. The rule of ECMAScript would do; it needs the argument for each language.

## Alternatives rejected

- **Resolving in parallel.** Every lookup writes to tables that all share (names interned, caches,
  files read on demand). It would spend the same CPU in less time, and a pull is often beside a build.
- **A search index in parts**, so that a checkpoint writes only what changed. Saving and building it
  is 3.4% of the instructions of django's pull. Every search would merge the parts.
- **Fewer definitions looked through** (32 for 128): django 408 files for 529 by the same estimate,
  and paid for with candidates that an answer no longer names.
