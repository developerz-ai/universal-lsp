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
  new names go. The old file of one that cannot go back, or that somebody removed after it was written, is
  the only one there is of it: it is kept, and the answer has its path. A process that dies half way leaves a workspace that works, and the same call goes on:
  [the states](#what-is-on-the-disk-when-a-call-is-killed).
- **The record is the name of the staging directory**, and no journal beside it
  (`engine/src/edit/staging_record.hpp`): what it is for, a hash of both texts, of the file's name and of
  the way to the other file of the move, the process and when that was started. One `mkdir` writes it whole, before what it speaks of. What is found later is ours,
  and may go, only by it. The first versions asked for a prefix and for equal bytes. They removed a
  user's own `.ulsp-tmp-notes/`, the last copy of a file whose new text somebody had deleted, and an
  executable script for one with the same text and another mode.
- **A file whose text stays gets a second name, and is not copied**: `link(2)`, `CreateHardLinkW`. It
  takes no target that is there, as the copy did not, and a kill between leaves two names of one file.
  A process that has it open goes on writing to it: after a copy, all that SQLite commits is in a file
  that nobody finds again. Its other names, attributes, times and owner stay for the same reason.
  Between two file systems it is a copy, and the answer says so.
- **Where a file can have no second name** (FAT, some mounts, `fs.protected_hardlinks`, too many of
  them) one that is indexed is copied, so that its new file is there before an importer is written, as
  everywhere. One that is not indexed, a log or a database, may be written to by who has it open, and is
  renamed. Then it has one name at a time. So that no import is ahead of it or behind it, that is done
  only if nothing that is written or moves has its name in it; else the move is refused, and says to
  move that file by hand first.
- **Nothing is renamed over what is there**: `renameat2(RENAME_NOREPLACE)`, `renameatx_np(RENAME_EXCL)`,
  `MoveFileExW`, and where the kernel has no such rename a second name, of which the old one is taken
  away. That is done to what is in a staging directory alone: from a name that everybody sees, the second step
  would take what an editor has renamed over it since the first. A disk that has neither (exFAT on macOS, some FUSE mounts) is refused, and both paths are as
  they were: a look and a plain rename lose what somebody saves between the two. Whether a disk has it,
  only doing it tells. So the disk of a file that is copied to another one is tried with a file of ours
  first: an old file that is out of its place has to be able to go back.
- **A file is written over by a swap in one step** (`RENAME_EXCHANGE`, `RENAME_SWAP`, `ReplaceFileW`): what
  comes out is compared with what the edit was planned on, and goes back when it differs.
- **Where the disk has no swap, by steps that take nobody's name** (`swap_by_link`): NFS, sshfs, a drive of
  Windows under WSL. The file is renamed into our directory, whatever it is by then, and compared there. The
  new one gets the name by a link, which fails where somebody has saved meanwhile: theirs stays, and the
  call says that the file changed. Another text than the planned one goes back by a link too, and where that
  fails for a later save it is kept and named. A version made a second name of the old file first and
  renamed the new one over it: the second name was of the file before a save in between. The price is that
  nothing has the name for a moment. A call that is killed then leaves the file in `w`, under its name and
  beside the new text (`.ulsp-tmp-new`), and the next call that writes puts it back. That a second name is
  possible is tried before the file is taken out.
- **A disk that has neither is not written to** (exFAT, some mounts): a rename over the file would lose what
  somebody saves right before it. The answer says so.
- **Who has the old file open for writing keeps it.** A save in place is a handle that is open till its last
  byte, and with another file under the new name that byte would be lost. With the old file out of its
  place nobody gets a new handle, and Linux (a lease) and Windows (the sharing mode) say whether there is
  one: then it goes back, and is told. macOS does not say it, nor does every network disk, nor Linux to
  an account of a file that another one owns: there such a
  write is lost that comes once the old text was read for the last time. NFS and SMB answer to a lease
  whether the server has made a promise, and not whether there is a writer: of them nothing is asked. The
  same is asked of the new file before an edit is taken back: who has that open keeps it, and the old one is
  kept beside it and named.
- **No move and no edit reaches what version control keeps** (`engine/edit/closed_places.hpp`). `tools` to
  `.git/hooks` was a move like any other, and the next commit ran it: whoever lets an agent move files had
  let it run programs. The name is compared in any case, and a directory with `objects`, `refs` and a
  `HEAD` that names a branch or a commit is a repository whatever it is called, the workspace itself too. A checkout that `git worktree add` has put
  in such a one has a `.git`, and is moved and edited like any other. `rename` refuses such a path before it plans, `replace_files` blocks
  such a file for each tool that writes. Files that run code and are the project's own (`.husky/`,
  `package.json`, a `.envrc`) are moved and edited like all others: they are what the tools are for.
- **What is done to a directory is done to the one that was reached from the root by directories
  alone**: by a handle on Linux and macOS (`openat2(RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS)`, or a step at
  a time), and on Windows by holding it open, which keeps it and all on the way to it from being
  renamed. A directory that becomes a link after the plan leads no write out of the workspace.
- **Windows lets nobody take a name of a file away that a process has open**, unless that shares it.
  Refusing the move for that would let a log that is written to stop a directory, so both names stay, of
  one file, and are told. It is waited for once for a second, not for each file. Without links there is
  no second name to fall back on: a log that is open stops the move there, before an importer is written.
  Which file a name is of, 128 bits say there (`FILE_ID_INFO`): on ReFS 64 are not enough, and a number
  that stands for "not known" is taken for none.
- **An old file goes in one place, by a proof that is made without it** (`take_away` in
  `engine/src/edit/move_entries.cpp`). It is taken into a `.ulsp-tmp-o*` directory first. With it out of
  its place the new name is read: reached by directories alone, and the same file still (device and
  inode, on Windows volume and file id), or another one, of this move, with the planned text. Else the
  old one goes back and the answer says so: somebody saved over it by a rename, and that save is what
  is new. A path proves nothing: `lib -> src` makes `lib/till.ts` the file that is about to go.
  Another one has to be the one that was put there, by device, inode, size and time, and the two have to have
  one owner, group, mode and access list: one of somebody's own with the same text has a mode and names of its
  own, and a `chmod` is no save. So it is for the new file of a move that is taken back.
  Two spellings of one entry (`Till.ts`, `till.ts`) are renamed instead, a name at a time, and the
  name is read back.
- **A file at the new path with the planned text is in the way**, unless it is one more name of the old
  file or a record says that a call which was stopped has put it there. The two have a mode, an owner
  and other names each, and which of them is wanted, only their owner knows. All that are in the way are
  told at once.
- **Two processes that move the same files do not wait for each other.** Their caches may be apart, so
  there is no lock that both know. Each step takes a name that is free or none, so the second one finds
  the first one's file in its way. Where both gave the old file its second name, and one takes that
  back, the other finds it gone at its end and puts it there again, a few times, and says what is left.
  An old name that is gone when its turn comes is told, never taken for our own work: two servers that
  moved one file to two places both said `applied`, and it was one file by two names. Which file it was is
  known from the start, so a walk finds where the other one has put it. The answer is an `error` then; with
  nothing found (a removal, the same move, a copy with another text) it is `applied`, and says so.
  A record whose process runs is left alone by all others; one of this process counts for as long as
  the call that made it (`InHand`), for in a container each process has the number of the one before.
  A number is of a PID namespace, and two containers have the same ones: on Linux the record has that too
  (`/proc/self/ns/pid`), and who made one in another namespace is not known, which is neither at work nor gone.
  What is in that one stays, and is told.
  Where another process has that number by now, the same call would never go on: so the record has the start
  of its process too (`process_start.hpp`: `/proc/<pid>/stat` and the start of the machine, `kinfo_proc`,
  `GetProcessTimes`). Where the system does not tell it, a number that is in use counts as at work.
- **A directory is a list of files.** It goes the same way, with what is not indexed in it, so a
  target directory that is there already is filled, and one file that is taken there refuses all.
  The directories are made with the mode, the owner, the group and the access list of the old ones, empty ones too. A
  new directory has the group of the one it is in where that has the set-group-id bit, and on macOS always,
  and its default list: with the mode alone, files that everybody may read would be open to that group. Where
  this account cannot give a directory the old group or the old owner, and that may do more or less than everybody, the
  move is refused. So it is on Linux where the old one hands on its group by the set-group-id bit, and this
  account cannot set that: what is made there later would have another group. A directory that is there already is used as it is, and one on the way is made like any
  other. On Windows the list is copied as a rename leaves it, with what the old one had from the directory
  around it. Till it has its rules, a new one is open to this account alone: who has a directory open lists
  what comes into it later.
- **A script's declarations go along.** `till.d.ts` beside `till.js` is what an import of either finds,
  so the two are one thing to move, and the declarations alone are refused. So are `till.pyi` and
  `till.py`.
- **Where the place says what a file declares, it is refused** with what else has to change: a Java,
  Kotlin or Scala package, a Go package, a Rust module, a class under PSR-4, a constant under
  Zeitwerk. A move that leaves that as it was is allowed (`till.go` to `desk.go`).

## What is on the disk when a call is killed

`F` goes to `T`, and `I` imports it. `n`, `w` and `o` are the directories `.ulsp-tmp-n…`, `-w…` and
`-o…`, each beside the file that it is of.

| Killed while                 | On the disk                                                               | The next same call                                                                         |
| ---------------------------- | ------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------ |
| it stages                    | `F`, `I`; in `n` the text of `T` and in `w` the new one of `I`, or a part | removes them, for nobody else ever had them; begins anew                                   |
| the new names come           | `F`, `I`; some `T`: a second name of `F`, or a file of its own, `n` empty | takes such a `T` for done, by its identity or by `n`; makes the others                     |
| the importers are written    | `F`, `T`; some `I` new, the old one in `w`, some old, the new text in `w` | writes those that are old; lets an old text go where its file has the new one              |
| it writes `I` without a swap | as above; or no `I`, and both its texts in `w`                            | puts the old one back, and says to settle and call again                                   |
| the old names go             | `T`; some `F` in `o`, and `n` until `T` is proven                         | removes `F` if `T` is where `o` says, and is `F` or both texts are its; else puts `F` back |
| all is done                  | `T`, `I` new; directories with nothing in them                            | removes them                                                                               |
| it takes back what it did    | `F`; some `I` old again, the new text in `w`; `T`, or `T` in `o`          | lets `T` go, for `F` is there with the text of `o`; begins anew                            |
| a file without a second name | `T` and no `F`; nobody imports it                                         | finds the rest of its directory, and goes on with that                                     |

So at each step every import finds a file, and each text that a user wrote has a name in the
workspace or in a directory that the next call puts back. That is any call that writes, and not the same one
alone, for what has no name is in no plan: `rename` with `apply` and `sg --rewrite` look for such a `w` first,
in each directory that the index enters (`put_back_stopped`). Every other one stays as it is: the call may
still be refused, and then it has changed nothing.
`edit_symbol` writes one file, and looks only where its symbol or its file is not there, or where it takes a
name away whose uses count. A reader does not write, so till then the file is missing for it. One case is
taken for another: killed right behind the link, and then the user deletes the file. That comes back.

**Nothing is removed unless a call of ours made it and nobody else can have written to it, or its text
stands in a file that stays.** For a directory that a later call finds: its record says that it is ours, its
process is gone, and it holds nothing, or one file, or in `w` the two of a write without a swap. That is a
text which was not whole yet; the whole text of `T`, in `n`; or by the recorded name one of the two recorded texts, while the file that it is
of is there with one of them too, and with the same owner, group, mode and access list. A text has a name of its own there while it is written (`unfinished_name`),
and gets that of the file once it is whole. A version knew it by its bytes, as what the text of a plan begins
with, and so an old file that a longer text was to replace went as a part of that. All else
stays, and the answer names it: one without a record (from before 1.7), one whose file was deleted or
saved since, one with something else in it. What a later step needs as a proof is kept: `n` while `T` is
there, `o` until it is put back or proven. `o` says for which `T` it is, by the way there from `F` and by
its inode, size and time: asked to go elsewhere after the kill, or with another file at `T`, `F` comes back, though
that may have the same text. With nothing in it, `o` tells the same call that it was done, so no other move of a
file takes it away. `n` says the same of
`F`: another file with its text, asked to go to `T`, finds that in its way. Killed right behind the `mkdir`, `n` is
empty with no `T`. Who makes that by hand then, with the very text, has made what the call would have: on Linux
and macOS it counts as done only with the owner, the group, the mode and the access list of `F`, as a copy of ours
has them, and else it is in the way. Windows does not compare them. A move that could not take an old name away (Windows, a file that
somebody has open), or stopped with importers that could not go back or a new file that could not be taken
back, leaves `n` on purpose, for the same call to go on by. That an old name cannot go is asked before
anything is written where the system tells it: of a directory that is read-only, on Linux and macOS.

What stays is named by every answer to a `rename` of a path there, one that refuses and one that only shows
the plan too (`LeftStagings`): a call that was killed right behind a swap has the last save of an importer
in `w`, and if `F` is edited then, the same call finds its own `T` in the way and does not go on. So the
refusal says whose `T` is, by `n`, and whether somebody wrote to it since. A preview says of an `F` that is
in `o` where it is, not that there is none.

Two things are weaker on Windows. `ReplaceFileW`, by which an importer gets its text, is no single step
inside: killed there, `I` may be in `w` alone, which stays, and is named. And where a path has no room for the
record (247 characters), the directory has none: what a kill leaves in it stays, and a new file with
another text is in the way of the next call.

What no system call closes: somebody removes `T` between the look at it and the removal of `F`, or of the
second name that a kill left it in `n`. None removes one name on condition that another is there. The file is
gone then, and that is what was asked for: `T` is the file that moved, and removed a moment later it would be
gone as well. Removed before the look, `F` comes back. Two calls of ours cannot do that to each other: each
takes its file out of its place before it looks for the other one, so at least one of them misses it and puts
its own back.

What is not seen: whether a process of another PID namespace is at work, in another container or in this
one before it was started again. So what it has staged is neither cleared nor gone on with, and each answer
about a path there names it: whoever knows that no call is at work moves the file back, or removes the
directory. A process on another machine that works on the same files is in the same namespace, as its number
says, where neither is in a container: what it has staged counts as left by a call that was stopped. By the
rule above that takes no save: it finds its directory gone, stops, and says which file it could not put back,
and that one has its new text. To know of each other they would need a lock that the kernel lets go with the
process (`flock`), on each staging directory for as long as it is in use: a descriptor for each staged file, of
which macOS gives 256. Not in 1.7.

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

- **`rename(2)` and then the edits, or the other way round.** One step for the file, and every import is
  broken until the last edit: a crash between leaves a project that does not build. For files without a
  second name the edits came first once, and a crash left importers of a file that was not there yet.
- **Rewriting what the graph's `imports` edges name.** An edge is of a file, not of a statement; a
  component's script has none; and no edge says that an import of `./till` would be taken over by the
  file that moves in beside `till/`.
- **Taking the target for done because it holds the text.** The first version did, and removed the only
  copy where the two paths were one file. The second asked for another file with that text, and removed
  one that had a mode and names of its own.
- **A journal of the whole call**, one file with all that is to be done. It has to be found, read and
  trusted by a later version, it can be half written, and it says of a file no more than the name of the
  directory beside it does.
- **Copying every file.** A version did, and a directory with a database that a server had open
  lost all that was written from then on.
- **Asking the index after the write.** It answers once the watcher has reported and the files are
  parsed, and a wrong answer would come when the text is already on the disk.
- **Changing the `package`, the `mod` or the constant too.** That is a rename of what the file
  declares, with every use of it: `rename` by its handle does it, and says itself what is not proven.
