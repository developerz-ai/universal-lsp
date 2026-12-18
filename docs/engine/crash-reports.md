# Crash files and `ulsp report`

A crash leaves a file. `ulsp report` turns it, and what else helps, into one file to
attach to an issue, and prints two ways to file it: the address of the issue form filled
in, and a `gh issue create` command that posts the file as the issue. Nothing is ever
sent: the engine opens no connection for this
([ADR 0016](../architecture/decisions/0016-distribution-and-explicit-self-update.md)).

Code: `engine/src/crash/` (the handlers), `engine/src/report/` and
`engine/src/cli/verbs_report.cpp` (the report), `scripts/symbolize.ts` (reading one).
Tests: `tests/engine/crash/`, `tests/engine/cli/report_test.cpp`.

## For somebody whose `ulsp` crashed

```bash
ulsp report                  # writes ./ulsp-report-<time>.md, prints an address and a gh command
```

The file opens with a "What happened" section: say there what you were doing. Then open
the address and drop the file into the form, or run the printed
`gh issue create --repo developerz-ai/universal-lsp --title '…' --body-file '<file>'`,
which needs no browser: the way for an agent. After a crash of
the daemon, which has no terminal, the next `ulsp daemon status` or `ulsp status` says
once that there is a crash file.

| Flag              | Does                                                                                                                                |
| ----------------- | ----------------------------------------------------------------------------------------------------------------------------------- |
| `--out <file>`    | Creates it there, exclusively: never over a file or through a link that exists (exit 2).                                            |
| `--root <path>`   | Counts for this workspace instead of the current directory.                                                                         |
| `--include-paths` | Adds the workspace path, log messages and the files that failed. They can name files and symbols: read the file before you post it. |
| `--json`          | The envelope of [cli.md](cli.md): `data.report` (the file), `data.url`, `data.gh`, `data.crashes`, `data.include_paths`.            |

A crash that could be a vulnerability goes to [SECURITY.md](../../SECURITY.md) instead.

## What is in a report

| Section   | Holds                                                                                                                                                       |
| --------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Build     | version, commit, build id, platform, kernel name / release / machine, number of CPUs                                                                        |
| Crashes   | the three newest crash files, whole (below)                                                                                                                 |
| Daemon    | from `daemon status` and `stats`: counters, sizes, states, how many LSP and MCP clients; each workspace as a hash                                           |
| Settings  | which `ulsp.toml` keys are set (`index.exclude`), how many language overrides and layers, which `ULSP_*` variables are set. Never a value.                  |
| Logs      | of the last 64 KiB of `daemon.log` and this workspace's `ulsp.log`, up to 60 lines each: time, level, and the line of _our_ source that logged it           |
| Workspace | the workspace as a hash, index format numbers, epoch, pending files, and per language the number of files, symbols, parse errors, unparsed and failed files |

| A crash file | Holds                                                                                                                                                                                                                                |
| ------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| who          | `version`, `commit`, `build`, `platform`                                                                                                                                                                                             |
| when         | `time` (UTC), `uptime_ms`                                                                                                                                                                                                            |
| what         | `signal`; `fault`: the address when it is near null, else `high`; for a `std::terminate` the `exception` type, `thrown_at` (a line of our source) and `message` (when it is a literal, else withheld; never read back into a report) |
| where        | `process` (`cli`, `daemon`, `runner`, `shim`), `verb`, `thread` (its role), `request` (an LSP method or MCP tool name), `language` (of the file being parsed)                                                                        |
| `frames`     | return addresses relative to the executable; `outside` for another module's                                                                                                                                                          |

Not in either: source code, queries, file names, symbol names, settings' values, the home
directory, the user name, the host name, environment values, memory or register contents.

This holds **by construction, not by filtering**. A message can name a file and no filter
proves that it does not, so messages are not read at all: a log line is shown by its place
in our source (`Logger::log` records its caller), an engine error by where it was made
(`core::Error::where`), a status line only when its key is on a list and its value is a
number or a known word. A name that reaches shareable output is on a list this repository
wrote (`core/allowlist.hpp`): a source place names one of this build's own files, listed
by `engine/CMakeLists.txt` at configure time (tests are not shipped and not on it; anything
else is `unknown`), and a request is a method or tool ulsp registers
(`scripts/lint/request-names.ts` keeps that list whole). A crash file is read back field by
field (`crash/fields.cpp`): those two against the lists, the rest against the shape their
handler writes; `message`, the one free-form field, stays in the file. Shape is not
provenance: whoever can write the file can write a value that passes, but never a path or
free text. The workspace hash is salted per report, so a guessed path cannot
be checked against it. A wild pointer is not printed because it may be made of the user's
bytes. `engine_crash_binary_test` crashes the real binary on a repository whose paths,
symbols, contents and settings hold one word, and looks for that word.

Adding a field: it must be a number, or a name this repository chose, and gets its
check in `crash/fields.cpp`. Give `crash::Activity` nothing else.

A fatal signal writes nothing to stderr: the crash file, and the next `ulsp status`, are the
record. A write there can block on a pipe nobody reads, or end the process with `SIGPIPE`
before its own signal does. The one line left on the fatal path is `std::terminate`'s, the
whole message of an uncaught exception, as before: stderr is written with `O_NONBLOCK` and
`SIGPIPE` blocked for the write alone (`EAGAIN` and `EPIPE` skip the rest, a `SIGPIPE` it
raised is taken back; `crash::detail::say`; on Windows only a console or a file is written).
The first thread to reach `std::terminate` or a fault records it; another waits for the
process to end with that record (Windows too: a second faulting thread is parked, not
allowed to end the process mid-write).

Every file ulsp writes that a user may share or that holds crash data is created owner-only
from the start (`core::NewFile`: `0600`, on Windows an explicit owner-only DACL), never
through a link. The crash directory is opened once as `core::OwnedDir`, and what is checked is
the directory that open reaches: the last name itself is a directory, not a link (`O_NOFOLLOW`,
`FILE_FLAG_OPEN_REPARSE_POINT`); it is owned by the user; nobody else can write it, by its
mode bits (on Linux they carry a POSIX ACL's mask, so no ACL entry can write past them), on
macOS also by its extended ACL (only deny entries are trusted), on Windows by its DACL (write
access for nobody but the user, SYSTEM and Administrators). The names above it are resolved
as usual at that moment: a directory a link or junction leads to is used when it passes
those checks. The guarantee is about what changes after the handle is open: everything in
the directory is reached relative to it, never through a path (`openat`, `unlinkat`,
`renameat`; on Windows `NtCreateFile` with the handle as root, deletion and rename through
the entry's own handle), so swapping the directory's name, or a link or junction above it,
for one leading elsewhere moves nothing that is read, pruned or written. On macOS each crash
file is also given an empty extended ACL before it is written, so an entry the directory
would pass on to new files, added after the check, never reaches one (defence in depth).
Scope: only the directory's owner or root can change its permissions, and the check at start
refuses a directory anyone else can; changes the owner makes to the directory's permissions
after startup are the owner's own act, not something the crash files are protected from. Only a name the handler writes
is a crash file (`crash-<seconds>-<pid>.txt`, one formatter and one parser in `crash/`), and
the report shows a crash's checked fields, never a file name. A log or a crash file is read
only when it is a regular file, opened non-blocking (`core::read_regular_file`): never a
link, never a FIFO that would hang the report.

The report fences a log or a crash with more backticks than any run inside it, so no line
can close the block. Every home directory the environment names (`HOME`, `USERPROFILE`) is
taken out as written and as resolved (`/var` is `/private/var` on macOS), and a Windows home
matches as Windows compares names: in any case, in any script (`CompareStringOrdinal`). A
crash's build in the issue link is the crash file's own; a field it lacks is `unknown`,
never the reporting binary's.

## How a crash is recorded

`crash::install` runs first in `main`. It resolves the directory, the build's identity and
the address range of the code, and installs handlers for `SIGSEGV`, `SIGBUS`, `SIGILL`,
`SIGFPE`, `SIGABRT`, `SIGTRAP`, `SIGSYS` (Windows: the unhandled exception filter and
`SIGABRT`) and `std::set_terminate`. It costs a few system calls per process and nothing
per request; `crash::Doing` around a request and a parse is four stores.

- **The file is created in the handler**, in a directory checked at start:
  `crash::install` makes `<cache base>/crashes/` (0700, owner-only on Windows), checks it
  as `core::OwnedDir` does (the ACL check cannot run in a signal handler) and holds it
  open for the life of the process. The handler creates `crash-<unix time>-<pid>.txt`,
  mode 0600, relative to that handle (`openat`; `NtCreateFile` on Windows). A process
  that does not crash leaves the directory empty. The newest ten are kept (older ones go
  at the next start).
- **The first part is written before the stack is walked**: a walk that faults on a
  smashed stack loses the frames, not the file.
- **The process dies of the same signal**, with the interrupted registers in the core
  dump: the handler restores the default action and queues the original signal.
- **A stack overflow** is handled on a stack of its own; each thread gets one from
  `crash::ThreadScope`.
- **A sanitizer build installs nothing**: its own report says more.

### Walking the stack

| Platform | How                                                                                                                                              |
| -------- | ------------------------------------------------------------------------------------------------------------------------------------------------ |
| Linux    | `_Unwind_Backtrace` (libgcc, linked in already for exceptions) over `.eh_frame`, which a stripped binary keeps. No `backtrace()`: musl has none. |
| macOS    | the frame-pointer chain, which Apple's ABI keeps                                                                                                 |
| Windows  | `RtlVirtualUnwind` over the tables every x64 function has                                                                                        |

musl's own functions have no unwind tables, so in the published Linux binary a walk that
starts inside `memcpy` or `abort` ends at once. Two things make up for it: a
`std::terminate` records its stack before it calls `abort`, and for a fault the handler
looks up the stack for the first address after a call instruction whose function has
tables, and starts there (`step_out`, `unwind_linux.cpp`). It does so once, at the
start: further out, the walk ends at the first musl frame. In a pool worker that is
`pthread_once`, under every task (`std::packaged_task`), so a stack there ends with the
task and `thread` says which pool ran it. On arm64 the first step is exact for a
leaf function (the link register); a direct `abort()` there shows only itself, because
musl's does not save where it was called from.

## Reading a crash

```bash
bun run scripts/symbolize.ts ulsp-report-20261216-213000.md   # or a crash file, or an issue's text in a file
bun run scripts/symbolize.ts crash.txt --debug out/ulsp.debug # a build that is not a release
```

A crash file is one record. In a report or an issue, a crash is a fenced block under a
heading that starts with "Crash" (`## Crashes`, the form's `### Crash, if there was one`):
a sample pasted anywhere else is not read. A record is read as the engine writes it: at most
64 frames of at most 16 hex digits, and a version that is a release or a prerelease. All it
prints is inert: a control or bidi character from the record is written as an escape. A
Windows build's id is the CodeView record its debug directory names, every offset checked.

It downloads `ulsp-<platform>-debug.tar.gz` of the release the crash names (kept in
`.cache/symbols/`), checks that the build id in it is the crash's, and prints function,
file and line per frame. Symbols of another build are refused: they would name functions,
and the wrong ones. It needs `llvm-symbolizer`, which reads the symbols of every platform.

`version` alone does not find the symbols of a development build (`commit: unknown`): ask
for `--version` and the steps instead.
