# Filesystem changes

## There are two paths, not three

It is tempting to model "keystrokes", "bulk external changes" and "agent batch
edits" as three cases. They are two, and the split is not where instinct puts it:

1. **Interactive `didChange` editing** — only happens when a live editor client is
   attached. Small, frequent, single-file, rich protocol signal.
2. **Filesystem bursts** — `git pull`, a formatter, a build, and **an AI agent
   writing files directly to disk**. No protocol signal at all: just raw watcher
   events, indistinguishable from each other.

Path 2 is the _default_ case for this project's primary user. Any design that
assumes edits arrive as `didChange` notifications simply does not run for the
client we are building for.

## Path 1 — interactive edits

- Incremental reparse of the changed region; shallow, fast reanalysis.
- Defer full re-binding / re-typing / re-indexing to save or a short idle period.
- **Run a full fresh reparse periodically** — on a cadence, after N incremental
  edits, or whenever an incrementally-produced tree contains unexpected error
  nodes. Incremental reparse is _not_ guaranteed to converge to the same tree as
  parsing the final text from scratch; spurious error nodes surviving an edit is
  documented, reproduced behaviour in tree-sitter, not a hypothetical.

## Path 2 — filesystem bursts

```
watcher ──▶ debounce ──▶ coalesce ──▶ content-hash diff ──▶ one reindex job
(inotify/  (2 params)   (one batch)   (not mtime)          (priority-split)
 FSEvents/
 kqueue)
```

- **A single logical save is not a single filesystem event.** A raw watcher emits
  a burst of low-level operations for what a person calls "one save". Interpreting
  bursts as one logical change is the debounce layer's entire job.
- **Two debounce parameters, not one window**: a maximum wait for the first event
  (bounds worst-case latency) plus a _quiet period_ that resets on each new event
  (coalesces genuine bursts). This is what mature watcher libraries converged on.
- **Configurable, not hardcoded**: 2.5 s of quiet, 10 s at most ([config.md](config.md)).
  The window trades redundant background work against nothing an asker can see,
  because [a request does not wait for it](#a-request-does-not-wait-for-the-debounce).
  Diagnostics come from the open document, not from this path, on their own 150 ms.
- **Diff by content hash, not mtime.** Hashes distinguish a rename or move from a
  delete+create pair; mtime cannot.
- **Exclude ignorable directories from the watch scope** — build output,
  dependency directories, VCS internals — sourced from the same project-manifest
  awareness used for import resolution. Recursive watching consumes per-entry
  kernel resources and hits platform limits; filtering after the fact still pays.
- **Priority split.** Currently open/visible files reanalyse immediately;
  everything else queues at background priority. rust-analyzer had to retrofit
  exactly this deprioritization after naive immediate reindexing on agent-driven
  changes made inlay hints visibly jump and go stale.

### A request does not wait for the debounce

An agent writes ten files and asks about them in its next call. The answer holds all
ten: before a loaded workspace answers, its host reads what the kernel has queued,
flushes the debouncer and integrates the batch (`WorkspaceIndex::catch_up`). More than
256 changed files: the ones the request needs first, and the `index:` line counts the
rest. MCP tools and LSP requests on an indexed folder take the same path. A question on the shell
has no watcher and nothing loaded: it compares the whole tree with the file table and takes in what
changed the same way, for its own answer
([cli.md](cli.md#a-question-and-the-files-on-disk), `cli_fresh_test.cpp`).

While files are still pending, one of those may have what it did not find, or use what it did: the
answer is `partial`, not `ok` or `not_found`, and offers `settle` (`ulsp settle` on the shell) first
(`render::qualify`, which every tool's answer passes).

"Queued" is a fact on Linux: inotify queues an event inside the writing syscall. Windows
completes a request of `ReadDirectoryChangesW` with the first change and gives all that follow to
the next request, which is complete at once when there are any, so `RdcwWatcher::poll` reads two and
waits for the first alone: up to 1.4.0 it read one, and a `settle` whose
first request held what was left of the save before missed the last save
(`EngineNativeWatcher.EachSettleHasEverySaveBeforeIt`). On a network share the server completes the
request, which no test here has seen. FSEvents
delivers later, and `FSEventStreamFlushSync` only hands over what the system's daemon
has already passed on. So `Watcher::flush` on macOS writes a marker into a private
temporary directory the same stream watches, and waits for its event; after 2 s without
it, the workspace is rescanned. Every `settle()` takes this path, not only a request.
Each volume has an event log of its own, so a marker proves nothing about a checkout on
another volume than `TMPDIR`: there every such call rescans, as it does where `TMPDIR`
cannot be written to, or lets other accounts rename what is in it, and there are no
markers at all. So it does once the marker
directory is gone from its path: a cleaner may have removed it, and in a shared `TMPDIR`
anyone may have put something in its place, so it is never made again and a marker is
only created beneath the descriptor opened at the start (`watch::MarkerDir`,
`marker_dir_test.cpp`).

A file is read twice: `workspace/` hashes it, `index/` parses it. A writer that truncates
and rewrites can be caught in between. If it puts back the bytes that were hashed, its
event alone reads as "unchanged", so the file table takes over the hash of what was
parsed (`Workspace::read_as`) and the event finds a difference (`read_race_test.cpp`).

What this does not cover:

- **Degraded watch** (the watch limit is hit): a directory without a watch is looked at by each
  `settle` a client asks for, by each call that writes (next section) and every 30 s (plus one quiet
  period), not by any other request. `status` names the problem.
- **A directory or a file that cannot be read**: it becomes readable without an event, so each
  `settle` a client asks for, each call that writes, each request of an editor that is read as all
  there is (references, a rename), any event below it and the next walk look again: a failed open for
  each. Nothing looks by the clock: a workspace with one comes to rest like any other
  (`quiet_host_test.cpp`). What is known of it stays, for it is not empty (at a limit of open files
  that is every directory). Until then `status` names it with the reason, the index line of each
  answer counts it, `affected` has exit 1, and `rename`, a move and an `edit_symbol` that takes a
  name away are refused, for what is in there may use it: `keep` with that path passes them, and
  `exclude` leaves it out (`unlisted_test.cpp`, `mcp_unreadable_test.cpp`). A root that cannot be
  opened, with nothing known of it, is an error. A directory whose `.gitignore` cannot be read is one
  of these: a `!keep.py` in there brings back what a rule above leaves out. A file that is indexed stays so
  long, and is followed. So is a file without an
  extension: that `deploy` is a script its first line says. Open: a file that
  `ulsp.toml` excludes since stays in the index while a file beside it cannot be looked at, until that
  is over.
- **A change made by another machine** on a network mount, or behind a container's: the kernel here
  reports none. Only a call that writes, and a walk, find it.
- **A directory created in a burst, with no request**: inotify reports nothing below it
  until the batch that watches it, so the quiet period counts from its creation and the
  burst can take two or three batches. None is missed: the watch comes before the listing.
- **`status` does not flush.** It reports the index as it is, so it can say `complete`
  while a change waits out its debounce.
- **LSP while a folder is still being indexed** answers from the latest published state.

Tests: `fresh_answers_test.cpp` (the platform's watcher, a clock that stands still).

### A file that is saved while it is read

An editor or a formatter that saves in place cuts the file to nothing and writes it again. So no file
of a repository is mapped: a page past the end of what is left is a `SIGBUS`, and the daemon that dies
of it served every session. 1.4.0 did, for files of 64 KiB and more. `core::MappedFile` reads them, and
looks at size, `mtime` and `ctime` before and after. When one of them changed, the bytes may be half of
the old text and half of the new, and the file is read again, three times at most. One that is written
without a pause is taken as it stands then: the write that goes on is an event of its own, and
[a stat that young is not trusted](#when-a-stat-shows-that-a-file-did-not-change) either.

Files of the cache are mapped, for each is written once, under a name of its own, and removed whole.
Guard: `scripts/lint/mapped-files.ts`. Test: `EngineMappedFile`.

### Another tree at the place of the root

`git worktree remove` and `add` at one path, or `rm -rf` and a clone some seconds later, are daily work
for an agent. inotify watches a directory and not a path, so the new tree is not watched, and up to
1.4.0 a place that was still empty when it was scanned was not looked at again: every question was
answered `not_found` from then on, with nothing pending (#519).

Two things tell that the root went, and each sees what the other cannot:

- **Its number.** With each poll one `lstat` asks whether the directory at the path is the one that is
  watched. The kernel says `IN_DELETE_SELF` once nobody is in a directory any more, and `ulsp serve
  --mcp` is started in it, as is the shell beside it: with a session open that event does not come.
- **The event**, where nobody was in it. The number is given out again at once then, and the next
  directory at the path mostly has the same.

After that the place is looked at with each poll until a directory is there that can be read, and all
of it is scanned. The same where the root is not there when it is first to be watched, or comes only
after its number was asked for: the watch is placed on a directory whose number is known, or not at
all, for one without a number would not be missed when it goes. While it is gone, tools answer that the workspace is not a directory, and `status`
has it as its `problem:`. Tests: `EngineInotify`, `RootReturnsTest`.

Read in the code and not tried: the stream of macOS goes by the path, and reports a changed root as an
overflow. The watch of Windows is on a handle of the old directory and fails with it, so `status` and
each answer say `the root was removed or unmounted; reopen the workspace`: most likely only a new
daemon finds the tree that came after.

### When a stat shows that a file did not change

A sync that finds nothing changed, a rescan and a scan for a name leave a file closed when its
stat is the one it was read with: size, mtime, inode and change time (`workspace::FileStat`).

- **The change time is what no program sets.** `touch -r`, `cp -p` and an unpacked archive put an
  mtime back, and a `mv` or `git checkout` puts another file there: each gets a new change time.
- **The same stat proves something only two seconds later** (`workspace::proves`, git's
  "racily clean"). A write in the moment a file was read can leave every time as it was: a kernel
  stamps in steps of some milliseconds, FAT in steps of 2 s. So a file counts as unchanged when
  it was read more than two seconds after its last change, by the wall clock.
- **A file read sooner is read a second time**, once, when the two seconds are over
  (`Workspace::look_again`): by the daemon in the background, up to 64 files or 4 MiB between two
  requests, and by an `init` or `sync` that took longer than that, before it saves the index. If
  it holds the same bytes that is no change to anyone, and from then on its stat proves it. If
  not, and no event told of it, it is taken in as if one had: `settle` and `changes_since` report it.
- **A file that waits for its second look is not pending**: an answer is `ok`, and not `partial`
  for two seconds after each save ([mcp.md](mcp.md#the-index-behind-the-tools)). It was read, a scan
  opens it, so a zero is no guess, and a write since then is an event the next answer takes in.
- **A process that ends before the second look** has saved a table that says so: the next one
  reads those files, as it reads each whose stat is another. When that was more than 256 files and
  a quarter of the workspace (`chmod -R`, a branch and back), it saves the index though nothing
  changed, and the one after it reads none.
- **A wall clock that is set back** can give a write the very time a file has already. The files
  touched after the time it was set to are read again; a process that finds a table from later than
  now reads all of them.

Not covered, for no stat shows it:

- **A file system with no change time** (FAT, some FUSE and network ones, which show the mtime
  or nothing): there an mtime put back on a file of the same size is not seen, by git neither.
- **A file server whose clock is more than two seconds behind**: of two writes in one of its
  steps, a few milliseconds, the second is not seen if the file was read in between.
- **A write through another hard link of the file, on Windows**: a walk reads the size and the times
  from the directory's own entry, and Windows
  [brings only the entry of the link that was written up to date](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-createhardlinka#remarks),
  the others when the file is opened. An event for the path is not affected, nor is the scan for a
  name: they ask the file itself.
- **A program that writes through a mapping** it has had open: the kernel stamps the first store
  into a page, and the next only after the page was written back, up to 30 s later.

**Why no number of the file on Windows.** Linux and macOS compare the inode too; `FileStat::inode`
is 0 on Windows. There it would find hardly anything the change time does not: a rename
[must update that](https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-fsa/87f86c9b-6c2a-4803-84b7-131a74a434fa).
On FAT, which has no change time, the number is
[the place of the entry in its directory](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/ns-fileapi-by_handle_file_information#remarks):
a rename can change it, and another file can come to have it. And it costs. A listing with numbers
[reads the master file table besides the directory](https://learn.microsoft.com/en-us/windows/win32/api/winbase/ns-winbase-file_full_dir_info#remarks),
and a file system that has none fails the whole listing (Go's `os.ReadDir` falls back for that).

Not measured: **what the change time costs a scan for a name on Windows.** A walk gets it from the
listing of the directory, but one file's stat has no call that tells it: `stat_path`
(`dir_reader_win.cpp`) opens each file a scan leaves closed, for its attributes and not its text,
where one call without a handle did before. Linux takes 2.1 µs a file. To know it, on a Windows
machine with the release binaries of 1.2.0 and of this: index django (6,824 files), ask the daemon
for `relations` of a name with few uses, twenty times, and compare the least times; then once more
with the real-time scan of Windows Defender off, which looks at every open. `perf.yml` runs on
Ubuntu alone. If it is much, a scan can list the directories and open none.

Tests: `racy_clean_test.cpp` (also every order of writes, looks and clock changes that 320,000
random steps come upon, on file systems with steps from 1 ns to 2 s), `look_again_test.cpp`,
`unseen_change_test.cpp` (from one process to the next), `name_saved_test.cpp`.

### Where it lives

`engine/src/watch/` (inotify · FSEvents · ReadDirectoryChangesW behind one
`Watcher`, plus the two-parameter `Debouncer`) and `engine/src/workspace/`
(the walk, native gitignore, the `FileTable` with git's racy-clean rule, the
epoch log). `workspace::Workspace` wires them. Lost events (queue overflow,
`MustScanSubDirs`, `ERROR_NOTIFY_ENUM_DIR`) and an exhausted watch limit
rescan and set `WorkspaceStatus::watch = degraded` with a reason that names the
limit and the fix. That holds for events lost below one directory too: FSEvents'
`MustScanSubDirs` for a path under the root is a `subtree` event marked `lost`,
which rescans only that directory and still degrades. The advice is the
backend's own (`Workspace::lost_events_advice`): the inotify sysctl is named on
Linux only. The host logs it once at `warn` and `status` prints it:

```
  watch: native, degraded
  watch_problem: watch limit reached at 'src/' (raise fs.inotify.max_user_watches, or exclude directories in ulsp.toml); rescanning every 30 s
  skipped: 2 files (1 over the size limit, 1 binary), 0 symlinks, 0 unreadable
  skipped_files:
    assets/logo.png: binary (a NUL byte in its first 8000 bytes)
    dump.sql: 4.1 MiB is over the 4.0 MiB index limit
```

What is indexed is configured in [config.md](config.md).

### What a mature watcher does, and what this one does

Audited 2026-12-14 against watchman, ripgrep's `ignore` crate, rust-analyzer's
vfs, git, VS Code's watcher and codegraph's. "Open" rows are real gaps, with
the file the fix belongs in.

| Case                                                      | Here                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     | Held by                                                                              |
| --------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | ------------------------------------------------------------------------------------ |
| inotify queue overflow (`IN_Q_OVERFLOW`)                  | One full rescan (watchman's recrawl); `overflows` counted, `watch = degraded`.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           | `inotify_bursts_test.cpp` overflows the real queue; `workspace_test.cpp` with a fake |
| `fs.inotify.max_user_watches` exhausted                   | Degraded, the reason names the sysctl and `ulsp.toml` excludes, the directories without a watch are walked every 30 s and by every `settle` (VS Code falls back to polling too).                                                                                                                                                                                                                                                                                                                                                                                         | `workspace_test.cpp`, `fresh_answers_test.cpp`                                       |
| A checkout, rebase, merge, pull or hard reset             | A write of `.git/HEAD` or `.git/ORIG_HEAD` is a `subtree` event for the root: one stat walk with the ignore rules read again, and the debouncer drops the storm's per-file events under it. `.git/index` and refs are **not** triggers — `git add`, `status` and `commit` write them between every edit (`watch/vcs_state.hpp`); what the index says is read when it is needed (next row).                                                                                                                                                                               | `vcs_state_test.cpp`, `inotify_bursts_test.cpp`                                      |
| `git add`, `git rm --cached`                              | What git tracks decides what is left out ([config.md](config.md#what-is-left-out)). `.git/index` is stat'ed after each batch and by every request, and read when it is another file. Only a tracked file that is not indexed, or an indexed one no longer tracked, costs a walk: most commits cost the read alone. With no request the change waits for the next batch.                                                                                                                                                                                                  | `left_out_test.cpp`                                                                  |
| `.git/info/exclude` or `.git/config` edited               | The same rescan, so the new rules apply. A `.gitignore` edit already did this. A `.git/info` created or replaced after startup gets its watch then, with one rescan for what was written before it.                                                                                                                                                                                                                                                                                                                                                                      | `inotify_bursts_test.cpp`                                                            |
| Atomic save (temporary + rename, vim's `4913` and backup) | One change for the real file, same `FileId`: the batch holds every name the save touched, and a name that is gone by commit time and was never in the table is nothing. Rewriting the same bytes is no change at all.                                                                                                                                                                                                                                                                                                                                                    | `inotify_bursts_test.cpp`                                                            |
| Move or rename, a directory too                           | Paired by content hash inside one batch; the id moves with the file.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     | `file_table_test.cpp`, `inotify_test.cpp`, `inotify_bursts_test.cpp`                 |
| Symbolic links                                            | Never followed, never indexed, counted in `symlinks_skipped` (git records the link; ripgrep does not follow by default either). A link out of the root, a cycle, a linked `.gitignore`: all skipped. Every later read of an indexed file passes through no link either (`core/beneath.hpp`): a directory replaced by a link to elsewhere is gone from the index, not followed. The `.gitignore` files above the workspace are read so too, and a changed link that `ulsp affected` is asked about is judged by its name. Guard: `scripts/lint/paths-beneath.ts`.         | `walker_test.cpp`, `walker_links_test.cpp`, `workspace_config_test.cpp`              |
| gitignore                                                 | Native. `core.excludesFile` < `info/exclude` < `.gitignore` < a deeper one; negation, anchoring, dir-only, `**`, escapes, `.gitignore` files between the git root and the workspace root. Compared with real git on 17 fixtures (`scripts/fixtures/gitignore-golden.ts`, NUL-separated so a backslash in a name survives). Hidden files are indexed unless ignored, as git sees them.                                                                                                                                                                                    | `gitignore_golden_test.cpp`, `gitignore_edges_test.cpp`                              |
| Dependency and build directories                          | Left out by name and never watched, with no `.gitignore` at all; one that only sounds like build output is entered when git tracks a file in it. The walk, an event and a rescan ask the same function (`Config::verdict`), and what it leaves out is reported.                                                                                                                                                                                                                                                                                                          | `config_test.cpp`, `walker_test.cpp`, `left_out_test.cpp`                            |
| An agent's write, no `didChange`, no `settle`             | In the next answer, whenever that is asked for. Without a request: one quiet period after the last write, and by `max_wait` under a writer that never pauses.                                                                                                                                                                                                                                                                                                                                                                                                            | `fresh_answers_test.cpp`, `inotify_bursts_test.cpp` (real kernel, injected clock)    |
| A degraded watcher is loud                                | One `warn` log line per reason from the workspace host, and `status` (MCP, LSP, CLI: one renderer) shows `watch: native, degraded` with `watch_problem:` naming the reason and the fix.                                                                                                                                                                                                                                                                                                                                                                                  | `watch_health_test.cpp`                                                              |
| Oversized and binary files                                | Over 4 MiB, or a NUL byte in the first 8000 bytes (git's heuristic): not indexed, recorded with the reason in `Workspace::skipped()`, counted and listed by `status`. An unchanged binary is not read again on a rescan, under the same racy-clean rule as an indexed file.                                                                                                                                                                                                                                                                                              | `workspace_audit_test.cpp`, `watch_health_test.cpp`                                  |
| Case-only rename on macOS and Windows                     | On a volume that ignores case `lstat("a.c")` still succeeds after `a.c` → `A.c`, and `src/a.c` after `src` → `Src`. A changed path is there only when the listing of each directory below the root spells it so (`workspace/stored_names.hpp`); the directory that lists it otherwise is walked again, so a change reported under another spelling (a short name of Windows, `PROGRA~1`) is seen too. The root itself may be typed in any case. Linux asks `lstat` alone: a folder of it that ignores case (WSL's `/mnt/c`) keeps both names until the next full rescan. | `stored_names_test.cpp`, on every system                                             |
| Another file in place of one, as long and as old          | A change: it has another change time and, but for Windows, another inode. On Windows the listing of a directory holds the change time (`FILE_FULL_DIR_INFO`), so a walk opens no file for it.                                                                                                                                                                                                                                                                                                                                                                            | `look_again_test.cpp`, `unseen_change_test.cpp`                                      |
| A name that is no text, on Windows                        | Any 16-bit units are a name there, half a surrogate pair too. It would read as U+FFFD, which cannot open the file and may be the name of another, so the walk leaves the file or directory out and counts it unreadable, with the reason. An event for it is looked up under U+FFFD and finds nothing, or a file that did not change.                                                                                                                                                                                                                                    | `utf8_test.cpp`                                                                      |
| Watch, then list                                          | The walk starts a directory's watch before it lists it (`WalkSpec::before_list`), as watchman does: a file created in between is listed or reported, never neither.                                                                                                                                                                                                                                                                                                                                                                                                      | `workspace_audit_test.cpp`                                                           |
| Editor swap and backup files                              | `*.swp`, `*.swo`, `*~`, `.#*` and `4913` are never indexed (`workspace/defaults.cpp`); `[index] exclude = ["!*.swp"]` brings one back.                                                                                                                                                                                                                                                                                                                                                                                                                                   | `config_test.cpp`, `workspace_audit_test.cpp`                                        |
| By decision                                               | No `.ignore` files (`[index] exclude` is the one place for tool-only excludes). No `core.ignoreCase`, no `[include]` in git config, no system gitconfig. A worktree (`.git` is a file) or a workspace below the git root has no `.git/` to watch: a checkout there is still correct, as one batch of per-file checks.                                                                                                                                                                                                                                                    | —                                                                                    |

### A save with no edit signal still reparses incrementally

An agent's write names no range, but the engine still has what it parsed last.
`indexer::RecentTrees` (`engine/src/index/recent_trees.cpp`) keeps the tree and
text of the last 8 files re-extracted (≤ 512 KiB each; a cold index keeps none)
and recovers the edit as the old text's common prefix and suffix with the new
bytes: one `TSInputEdit`, then an incremental reparse. The safety net is
`InteractiveTree`'s — a full reparse every 50 edits, and in debug builds a fresh
parse compared after every incremental one. On django's `query.py` (2.6k lines)
this takes the parse out of a save: 100M → 6M instructions, the save 276M → 180M.

### A call that writes asks the disk

An answer can miss what no event told of: it says how fresh it is, and the next one is better. A
write on that answer leaves the use it missed pointing at nothing. So a tool call with `apply: true`
has its host list every directory and stat every file before it plans (`Demand::everywhere`,
`Workspace::look_everywhere`): one seam, where each tool's arguments are read. It is the walk that a
branch switch costs, and no file is read whose stat
[proves it](#when-a-stat-shows-that-a-file-did-not-change). More than 256 changed files are left
pending, and a rename, a move or a delete refuses while there are any.

Counted with `strace` on Linux: 3,001 stats and 159 listings for 3,000 files in 159 directories, 20,001
and 1,051 for 20,000 in 1,051, and no file opened. A call that takes the watcher's word makes about 30
stats. The look, the plan and the write are one turn of the workspace, so what another call of the
daemon writes is seen by the next. What another process saves while the call plans is seen in the files it edits, each compared
again before it is replaced, and in no other: a use written into a new file in that moment is missed.

Held by `mcp_unseen_write_test.cpp`, with a watcher that says nothing.

## The settle request

The engine exposes an explicit **"wait for idle"** request — a custom LSP
extension and an equivalent MCP tool — that resolves once debouncing and
reanalysis for the caller's batch of edits have completed.

This exists because the alternative is an agent sleeping for an arbitrary duration
and hoping. A deterministic signal that "diagnostics now reflect my edits" is the
difference between a reliable agent loop and a flaky one.

So it never says "settled" of what it did not look at:

- **Directories without a watch** send no event, so `settle` lists them itself, those and no
  other: a listing for each, a stat for each file in them (`Workspace::look_at_unwatched`).
  With no time left for it the answer is "not settled", and says how many directories it
  still looks at. A watch that can be had by then is taken, and once every directory has one
  nothing is degraded any more.
  Counted on 2,041 directories with 40,000 files: 907 stats with 41 of them unwatched, 5,307
  with 241, 22,907 with 1,041. All but the root cost what a full walk does, 40,005, and one more
  for each of the 40 directories they start from.
- **Settings that are not in force.** An edited `ulsp.toml` is applied before the answer
  ([config.md](config.md#edited-while-it-is-open)). One that is broken is an error naming the
  line and the fix, with everything else integrated.

One that runs out of time answers from the text before the edit, so it must not look like
the signal: it is `partial` (LSP: `finished: false`), counts and names the files it does
not hold, and says what it was waiting for ([mcp.md](mcp.md)). Pinned by
`engine_daemon_stale_answers_test`.
