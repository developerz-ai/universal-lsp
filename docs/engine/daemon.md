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
      ├─ present → hello, then forward bytes both ways
      └─ absent  → flock <uid>.spawn, connect again, else spawn `<self> daemon run`
                   (setsid, double fork, stdio on /dev/null), wait for the socket
```

On Windows the same shim connects to a local named pipe keyed by the user's SID
and runtime path. The pipe admits the owning user. The shim locks the spawn file
with `LockFileEx` before launching the same executable detached.

The daemon holds the instance lock until it stops listening, so a second one exits at once; 16
shims started together start exactly one daemon (`engine_daemon_spawn_race_test`).
`spawn.cpp` is the product's only spawn site, pinned in
`scripts/lint/no-subprocess-allowlist.ts`.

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

| Lifecycle       | Behaviour                                                                                                      |
| --------------- | -------------------------------------------------------------------------------------------------------------- |
| SIGTERM, `stop` | Stop listening, answer what is in flight, close every session, checkpoint, exit 0.                             |
| idle            | No session and every workspace evicted for `ULSP_DAEMON_IDLE_EXIT_MS` (default 30 min, `0` never): exit 0.     |
| kill -9         | Nothing to clean: the next shim respawns; the cache's atomic checkpoint is the only state.                     |
| cache sweep     | At start, then on a session arriving once a day has passed: unused caches go ([cache.md](cache.md#hygiene)).   |
| logs            | `<cache base>/daemon.log`, size-capped and rotated (`core/log.hpp`). No file outside cache and runtime dir.    |
| crash           | `<cache base>/crashes/crash-<time>-<pid>.txt`, then dies of its signal ([crash-reports.md](crash-reports.md)). |

`ulsp daemon status` prints every workspace; `ulsp daemon stats` the footprint (threads,
anon/mapped RSS, context switches, loaded workspaces, `at_rest`); `ulsp daemon stop`
drains.

## Workspaces: lazy, independent, budgeted

- **Created by the first request that names a root** — MCP `projectPath` (default:
  the client's cwd), LSP `workspaceFolders` on the first request. No `init` needed.
  The realpath is the key; sessions on one root share one workspace.
- **One host per workspace**: its own thread, its own background pool (threads at
  background priority), its own index — all three only while loaded: a cold or evicted
  host has no thread. No lock is shared between workspaces; the
  registry's mutex guards its map only.
- **Demand indexing.** A request integrates the files it needs first: named paths,
  files whose name or content holds a query token, then their imports two hops deep.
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
- **Idle offload.** A workspace no client request used for `ULSP_WORKSPACE_IDLE_MS`
  (default 1 h) is unloaded with its sessions still attached
  ([below](#idle-offload)).
- **Grace and budget.** A workspace with no session is evicted after
  `ULSP_WORKSPACE_GRACE_MS` (default 10 min). Over `ULSP_MEMORY_BUDGET` (default
  `min(25 % RAM, 4 GiB)`), the least recently used — idle ones first — checkpoints
  and drops its heap; its next request reloads warm from the cache. `status` reports
  anonymous and mapped RSS apart.

### Idle offload

Agents keep sessions open for days. A repository nobody asked about for an hour costs
its cache on disk and nothing else: heap, host thread, background pool, file watch,
cache mappings and writer lock all go. The sessions stay connected; the next request
reloads the workspace from its cache, walks the disk against it, and answers with what
changed meanwhile (more than 256 changed files: the ones the request needs first, the
`index:` line counts the rest). Tests: `offload_test.cpp`, `lsp_offload_test.cpp`.

| Question                   | Rule                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             |
| -------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| What is a use              | An MCP tool call or LSP request naming the workspace, a document opened, edited or saved in it, a session attaching. The hour counts from the end of the last request.                                                                                                                                                                                                                                                                                                                                                           |
| What is not                | Watcher events, `didChangeWatchedFiles`, background indexing, pings, `status` / `ulsp/status`, diagnostics the server publishes, a document closed, a federated question asked of another workspace. None of them reloads an unloaded one either.                                                                                                                                                                                                                                                                                |
| Open and unsaved documents | They do not hold the workspace: buffers live in the LSP session, not in the index. They stay, unsaved text included, and win over the disk as before. Which files are open is told to the reloaded index again.                                                                                                                                                                                                                                                                                                                  |
| A request at the deadline  | The unload runs on the host's thread, between requests, and is called off if a request began or ended after it was decided. A request already answered keeps its immutable snapshot.                                                                                                                                                                                                                                                                                                                                             |
| LSP requests               | Only a first load is answered around (from the open documents). An evicted folder is waited for, up to the 8 s answer deadline; a reload slower than that answers from the cached state until it has caught up (MCP marks the answer `partial`). Before the cache is read and the disk walked there is no state to answer from: MCP says the workspace is still loading and to retry, LSP answers from the open documents. Opening, editing or saving a document starts the reload early. The same after an eviction for memory. |
| Handles                    | A `#handle` is a hash of the symbol's key: the same symbol after the reload, or not found.                                                                                                                                                                                                                                                                                                                                                                                                                                       |
| Epochs                     | Never reused in a process: a reload starts at the epoch the cache holds, or past the last one published when the cache does not hold that state. `changes_since` an epoch from before answers `no change history`.                                                                                                                                                                                                                                                                                                               |
| No session left            | Evicted after the shorter of the 10 min grace and the idle time.                                                                                                                                                                                                                                                                                                                                                                                                                                                                 |
| Memory budget              | Independent: over budget, least recent use decides, whatever the idle time.                                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| Daemon idle exit           | Unchanged: an attached session keeps the process up, its workspaces unloaded or not.                                                                                                                                                                                                                                                                                                                                                                                                                                             |

## Many processes, one cache: the writer election

Runner mode (`--no-daemon`) means many processes, several on one repo. Per cache
directory, the process holding `flock(writer.lock)` writes checkpoints; every other
is a reader: it never writes, integrates only what its own requests need, reloads
when the checkpoint's identity changes (inotify on the cache dir, stat otherwise),
and takes the lock over when the writer exits — however it exits. A draining old
daemon beside its replacement is the same case, with one difference: its checkpoints
are in its own version's format, which the new binary refuses. A reader whose cache was
refused indexes on its own instead of waiting for them, does not reopen the ones that
follow, and when the old daemon leaves writes from the index it built
(`unreadable_writer_test.cpp`). Before, it held what its requests had pulled in, 47 of
2,737 files in the soak, for as long as an old session lived.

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
  mapped cache exist only while it is loaded; a cold or evicted host has no thread.
- **No polling.** The 1 s maintenance timer (grace eviction, budget) runs only while
  something is connected or loaded. At rest exactly one timer may be armed: the
  idle-exit deadline.
- **Memory goes back.** Unloading a workspace collects the heap its threads left behind
  and has every interactive worker collect its own: what another thread frees of a
  worker's heap stays resident until that worker's allocator runs, and an idle one's
  never does. Once nothing is loaded, sessions or not, the compiled queries go.
  Going at rest drops every compiled tree-sitter query
  (`LanguageRegistry::drop_queries`: the next parse compiles them again), then calls
  `mi_collect(true)` (mimalloc, the release allocator) and `malloc_trim(0)` (glibc).
  The release allocator runs without transparent huge pages (`cli/CMakeLists.txt`): a
  freed page inside one stays resident.
- **Background work yields.** Background pool threads run at nice +10 relative to the
  daemon (capped at 19) and I/O best-effort level 7, on any init system. Not
  `SCHED_IDLE` and not the idle I/O class: demand indexing for a waiting request runs on
  that pool, and under a build on every core those classes would starve it. On macOS they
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
the cost of being loaded, not of being idle.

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
`ULSP_MEMORY_BUDGET` half of it, `TasksMax=1024`. Sandbox: `ProtectSystem=strict`,
`ProtectHome=read-only` with `CacheDirectory=ulsp` and `ReadWritePaths=%t/ulsp` — it
reads any repository and writes only its cache and runtime directory —
`RestrictAddressFamilies=AF_UNIX` (no network, enforced), `SystemCallFilter=@system-service`,
`NoNewPrivileges`, `MemoryDenyWriteExecute`, `RestrictNamespaces`. No `PrivateTmp=`: a
repository under `/tmp` must stay visible.

**Upgrades under activation.** A client of a new version makes the old daemon hand off,
but the manager starts the successor only once the old daemon exits, so that client
waits for the old sessions to end. After installing a new binary, run
`systemctl --user restart ulsp.service`.
