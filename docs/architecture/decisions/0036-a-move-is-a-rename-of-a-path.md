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
  forgives more than a compiler or a runtime does, the plan is stricter: `./till.js` for
  `till/index.ts`, a name that a package's `exports` close with `null`, a module called like one of
  Python's library. A bare name that becomes a path has its ending where Node wants one (`module` or
  `moduleResolution` of the tsconfig, an `.mjs`, `"type": "module"`) or the file's other imports have it:
  the style of `@app/till` does not say that. What the `*` of a package's name is, is read off each
  target with its ending (`./dist/*.d.ts`), and of the names that lead there those come first that have
  an ending, or none, as the old one: a resolver that knows `dist/other.ts.js` for a build of
  `other.ts` has proven nothing.
- **What the resolver cannot place is compared by its name.** It does not read every place where a
  name for a path is made: a bundler's aliases, a `tsconfig.base.json`, Python's source roots. An
  import that leads nowhere and whose path is the end of a moved file's stops the move as one that no
  spelling keeps does. One word (`import debug`) is a package's as often as not: listed, no more
  (`engine/src/edit/move_doubts.cpp`).
- **The proof is a part of the operation.** The edited text is extracted again and what it imports is
  resolved among the files as they will be. One import that leads elsewhere takes the edit of that
  file back and is told. So nothing has to be undone after a write.
- **New names first, old names last** (`engine/edit/move_files.hpp`). Between, both are there and
  every import finds one of them. A file that cannot be written takes those before it back, and the
  new names go. A process that dies half way leaves a workspace that works, and the same call goes on,
  for a new name that holds the planned text counts as done. No journal.
- **A file whose text stays gets a second name, and is not copied**: `link(2)`, `CreateHardLinkW`. It
  takes no target that is there, as the copy did not, and a kill between leaves two names of one file.
  A process that has it open goes on writing to it: after a copy, all that SQLite commits is in a file
  that nobody finds again. Its other names, attributes, times and owner stay for the same reason. Where
  there are no links (FAT, some mounts, `fs.protected_hardlinks`, too many of them) it is renamed as the
  last thing, without replacing: `renameat2(RENAME_NOREPLACE)`, `renameatx_np(RENAME_EXCL)`,
  `MoveFileExW`. For a moment the importers are ahead of it then. A file system that knows none of these
  gets a look and a plain rename. Between two file systems it is a copy, and the answer says so.
- **Windows lets nobody take a name of a file away that a process has open**, unless that shares it.
  Refusing the move for that would let a log that is written to stop a directory, so both names stay, of
  one file, and are told. It is waited for once for a second, not for each file. Without links there is
  no second name to fall back on, so there it is asked before anybody is written. Which file a name is
  of, 128 bits say there (`FILE_ID_INFO`): on ReFS 64 are not enough, and a number that stands for "not
  known" is taken for none.
- **An old file goes in one place, by a proof that is made without it** (`take_away` in
  `engine/src/edit/move_entries.cpp`). It is taken into a `.ulsp-tmp-*` directory first. With it out of
  its place the new name is read: reached by directories alone, and the same file still (device and
  inode, on Windows volume and file id), or another one with the planned text. Else the old one goes
  back and the answer says so: somebody saved over it by a rename, and that save is what is new. A path
  proves nothing: `lib -> src` makes `lib/till.ts` the file that is about to go.
  Two spellings of one entry (`Till.ts`, `till.ts`) are renamed instead, a name at a time, and the
  name is read back.
- **The directory of an old file that is out of its place is named by both texts**, their hashes. So a
  call after a kill finishes that file or puts it back without the plan of the one that was killed.
  What is staged beside has the process in its name, and is cleared when that one is dead and it holds a
  text that the plan writes, or the beginning of one. Another edit may be at work there, and an old text
  may be the one copy of a save: such a directory stays, and the answer names it.
- **Two processes that move the same files do not wait for each other.** Their caches may be apart, so
  there is no lock that both know. What one takes back while the other relies on it, that one finds gone
  at its end and puts there again, a few times, and says what is left.
- **A directory is a list of files.** It goes the same way, with what is not indexed in it, so a
  target directory that is there already is filled, and one file that is taken there refuses all.
  The directories are made with the mode of the old ones, empty ones too.
- **A script's declarations go along.** `till.d.ts` beside `till.js` is what an import of either finds,
  so the two are one thing to move, and the declarations alone are refused. So are `till.pyi` and
  `till.py`.
- **Where the place says what a file declares, it is refused** with what else has to change: a Java,
  Kotlin or Scala package, a Go package, a Rust module, a class under PSR-4, a constant under
  Zeitwerk. A move that leaves that as it was is allowed (`till.go` to `desk.go`).

## Consequences

- `rename` reads all imports for each move: two resolutions for each, and no parse but of the files it
  edits.
- A string that names the file and is no import (`jest.mock("./till")`, a list in `CMakeLists.txt`) is
  listed and not written: only its reader knows what it is. So is a string of the moved file that named
  something from the old place, and a symbolic link to what moves.
- A move is stopped by an import that may be of something else: `keep` gets past it. The other way round
  it was silent, and the build broke.
- `git` is not told: it sees a rename by the content, as after `mv`.

## Alternatives rejected

- **`rename(2)` and then the edits.** One step for the file, and every import is broken until the last
  edit: a crash between leaves a project that does not build.
- **Rewriting what the graph's `imports` edges name.** An edge is of a file, not of a statement; a
  component's script has none; and no edge says that an import of `./till` would be taken over by the
  file that moves in beside `till/`.
- **Taking the target for done because it holds the text.** The first version did, and removed the only
  copy where the two paths were one file.
- **Copying every file.** The second version did, and a directory with a database that a server had open
  lost all that was written from then on.
- **Asking the index after the write.** It answers once the watcher has reported and the files are
  parsed, and a wrong answer would come when the text is already on the disk.
- **Changing the `package`, the `mod` or the constant too.** That is a rename of what the file
  declares, with every use of it: `rename` by its handle does it, and says itself what is not proven.
