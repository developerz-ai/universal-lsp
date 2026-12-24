# 0031 — What git tracks outranks what a directory is called

**Status:** Accepted
**Date:** 2026-12-22

## Context

- Directories were left out by name: `deps/`, `vendor/`, `build/`, `dist/`, `target/`,
  `generated/`, `external/` and more. In a large private monorepo that dropped 663
  hand-written files under one directory called `deps`. Every "who calls this" about them
  was a wrong zero, and nothing said so.
- A name is a guess. `.git/index` is a fact, and a file the engine can read without git
  (ADR 0003).
- Measured on 77 repositories, by what git tracks under such a name:

  | Name                                       | Repositories | What it was                                                                                          |
  | ------------------------------------------ | ------------ | ---------------------------------------------------------------------------------------------------- |
  | `deps`                                     | 4            | written by hand in 3; in 1 a Mix dependency tree, committed (1515 files)                             |
  | `vendor`, `third_party`                    | 17           | in 11 a `.keep` alone; where there is source, written by hand in 3 and copied in 2; 39 files at most |
  | `build`, `target`, `dist`, `generated`     | 11           | scripts, icons, documents; compiled output in 1 (30 files)                                           |
  | `node_modules`                             | 1            | committed by accident (2391 files)                                                                   |
  | one of them, neither tracked nor ignored   | 0            | -                                                                                                    |
  | source git tracks and `.gitignore` matches | 0            | -                                                                                                    |
  | `linguist-*` lines in `.gitattributes`     | 18           | lock files, snapshots, recorded fixtures; in 1 also 1767 icon components                             |

## Decision

The first of these with an opinion decides (`workspace::Config::verdict`, the one place):

1. `[index] exclude` in `ulsp.toml`.
2. Never source, whatever git tracks: `.git/`, other version control, tool state, an
   editor's leftovers.
3. `.gitattributes`: `linguist-vendored` and `linguist-generated` are the repository's own
   statement. Left out, and reported.
4. The directory's name.
   - `node_modules/`, `Pods/`, `.venv/` and their like are a tool's own name. Nobody writes
     code there: left out even when it is committed, and reported.
   - `deps/`, `vendor/`, `build/`, `generated/`, `external/` and their like are words: left
     out while git tracks no file there, and reported.
   - Three facts keep one of those out although something in it is tracked. `deps/` beside
     `mix.exs` is where Mix puts what it fetches. A submodule in such a directory is another
     repository. A `vendor/`, `third_party/`, `external/` or `extern/` of more than 200
     files is a copy large enough to cost what copies cost: watches, and rankings full of
     somebody else's code.
5. git's ignore rules, which hide no file git tracks.

An `@generated` banner no longer keeps a file from being parsed: generated code calls and
is called.

"Reported" means: `ulsp init`, `status`, `doctor`, MCP `status` and every `--json` answer
name the directory, how many files git tracks in it, how many of those can hold a caller,
and the `ulsp.toml` line that brings it back. Every answer's `index:` line carries the
number while it is not zero.

`.git/index` is read again when it is another file than before: at a walk, after a batch
of changes, and by `settle`, so by every request. A list that decides differently is one
walk. One that cannot be read leaves the last list standing, or the names alone, and is
reported.

## Consequences

- The large monorepo went from 24 682 files to 25 345, exactly the 663, with 687 watches
  for 686 and a peak of 1685 MB for 1631 while indexing. Opening it and walking the disk
  costs the same (2.4 to 2.7 s of CPU, a dev build).
- The committed output of a build is indexed, and ranks low (`path_flags`). A repository
  that wants it out says `exclude = ["/dist/"]`, once.
- A new directory called `deps/` is out until `git add`. It is reported from the start.
- Memory: the paths git tracks, about 50 bytes each, for as long as a workspace is loaded.
  Reading the list of 25 777 files took 11 ms, one of 2 553 files 0.3 ms.
- A repository inside the workspace that is not a submodule has an index of its own, which
  is not read: names decide there.

## Alternatives rejected

- **Index everything git does not ignore.** One of the 77 repositories has a
  `node_modules/` of 2391 files committed by accident, and any `build/` nobody ignored
  yet would cost a watch per directory.
- **`vendor/` and `third_party/` always out, because they are vendored by convention.** In
  the repositories measured it would leave out more hand-written files than copied ones,
  and save nothing: none of them has more than 39 files.
- **Tell a copy by what is in it** (a licence, a manifest of its own). It is a second guess
  on top of the first: packages of a monorepo have both.
- **Keep the names and only report.** The answer stays wrong until somebody reads the
  report and edits a file.
- **Run `git ls-files`.** ADR 0003.
