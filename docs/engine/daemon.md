# Daemon, shim and workspaces

Process modes are [ADR 0013](../architecture/decisions/0013-process-modes-daemon-and-runner.md);
lazy workspaces, the cross-process cache writer and federation are
[ADR 0015](../architecture/decisions/0015-lazy-workspaces-and-cross-process-sharing.md).
Code: `engine/src/daemon/` (socket, handshake, server, shim, the one spawn site) and
`engine/src/session/` (registry, hosts, demand indexing, tools). Tests:
`tests/engine/daemon/`.

## One process, many sessions

The engine runs as a **single persistent daemon per user**. Editors and agent
harnesses spawn `ulsp serve --lsp|--mcp`, which is a **shim**:

```
shim
 └─ connect $XDG_RUNTIME_DIR/ulsp/<uid>.sock           (0600, dir 0700; NEVER a port)
      ├─ present → hello, then forward what each side says
      └─ absent  → flock <uid>.spawn, connect again, else spawn `<self> daemon run`
                   (setsid, double fork, stdio on /dev/null), wait for the socket
```

On Windows the same shim connects to a local named pipe keyed by the user's SID
and runtime path. The pipe admits the owning user. The shim locks the spawn file
with `LockFileEx` before launching the same executable detached.

The daemon holds the instance lock until it stops listening, so a second one exits at once ([under a
service manager](#running-as-a-service) it serves); 16 shims started together start exactly one daemon (`engine_daemon_spawn_race_test`).
`spawn.cpp` starts the only processes a serving ulsp ever starts, both itself: the daemon and, once a
day when the session is open, `ulsp update --auto=run` ([automatic
updates](distribution.md#automatic-updates)). It is pinned in `scripts/lint/no-subprocess-allowlist.ts`.

On POSIX the runtime directory holds three entries per UID — `<uid>.sock`, `<uid>.lock`,
`<uid>.spawn` — at fixed names, so nothing accumulates there: a dead daemon's socket
is unlinked by the next daemon (under the instance lock) before it binds, a live one
unlinks its own on drain (only if the inode is still its own), and the two lock files
are reused, never per-process. `$XDG_RUNTIME_DIR` itself is a tmpfs cleared at logout.
Windows keeps the two lock files in the runtime directory and the pipe in the OS pipe namespace.

Handshake, one line each way, before the protocol bytes:

```
client: ulsp/1 hello <version> <lsp|mcp|control> <cwd>
daemon: ulsp/1 ok <version> <pid>   |   ulsp/1 mismatch <version> <pid>
```

On a version mismatch the daemon withdraws its listening endpoint and releases its
instance lock **before** replying; the shim spawns a daemon of its own version, and
the old one serves its own sessions until they end, then exits. The editor sees an
ordinary server start.

The daemon ends a session with a NUL byte and the exit code runner mode would have ended with
(`encode_ending`), which the shim takes for its own: 1 for an LSP client that left without
`shutdown`. JSON has no NUL in it, so the shim holds back nothing to look for one. A stream that
ends without it is a daemon that died, or [left](#how-it-stops), under the session.

### A session outlives its daemon

An agent keeps a session for days, and the daemon under it goes more often: an update, a
`systemctl --user restart`, a crash, the kernel out of memory. The shim then takes an MCP session to
the next daemon, and its client sees one server that answered one call a little later. It says
`ulsp/1 resume` in the place of `hello`, repeats the client's `initialize` (and keeps the second
answer to itself) and `notifications/initialized`, and sends again what was not answered.

| What the client had asked                   | What it gets                                                                                                                                                                                  |
| ------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| A call that only reads                      | Its answer, from the next daemon. A call is sent again **once**: when that daemon stops under it too, the call may be what stops them, and is answered with an error.                         |
| `edit_symbol` or `rename` with `apply:true` | `status: error`: the change may be on disk, in part or as a whole, or not, and to look with `git diff`. It is not made twice. One the daemon cannot have had whole goes to the next like any. |
| Something it cancelled                      | Nothing, as before.                                                                                                                                                                           |
| Nothing                                     | Nothing: no daemon is started until the client asks. One that crashes on a workspace is therefore not started again and again by sessions nobody uses.                                        |

- **Whole messages only.** The shim passes on a line when it has all of it, in both directions, so
  a daemon that dies in the middle of an answer leaves no half line before the next one's bytes, and
  half a request never reaches a daemon. What the client gets no sooner for that is a line it could
  not have read.
- **Any version.** After an update the shim is the old binary and the daemon the new one. `hello`
  from another version makes a daemon hand off; `resume` from one is served. The client keeps the tool
  list of the version it began with, which a 1.x daemon answers ([stability.md](stability.md)). To
  start a daemon, the shim runs what is at its own path by now, the new binary. A daemon that would
  speak another MCP revision than the client was told of cannot go on with the session, and it ends.
- **It has an end.** The shim looks for a daemon for 40 s, over the 30 s the last one may take to
  leave [a service manager's socket](#running-as-a-service); a look that fails (no process to be had, a
  disk that is full) is not the last one. Then every open call is answered with the reason, and the
  shim exits 4. A call that five daemons in a row did not live to take is answered with an error.
- **`ulsp daemon stop` ends the sessions**, with exit code 0: somebody wanted the daemon gone. (Where a
  call takes longer than [the first wait](#how-it-stops), it is cut off, and that session goes on.)
- **Version 1.2 and before** cannot do this, neither as a shim nor as a daemon. A session begun with
  one ends with its daemon a last time, and so does a newer one after a rollback to them.

What else a daemon knows of an MCP session, and what it means to lose it:

| State                                            | At the next daemon                                                                                                                                                                                                                                                                                                                             |
| ------------------------------------------------ | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Working directory, `initialize`, `initialized`   | Repeated.                                                                                                                                                                                                                                                                                                                                      |
| Requests in flight, cancelled ones               | As above.                                                                                                                                                                                                                                                                                                                                      |
| What `dedup: true` has seen sent                 | Forgotten: the source comes once more in full. The other way round, "sent earlier" for something that never arrived, cannot happen.                                                                                                                                                                                                            |
| What `map` leans on, where a long search stopped | Forgotten: the map is that of a new session, the search begins again.                                                                                                                                                                                                                                                                          |
| What a preview of a write showed                 | Forgotten: an `apply` is answered with its diff, `refused`, and the same call then writes it.                                                                                                                                                                                                                                                  |
| Workspaces                                       | Loaded from the cache by the next request that names them.                                                                                                                                                                                                                                                                                     |
| `#handles`                                       | The same: a hash of the symbol's key.                                                                                                                                                                                                                                                                                                          |
| Epochs                                           | `changes_since` takes those this daemon gave the session; one from before answers `no change history`: `settle`, and go on from there. A daemon that is killed takes the epochs since its last checkpoint with it (up to five minutes of them), and the next one gives their numbers to other changes: one that both gave out means the later. |
| Progress tokens                                  | In the repeated request. No tool reports progress today.                                                                                                                                                                                                                                                                                       |
| Roots, log level, subscriptions, list changes    | There are none: the server asks for no roots and offers `tools` alone.                                                                                                                                                                                                                                                                         |

**An editor's session ends with its daemon**, and the shim exits 4 (1 when the daemon was told to
stop). Its unsaved text is in the daemon. To carry that over, the shim would have to keep every open
document and apply each edit to it, a document store of its own in every editor's shim; one without
the text would answer from the disk while the editor shows something else. An editor starts a server that
ended again, by itself (VS Code) or by its restart command, and sends the documents then.

Code: `relay.cpp` (what is said to whom; no I/O), `pump.cpp` (three threads that block in the
kernel, one path on every platform), `shim.cpp` (finding a daemon). Because two versions meet here,
`resume`, its reply, one message a line and the ending stay as they are: `units_test.cpp` has their bytes.

| Lifecycle        | Behaviour                                                                                                                                                                                                                 |
| ---------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| SIGTERM          | Stop listening, answer what is in flight, leave the MCP sessions [to the next daemon](#a-session-outlives-its-daemon) and end the LSP ones, checkpoint, exit 0: [within 18 s](#how-it-stops), whatever hangs.             |
| `stop`           | The same, and ends the MCP sessions too.                                                                                                                                                                                  |
| idle             | No session and every workspace evicted for `ULSP_DAEMON_IDLE_EXIT` (default 30 min, `0` never): exit 0.                                                                                                                   |
| kill -9          | Nothing to clean: the next shim respawns, or one with an open session; the cache's atomic checkpoint is the only state.                                                                                                   |
| cache sweep      | At start, then on a session arriving once a day has passed: unused caches go ([cache.md](cache.md#hygiene)).                                                                                                              |
| logs             | `<cache base>/daemon.log`, size-capped and rotated (`core/log.hpp`), and [never in the way](#a-full-disk). An automatic update, another process, adds a line and never rotates it. No file outside cache and runtime dir. |
| a failed request | Is that request's: it is logged, the client is told or its connection closed, the other sessions go on (`engine/src/daemon/event_loop.hpp`). `daemon status` answers `could not answer`, exit 4.                          |
| crash            | `<cache base>/crashes/crash-<time>-<pid>.txt`, then dies of its signal ([crash-reports.md](crash-reports.md)).                                                                                                            |

`ulsp daemon status` prints every workspace, and whether this `ulsp` keeps itself up to date;
`ulsp daemon stats` the footprint (threads, anon/mapped RSS, context switches, the memory budget,
loaded workspaces, `at_rest`); `ulsp daemon stop` drains. Both pages give sizes and times with their unit; `--json` has bytes, seconds and
milliseconds.

### How it stops

A drain waits twice, for at most 9 s each: for the answers in flight, then for the workspaces
to checkpoint and give their cache's `writer.lock` back. Another SIGTERM or `stop` ends the wait
it is in; a handoff has no first wait, its sessions stay as long as they like (on a service
manager's socket, [not for ever](#running-as-a-service)). When the first wait is over, the sessions
that are left are closed without their answers. When the second one is, the process exits with
whatever still runs in it, and still 0: it did stop.

A thread in a disk that no longer answers (a dead NFS or FUSE mount) does not come back, and
neither does a client that never reads what it is sent. Without an end to the waiting, one of them
kept a daemon that no longer listened, and the locks of every workspace it had: its successor
could only read those caches. So each workspace is unloaded on its own thread, and one that hangs
keeps no other's lock. That comes before the exit, not with it: a thread the kernel cannot
interrupt keeps an exiting process, and what it had locked, until its disk answers, after
`kill -9` as well. A checkpoint that is cut off costs its work and nothing else.

9 s is over the 8 s a tool call may take, and twice that is under what a service manager waits
before it kills (launchd 20 s, `ulsp.service` 30 s).

### What the log says

`daemon.log` is one JSON object a line, for whoever runs the daemon. What to look for:

| `level` | Means                                                                                                                                                                                                                                                      |
| ------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `info`  | Ordinary: a daemon that starts or rests, a workspace that is loaded or evicted, `the index is whole, after 7710 ms: 127 files, …` once for each load, `caught up with 991 changed files in 29250 ms` after a branch switch or a pull. A save is not a line |
| `warn`  | Something outside ulsp is in the way, and what it costs: a config file that does not parse, a watch limit, a cache that was deleted                                                                                                                        |
| `error` | An answer or the saved index was lost, or ulsp itself is wrong: worth a report (`ulsp report`)                                                                                                                                                             |

A client that is closed while something is still on its way to it is not in there: each agent leaves
like that. Tests: `engine_daemon_host_log_test`, `engine_daemon_local_stream_test`.

### A full disk

It costs log lines, and nothing else. A record `daemon.log` does not take goes to stderr and is
counted (`log_records_lost` in `daemon status`, once there is one); the next record opens the
file again, and the first that fits comes after one that says how many are missing.

## Workspaces: lazy, independent, budgeted

- **Created by the first request that names a root** — MCP `projectPath` (default:
  the client's cwd), LSP `workspaceFolders` on the first request. No `init` needed.
  The realpath is the key; sessions on one root share one workspace. A home directory, `/`,
  `/usr` and their like are refused, with what to do, unless they say that they are a project
  ([cli.md](cli.md#which-repository)): a client started in `~` would have all of it read.
- **One host per workspace**: its own thread, its own two pools (bulk work at background
  priority, what a request waits for at normal: [concurrency.md](concurrency.md)), its own
  index — all only while loaded: a cold or evicted
  host has no thread. No lock is shared between workspaces; the
  registry's mutex guards its map only, never the making of a workspace, which reads the
  disk.
- **Live as soon as it is loaded.** The cache answers at once; what integrates an edit, the
  graph and the resolver, is restored behind that answer, so a save does not wait for it once
  a few seconds have passed ([what still does](performance.md#known-limits)). It takes memory
  a workspace that is only read would not need (450k symbols: 41 MB of heap for the answers,
  560 MB live), which the memory budget counts, with what is known of the places that
  questions asked about (`ReadPlaces`, at most 4 MiB). A reader of another process's cache goes live
  at its first own edit only.
- **Demand indexing.** A request integrates the files it needs first: named paths,
  files whose name or content holds a query token, those that define it before the rest
  ([mcp.md](mcp.md#the-index-behind-the-tools)), then their imports two hops deep.
  The rest integrates in priority-ordered chunks (doubling from 64 to 2048 files), each
  preemptible by the next request. Every answer's `index:` line counts the files
  still pending (`epoch N · pending K files`); `settle` waits for zero.
- **At most two bulk indexes at a time**, process-wide (`session::IndexSlots`): ten cold
  repositories opened together would otherwise share eight cores and the memory of ten
  graphs. A workspace that waits still answers: what a request needs is integrated
  without a slot (up to 256 files). A request that waits for a whole index (`settle`)
  goes first: background work gives its slot back at its next chunk. It waits in line on
  its client's thread, never on the host's, and leaves the line when its time is up: the
  workspace keeps answering others meanwhile.
- **Idle offload.** A workspace no client request used for `ULSP_WORKSPACE_IDLE`
  (default 1 h) is unloaded with its sessions still attached
  ([below](#idle-offload)).
- **Grace and budget.** A workspace with no session is evicted after
  `ULSP_WORKSPACE_GRACE` (default 10 min). Over `ULSP_MEMORY_BUDGET` (default
  `min(25 % RAM, half of the cgroup's memory limit, 4 GiB)`), the least recently used —
  idle ones first — checkpoints and drops its heap; its next request reloads warm from the
  cache. `status` lists an evicted one for a day after the last session that had it, and then
  forgets it. It reports anonymous and mapped RSS apart, and both it and `stats` what the
  budget came to. [Which limits count](config.md#environment): v1 and v2 alike.

### Idle offload

Agents keep sessions open for days. A repository nobody asked about for an hour costs
its cache on disk and nothing else: heap, host thread, background pool, file watch,
cache mappings and writer lock all go. The sessions stay connected; the next request
reloads the workspace from its cache, walks the disk against it, and answers with what
changed meanwhile (more than 256 changed files: the ones the request needs first, the
`index:` line counts the rest). Tests: `offload_test.cpp`, `lsp_offload_test.cpp`.

| Question                   | Rule                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        |
| -------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| What is a use              | An MCP tool call or LSP request naming the workspace, a document opened, edited or saved in it, a session attaching. The hour counts from the end of the last request.                                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| What is not                | Watcher events, `didChangeWatchedFiles`, background indexing, pings, `status` / `ulsp/status`, diagnostics the server publishes, a document closed, a federated question asked of another workspace. None of them reloads an unloaded one either.                                                                                                                                                                                                                                                                                                                                                                           |
| Open and unsaved documents | They do not hold the workspace: buffers live in the LSP session, not in the index. They stay, unsaved text included, and win over the disk as before. Which files are open is told to the reloaded index again.                                                                                                                                                                                                                                                                                                                                                                                                             |
| A request at the deadline  | The unload runs on the host's thread, between requests, and is called off if a request began or ended after it was decided. A request already answered keeps its immutable snapshot.                                                                                                                                                                                                                                                                                                                                                                                                                                        |
| LSP requests               | Only a first load is answered around: from the open documents, or with an error that says the index [is not complete](lsp.md#while-the-index-is-not-complete). An evicted folder is waited for, up to the 8 s answer deadline; a reload slower than that answers from the cached state until it has caught up (MCP marks the answer `partial`). Before the cache is read and the disk walked there is no state to answer from: MCP says the workspace is still loading and to retry, LSP does as during a first load. Opening, editing or saving a document starts the reload early. The same after an eviction for memory. |
| Handles                    | A `#handle` is a hash of the symbol's key: the same symbol after the reload, or not found ([ADR 0009](../architecture/decisions/0009-symbol-key-and-wire-identity.md)).                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
| Epochs                     | Never reused in a process, until the workspace is forgotten: a reload starts at the epoch the cache holds, or past the last one published when the cache does not hold that state. `changes_since` an epoch from before answers `no change history`.                                                                                                                                                                                                                                                                                                                                                                        |
| No session left            | Evicted after the shorter of the 10 min grace and the idle time.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
| Memory budget              | Independent: over budget, least recent use decides, whatever the idle time.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 |
| Daemon idle exit           | Unchanged: an attached session keeps the process up, its workspaces unloaded or not.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        |

## Many processes, one cache: the writer election

Runner mode (`--no-daemon`) means many processes, several on one repo. Per cache
directory, the process holding `flock(writer.lock)` writes checkpoints; every other
is a reader: it never writes, integrates only what its own requests need, reloads
when the checkpoint's identity changes (inotify on the cache dir, stat otherwise),
and takes the lock over when the writer exits — however it exits. A draining old
daemon beside its replacement is not this case: another version, or another cache format,
has a cache directory and a `writer.lock` of its own ([cache.md](cache.md)).

A lock on a file that was deleted keeps nobody out. So a writer whose cache directory is gone
(`rm -rf ~/.cache`) takes the lock on the file that is there now and saves its index at once,
or is a reader from then on when another process was first (`deleted_cache_test.cpp`). And a
lock is only given out on the file its name still leads to (`core::FileLock`), so the sweep and
a process that opens the same cache in that moment never both have it.

A checkpoint the reader refuses all the same (damaged, or not what its number says) is not
waited for: the reader indexes on its own, does not reopen the ones that follow, and writes
from the index it built when the writer leaves (`unreadable_writer_test.cpp`). Before, it
held what its requests had pulled in, 47 of 2,737 files in the soak, for as long as an old
session lived.

## Scheduling: FIFO, per workspace

Every session's requests run on one interactive pool (`core::InteractivePool`, one
worker per core), queued per workspace ([ADR 0023](../architecture/decisions/0023-per-workspace-fair-queueing.md)):

- **A queue per workspace.** An MCP call is queued under the root its `projectPath`
  names (else the session's working directory), as spelled: the I/O thread computes it
  per message and never touches the disk or waits for a worker's lock, so a root named
  through a symlink or with `..` is a queue of its own. An LSP session is one queue,
  under the first folder it initialized: a document's messages are ordered within one
  queue only.
- **Turns.** A free worker takes the next request of the next workspace with one that
  may run, and that workspace goes to the back of the line.
- **A cap.** One workspace runs on at most half the workers (at least one). Its
  further requests wait in its own queue, not on a worker, however many sessions ask
  — even when nothing else is queued: a workspace that took every idle worker would
  leave the next workspace's request to wait for one.
- **FIFO within a workspace.** No priority classes, no per-session shares. One
  document's messages (`didChange`, then the hover that needs it) never run two at
  once and start in arrival order, on whichever worker is free.

One I/O thread reads and writes for every session, so nothing a session does may hold it:
an editor's folders are opened on a worker, after `initialize` is answered
([lsp.md](lsp.md#workspace-folders)), and a session whose client left while a worker still
runs for it, or the thread that publishes its diagnostics, is kept (`stats` counts it) until
that is back, without anyone waiting but [a drain](#how-it-stops), and that not for long.
`engine_daemon_server_test` holds all of it against a workspace whose disk does not answer. The
cap is per workspace: editors on enough different workspaces of one such disk still take
every worker.

### A client that does not read

What a session may leave in the daemon's memory is limited, and nothing it is owed is dropped:

- **Answers.** Over 16 MiB of them waiting to be written, no further message of that session is
  read until it takes some. The rest of what it sent stays in the socket, and then the client
  itself waits to send. One answer larger than that still goes out.
- **Requests.** Nor while 256 of its messages wait or run. A cancellation is a message too: it is
  read once one of them is done.
- **Batches** (MCP) hold at most 256 messages, as their answers leave together.

As with any program behind a pipe, a client that asks a lot reads while it writes. The shim does
too: it never waits for the daemon to take a question before it takes an answer, or both would
wait for ever. 40,000 `tools/list` calls and no reader used to take the daemon to hundreds of
megabytes, and now to 80. Between the messages of a client that sends many at once, the I/O thread
turns to the others (every 64).
Runner mode has the same limits.

A request that waits for its workspace (a load, demand indexing, a reload, `settle`)
still waits on its worker, up to the 8 s answer deadline; the cap is what keeps those
waits from reaching another workspace. Pinned in-process by
`engine_mcp_fairness_test` (twelve sessions whose workspace never finishes loading,
and a warm workspace answered beside them as it is alone) and by the order tests of
`engine_fair_queue_test`.

The daemon soak measured what the old round-robin lanes cost and what this changed
([results](../research/2026-12-daemon-soak.md#fairness-one-workspaces-waits-are-every-workspaces-tail)):
an aggressive session on a warm workspace doubles its neighbours' median and leaves
their tail alone; requests waiting for an indexing workspace used to fill every lane,
and a 1 ms question about another repository waited 7.6 s (p90).

## Federation

Workspaces stay separate graphs. A workspace publishes the package its root manifest
names (`package.json`, `go.mod`, `Cargo.toml`, `pyproject.toml`); an import of that
package from another workspace is a moniker `<package>#<name>`. `search` and `symbol`
take `federated: true` to ask every loaded workspace and to list cross-workspace uses.
Two repositories that import each other answer in both directions; pinned end to end
by `tests/engine/mcp/mcp_federation_test.cpp`.

## Resource footprint

A daemon nobody uses must cost close to nothing. **At rest** — no session, every
workspace evicted — the process is the I/O thread blocked in `epoll_wait` and nothing
else:

- **Threads are lazy.** The interactive pool exists while a session is connected and is
  joined with the last one. A workspace's host thread, background pool, file watch and
  mapped cache exist only while it is loaded; a cold or evicted host has no thread. Each of
  the two pools starts with one thread and [takes more where tasks wait](concurrency.md): some
  ten for a workspace that is worked with on 8 cores, where two for each core had 60 worktrees at
  the 1024 that the unit allowed, and the next one could not be opened. A pool that gets no more goes on with
  those it has. `engine_thread_limit_test`, `engine_daemon_descriptors_test`.
- **Open files.** A session takes one, a workspace about three. At its start the daemon raises
  its limit to what the system allows, 65,536 at most (macOS 10,240): a shell gives 1024, macOS
  256. `engine_descriptor_limit_test`.
- **No polling.** The 1 s maintenance timer (grace eviction, budget) runs only while
  something is connected or loaded. At rest exactly one timer may be armed: the
  idle-exit deadline.
- **Memory goes back.** Unloading a workspace collects the heap its threads left behind
  and has every interactive worker collect its own: what another thread frees of a
  worker's heap stays resident until that worker's allocator runs, and an idle one's
  never does. A loaded workspace does the same between requests, each time 64 files were
  replaced (`WorkspaceHost::return_memory`): the bulk pool allocates the facts of a whole
  index and then sleeps, while saves replace them one by one, and without this a session
  that touched every file held them all a second time. `engine_daemon_returned_memory_test`
  counts the bytes. Once nothing is loaded, sessions or not, the compiled queries go.
  Going at rest drops every compiled tree-sitter query
  (`LanguageRegistry::drop_queries`: the next parse compiles them again, in a millisecond or
  two a language), then calls
  `mi_collect(true)` (mimalloc, the release allocator) and `malloc_trim(0)` (glibc).
  The release allocator runs without transparent huge pages (`cli/CMakeLists.txt`): a
  freed page inside one stays resident.
- **Bulk work yields.** The bulk pool's threads run at nice +10 relative to the
  daemon (capped at 19) and I/O best-effort level 7, on any init system. Not
  `SCHED_IDLE` and not the idle I/O class: a large change a request waits for is extracted
  on that pool, and under a build on every core those classes would starve it. On macOS they
  take the lowest place in the default QoS class, for the same reason: `PRIO_DARWIN_BG`
  and the utility class make every disk read wait (85 ms, 40 ms on a disk the kernel does
  not know for an SSD) while another program reads, and the launchd plist names neither
  `ProcessType Background` nor `LowPriorityIO`.

`ulsp daemon stats` prints the live numbers. `engine_daemon_idle_test` holds the
budget: freshly started and after eviction, 1 thread, ≤ 1 context switch and 0 CPU
ticks over a 2.5 s window (the 1 s maintenance tick would fire twice in it), no
inotify descriptor, no cache file mapped, anonymous RSS ≤ 16 MiB (owner decision
2026-12-15: at rest under ~16 MiB is acceptable; the property that matters is that it does
not grow). That property is the suite's second test: the polyglot workspace is loaded and
evicted five times, and the resting anonymous RSS after the last cycle may exceed the
first's by at most 1 MiB (measured: within 0.3 MiB, 8.2–9.4 MiB, Debug).

Measured on a 16-thread Linux box, dev (Debug) build, mimalloc, 10 s windows:

| State                                            | Threads | Anon RSS  | Mapped RSS | Wake-ups / 10 s | CPU |
| ------------------------------------------------ | ------- | --------- | ---------- | --------------- | --- |
| Before this change: fresh, no session            | 18      | 4.5 MiB   | 6.7 MiB    | 20              | 0   |
| Fresh, no session                                | 1       | 2.4 MiB   | 7.3 MiB    | 0               | 0   |
| Warm: one small repo (2 files), no session       | 18      | 25.8 MiB  | 11.5 MiB   | 112             | ~0  |
| Warm: developerz.ai (22,615 files), cold-indexed | 18      | 1,672 MiB | 22.0 MiB   | 112             | 0   |
| Warm: developerz.ai, reloaded from its cache     | 18      | 644 MiB   | —          | —               | —   |
| At rest after the small repos (idle test)        | 1       | 4.8 MiB   | 12.8 MiB   | 0               | 0   |
| At rest after developerz.ai reloaded from cache  | 1       | 3.6 MiB   | —          | 0               | 0   |
| At rest after developerz.ai **cold-indexed**     | 1       | 15.2 MiB  | 22.0 MiB   | 0               | 0   |
| At rest after the polyglot repo, queries dropped | 1       | 5.7 MiB   | —          | 0               | 0   |

Warm wake-ups are the host thread's 100 ms watcher pump plus the 1 s maintenance tick:
the cost of being loaded, not of being idle. A pump that finds nothing is seven system calls
on Linux (its poll and its wait, and whether the root, `ulsp.lock`, `writer.lock` and `index.ulix`
are the ones it knows; a reader of a cache that another process writes tries its lock too, six
more). It opens nothing in the repository and publishes nothing, also when the directory is gone:
`status` looks at that when it is asked (`engine_daemon_quiet_host_test`).

**Compiled queries are dropped at rest.** A cold index compiles every parsed language's
tree-sitter queries into the process-wide `LanguageRegistry::builtin()` (analysis/),
allocated on whichever worker parsed first, so they also pinned that worker's heap
pages after it exited: ~8.5 MiB with 4 workers, ~17 MiB with 16, for a repo touching
all fourteen grammars. Queries are held through a handle (`parse::Queries`), so going
at rest drops them safely and the next parse compiles them again; the idle test holds
the polyglot case to the same 16 MiB as the rest (5.7 MiB measured then, Debug, 16
cores; 7.1–8.9 MiB on 2026-12-15 with the language registry built by the first
workspace that loads, 6.3–8.3 MiB with it built at start, four runs each). A
workspace whose `ulsp.lock` installs plugins shares those official languages and
their queries; its installed languages' queries are dropped when it unloads.

## Running as a service

Three ways to run the daemon; the shim works with all of them unchanged — it connects,
and spawns only when nothing listens.

| Mode            | How                                                                      | Who starts it         | Who stops it                        |
| --------------- | ------------------------------------------------------------------------ | --------------------- | ----------------------------------- |
| Plain (default) | Nothing to install.                                                      | The first shim spawns | Idle exit; `ulsp daemon stop`       |
| systemd (Linux) | `ulsp service install`, then `systemctl --user enable --now ulsp.socket` | systemd, on a connect | Idle exit; systemd keeps the socket |
| launchd (macOS) | `ulsp service install`, then `launchctl bootstrap gui/$UID <plist>`      | launchd, on a connect | Idle exit; launchd keeps the socket |

`ulsp service install|uninstall|status [--dry-run] [--memory-high <size>]` writes the
units from [`packaging/`](../../packaging/) filled in for the running binary
(`ExecStart`, memory limits) into `$XDG_CONFIG_HOME/systemd/user/` or
`~/Library/LaunchAgents/`. It prints the `systemctl`/`launchctl` command and never runs
it: the product starts no other process ([ADR 0003](../architecture/decisions/0003-no-external-language-servers.md)).
`uninstall` refuses while `ulsp.socket` is enabled and leaves the directory as it found
it; `status` says what is installed, enabled, and whether a socket exists.

**Socket activation.** `ulsp.socket` listens at `%t/ulsp/%U.sock` — exactly
`$XDG_RUNTIME_DIR/ulsp/<uid>.sock`, where the shim connects — mode 0600. The first
connect starts `ulsp.service` with the socket on fd 3 (`$LISTEN_FDS`/`$LISTEN_PID`,
read natively, no libsystemd). The daemon checks it is a listening local socket bound at
that path (else exit 2: a unit listening elsewhere is a daemon nobody reaches), never
unlinks it, sends `READY=1` and `STOPPING=1` as datagrams to `$NOTIFY_SOCKET`
(`Type=notify`), and exits 0 when idle — systemd keeps listening and starts it again on
the next connect. On macOS the plist's `Listeners` socket arrives through
`launch_activate_socket` (compiled on `__APPLE__` only; untested in CI).

**The unit's limits.** `Nice=10`, `CPUWeight=20`, `IOWeight=20`, I/O best-effort 7
(not idle, as above), `MemoryHigh` (default 4G, `--memory-high`), `MemoryMax` 1.5× that,
`ULSP_MEMORY_BUDGET` half of it, `TasksMax=4096`. Sandbox: `ProtectSystem=strict`,
`ProtectHome=read-only` with `CacheDirectory=ulsp` and `ReadWritePaths=%t/ulsp` — it
reads any repository and writes only its cache and runtime directory —
`RestrictAddressFamilies=AF_UNIX` (no network, enforced), `SystemCallFilter=@system-service`,
`NoNewPrivileges`, `MemoryDenyWriteExecute`, `RestrictNamespaces`. No `PrivateTmp=`: a
repository under `/tmp` must stay visible.

**Upgrades under activation.** A client of a new version makes the old daemon hand off, but the
manager starts the successor only once the old daemon exits. So there the old daemon does not serve
its MCP sessions to their end: it answers what is in flight and leaves them
[to the successor](#a-session-outlives-its-daemon), and the client waits for no more than that. An
editor's session keeps the old daemon until it ends, or for 12 s. With [the two waits](#how-it-stops)
after that, the old daemon is gone within 30 s under either manager: systemd would kill it then
(`TimeoutStopSec`), launchd never would. `systemctl --user restart ulsp.service` after installing a
binary does the same without waiting for a client.

**No restart loop.** systemd gives a unit up that starts more than five times in ten seconds, and its
socket with it (`service-start-limit-hit`): from then on every daemon is a plain one, without the
unit's limits. A daemon that fails is spaced by `RestartSec=2`. One that exits 0 while a client
waits is started again at once, so the daemon sees to those itself:

- **A client of another version**, from a second installation, would have each daemon hand off to the
  same version again. In its first 3 s (`activated_rest`) an activated daemon refuses such a client and
  stays. The shim asks twice, waits as long, and asks again: by then an update that came right after
  the start is served, and a second installation is told that no daemon of its version came.
- **A plain daemon that runs** when `ulsp.socket` is enabled keeps the instance lock and the sessions it
  has. Nobody else reaches it any more, so the activated one does without the lock and serves beside it.
