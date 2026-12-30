# 0036. A move of a file is a `rename` of its path, planned over two layouts

**Status:** Accepted

## Context

An agent that moves a file does `git mv` and then repairs the imports by text search. That costs many
calls and misses what a search for the path does not show: an alias of `tsconfig.json`,
`from app import till`, the name a package's `exports` give. The index knows every import and the
file it leads to. Editors ask the same before they move a file (`workspace/willRenameFiles`).

## Decision

- **No tool of its own.** `rename` takes a path as `handle` and the new path as `new_name`. A tool
  costs every session its description, whether it moves a file or not, and preview, `apply`, `keep`,
  the refusals and the audit line are `rename`'s already.
- **Two layouts, one resolver.** Every import of every file is resolved among the files as they are
  and among them as they would be, by the resolver's own rules
  (`analysis/resolve/import_files.hpp`). One that would lead elsewhere is stale: not only who
  imports the moved file, but who would import it by accident at its new place, and what it imports
  itself.
- **A spelling is an offer, the resolver decides.** What a language's file of the plan
  (`engine/src/edit/move_script.cpp`, `move_python.cpp`, `move_paths.cpp`) says are candidates that
  keep the style, best first. The first that leads to the right file is taken. Where our resolver
  forgives more than a compiler does (`./till.js` for `till/index.ts`), the plan is stricter.
- **The proof is a part of the operation.** The edited text is extracted again and what it imports is
  resolved among the files as they will be. One import that leads elsewhere takes the edit of that
  file back and is told. So nothing has to be undone after a write.
- **New files first, old files last** (`engine/edit/move_files.hpp`). Between, both are there and
  every import finds one of them. A process that dies half way leaves a workspace that works, and
  the same call goes on, for a new file that holds the planned text counts as done. No journal.
  An old file is taken into a `.ulsp-tmp-*` directory before it goes, as every edit is staged, and read
  there: a save made since goes back.
- **A directory is a list of files.** It goes the same way, with what is not indexed in it, so a
  target directory that is there already is filled, and one file that is taken there refuses all.
- **Where the place says what a file declares, it is refused** with what else has to change: a Java,
  Kotlin or Scala package, a Go package, a Rust module, a class under PSR-4, a constant under
  Zeitwerk. A move that leaves that as it was is allowed (`till.go` to `desk.go`).

## Consequences

- `rename` reads all imports for each move: two resolutions for each, and no parse but of the files it
  edits.
- A string that names the file and is no import (`jest.mock("./till")`, a list in `CMakeLists.txt`) is
  listed and not written: only its reader knows what it is.
- `git` is not told: it sees a rename by the content, as after `mv`.

## Alternatives rejected

- **`rename(2)` and then the edits.** One step for the file, and every import is broken until the last
  edit: a crash between leaves a project that does not build.
- **Rewriting what the graph's `imports` edges name.** An edge is of a file, not of a statement; a
  component's script has none; and no edge says that an import of `./till` would be taken over by the
  file that moves in beside `till/`.
- **Asking the index after the write.** It answers once the watcher has reported and the files are
  parsed, and a wrong answer would come when the text is already on the disk.
- **Changing the `package`, the `mod` or the constant too.** That is a rename of what the file
  declares, with every use of it: `rename` by its handle does it, and says itself what is not proven.
