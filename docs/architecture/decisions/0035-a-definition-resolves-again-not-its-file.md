# 0035. What resolves again is the definition that asked, not its file

**Status:** Proposed, for 1.6. Nothing of it is built. Its second part changes the cache format, once.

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

How much of that is for nothing, `bin/qa pull` counts: files `resolved` again, and those that `had to`,
since their edges say something else afterwards.

| Project   | Resolved | Had to |     |
| --------- | -------- | ------ | --- |
| rails     | 3,673    | 2,067  | 56% |
| laravel   | 3,334    | 379    | 11% |
| django    | 2,034    | 105    | 5%  |
| tokio     | 870      | 321    | 37% |
| okhttp    | 602      | 60     | 10% |
| hono      | 489      | 127    | 26% |
| phoenix   | 482      | 36     | 7%  |
| alamofire | 127      | 83     | 65% |
| rack      | 100      | 38     | 38% |
| gin       | 72       | 36     | 50% |

The files of "had to" are too many: it was counted from the older commit, so with those that only the two
edits before the pull concerned, and "resolved" from after these edits. `bin/qa pull` counts both from
there since. This column is to be measured again before anything here is built.

So there are two problems. In rails most files had to, for one call among many: the file is right and
its size is wrong. In django, laravel, okhttp and phoenix nine of ten files are the wrong ones.

**A build file** is why laravel, phoenix, hono and tokio resolve all they have: a `package.json`, a
`composer.json` or a `Cargo.toml` of theirs changed, and any change marked every file. For the first
two it was a version, which is compared since (`ProjectConfig::set`). hono gets a new `tsconfig.json`
in a directory of fixtures and tokio another dependency: those still mark all, though neither is of
most files.

**A name is asked about four ways**, and any of them is enough. This is what was got wrong first. By
the names of definitions alone, django was estimated at 1,330 files, and at 530 if a member of a class
with a crowded name (`name`, `__init__`) concerned only those who asked for the class. That rule was
built and measured: 2,031 files for 2,034, in the same time, and it was taken out. A model of all that
a change asks about, from the syntax trees of both commits, gives 2,033 and 2,032:

| What changed in django, and whose name is asked about    | Files that have the name |
| -------------------------------------------------------- | ------------------------ |
| a parameter, by its row among all parameters of the file | 1,917                    |
| an import that binds a name                              | 1,229                    |
| a class and its bases                                    | 1,167                    |
| a member of a class, its name crowded                    | 1,076                    |
| any other definition                                     | 390                      |

They are mostly the same files, so no rule alone wins much. In the same model, 1,840 files are left
when a parameter is asked about together with its function; 1,607 if crowded members brought nobody
as well; 1,374 if imports did not either; 480 without the bases too. A real rule stays above the last
three.

## Proposal

First the questions, which need no format, then the unit, which does.

**Questions no wider than who can be concerned**, all four or none, by the pattern of rule 5 of
[ADR 0034](0034-a-change-starts-from-what-was-saved.md) (those who asked for this name and for what it
is reached through):

- A parameter concerns a keyword label of its name in a call of its function, so whoever asked for
  both. And its row in the file is no part of it: one parameter more in the first function makes
  every one below it another (`KeywordParameter`), and asks about `name` and `value`, which no edit
  touched.
- An import that binds another name: the rule of ECMAScript (`dependents_of_bindings`), with the
  argument for each language.
- A class with a base: who asked what is below that base, not whoever asked for `TestCase`.
- A crowded member of a class: the rule that was built (`b4ae9b0a`), with its tests.

`tests/analysis/crowded_members_test.cpp` has the ways past such a rule for members.

**The unit:**

1. **The unit is the definition around a reference.** An edge has it already (`from_def`), a file's
   edges are sorted by it, and `Outcome`s of one unit touch no edge of another. What stands outside
   of any definition is a unit too.
2. **A file says which of its units consulted a name**, where it says today that it did
   (`FileResolution::consulted`). A name that changes marks units; a file that changed itself, or
   whose imports did, is marked whole.
3. **What no unit can be named for marks the file whole**: its imports, what a framework hands to
   all (`Providers::to_all`), and at first C and C++, where one definition is spread over files and
   an include brings more than names.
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

1. The questions, on django: `resolved` from 2,034 to below 700 with `had to` at 105 and no edge
   other than a fresh index has, or stop. About a second of its 4.4 s of CPU is all there is to win.
2. Units in memory, no format: a daemon has them after its first resolve. The guard, the caches one
   by one. Measured on rails, which is who needs it; if the resolve does not halve, stop.
3. The format: RESOLVE has the units of each name and the counts by unit. How much larger that makes
   it is not known; measured before it is decided, against the size budgets of `cache_test.cpp`.

## Alternatives rejected

- **Resolving in parallel.** Every lookup writes to tables that all share (names interned, caches,
  files read on demand). It would spend the same CPU in less time, and a pull is often beside a build.
- **A search index in parts**, so that a checkpoint writes only what changed. Saving and building it
  is 3.4% of the instructions of django's pull. Every search would merge the parts.
