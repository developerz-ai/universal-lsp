# 0015 — Lazy, on-demand workspaces and cross-process sharing

**Status:** Accepted, amended below (idle offload under attached sessions; sessions that outlive
their daemon)
**Date:** 2026-12-07

## Context

- Two or more teams of agents run on one PC against two or more repos at once. Each
  team is several processes: editors and long-lived agents reach the shared daemon
  ([0013](0013-process-modes-daemon-and-runner.md)); dz runners spawn many
  `ulsp serve --mcp --no-daemon` processes, several of them on the same repo.
- codegraph needs an explicit `init` per repo before the first answer, and its
  per-project daemons each index independently ([research](../../plans/2026/12/07/101-finish-engine-replace-codegraph/research.md)).
  A first query against a repo nobody indexed must still answer, and quickly.
- The engine cache ([0014](0014-engine-cache-location-and-index-marker.md)) is keyed
  by realpath and replaced atomically: readers never see a torn checkpoint, but
  nothing stops two processes from both writing one.
- A workspace's heap state is large (symbols, facts, graph); a daemon serving
  many repos must bound it without losing the warm cache.

## Decision

**A workspace exists because a request named it.** There is no registration step.

| Seam                 | Rule                                                                                                                                                                                                                                                                                                                                                                                  |
| -------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Naming a root        | MCP `projectPath`, else the session's cwd; LSP `workspaceFolders`/`rootUri`. Canonicalised by `realpath`; the realpath is the workspace's identity in the daemon and the cache.                                                                                                                                                                                                       |
| Registry             | Root → workspace host, one per root per process. Refcounted by sessions; kept for a grace period (default 10 min) after the last one leaves. Each host owns its thread, its background pool and its index — no lock is shared between two workspaces.                                                                                                                                 |
| States               | `cold` (no usable cache) → `indexing` → `warm`; `evicted` (heap dropped, cache on disk) reloads on the next request.                                                                                                                                                                                                                                                                  |
| Demand indexing      | A cold workspace answers before it is fully indexed. The query's files come first: named paths, files whose name or content contains a query token, then their imports transitively to a bounded depth. Those integrate on the host before the answer; the rest integrate in priority-ordered chunks, each preemptible by the next interactive request.                               |
| Completeness         | Every answer's `index:` line counts the files still pending. `settle` waits for zero.                                                                                                                                                                                                                                                                                                 |
| Memory               | One global budget per process (default `min(25 % RAM, 4 GiB)`, `ULSP_MEMORY_BUDGET` overrides). Over budget, the least recently used idle workspace checkpoints and drops its heap; its next request reloads warm from the cache.                                                                                                                                                     |
| Cross-process writes | Per cache directory, one writer, elected by `flock(LOCK_EX \| LOCK_NB)` on `<cache>/writer.lock`, held for the writer's lifetime. Every other process on that root is a reader: it loads the checkpoint, integrates disk changes in memory, never writes, and reloads when the checkpoint's identity changes. A reader retries the lock and takes over writing when the writer exits. |
| Federation           | Across workspaces of one process, by package name: a workspace exports `name → root` from its manifest (`package.json`, `go.mod`, `Cargo.toml`, `pyproject.toml`); an import whose spec starts with another workspace's package name is a moniker `(workspace, name)`. A federated query walks each workspace's own graph and joins on monikers. There is no merged graph.            |

The same registry runs in both process modes: the daemon serves many sessions on
many roots; a runner serves one session, usually on one root. The writer election
is what keeps both modes, and a draining old daemon beside its replacement, from
writing one cache twice.

## Consequences

- No `init` is required to ask a question over MCP; `init` remains the way to build the
  full index ahead of time and to write the dz marker. A shell command indexes nothing nobody
  asked for: before `init`, or an MCP server's first answer there, it exits 3 and names
  `ulsp init`. (Amended 2026-12-25: where another version's index is, it builds its own.)
- The first answer on a cold repo is partial by design and says so; agents that need
  a complete view call `settle`.
- Answers in a reader process can lag the writer's checkpoint, never the disk: a
  reader integrates changes itself, it only does not persist them.
- An evicted workspace costs its cache on disk and a reload of milliseconds.
- A version-mismatch respawn needs no special cache handling: the old daemon holds
  the writer locks until it exits, the new one reads until then.

## Alternatives rejected

- **Explicit registration (`ulsp init` before any query).** codegraph's model; the
  first query on a fresh checkout fails, and agents do not run setup steps.
- **Index the whole repo before the first answer.** Minutes on a large repo, for a
  question about three files.
- **One lock per checkpoint write only (the status quo).** Two processes still both
  index and both write; work is duplicated and the later write silently wins.
- **A coordinator process for runners.** It is a daemon by another name, which runner
  mode exists to avoid ([0013](0013-process-modes-daemon-and-runner.md)).
- **A merged multi-repo graph.** Unbounded memory, and one repo's change invalidates
  all of it.
- **Per-workspace memory caps.** A small repo's unused headroom cannot help a large
  one; a global budget with LRU can.

## Amendment (2026-12-07): at rest, idle exit, socket activation

**Context.** The daemon is per user and long-lived; most of its life nothing uses it.
A process that keeps a thread per core, a 1 s janitor and a 100 ms host tick per
evicted workspace costs wake-ups and memory forever for nothing.

**Decision.**

| Seam              | Rule                                                                                                                                                                                                                                                                                            |
| ----------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| At rest           | No session, every workspace evicted: the I/O thread blocked in the kernel and nothing else. The interactive pool exists while a session is connected; a host's thread, pool, watch and mapped cache only while it is loaded. Going at rest hands freed heap back (`mi_collect`, `malloc_trim`). |
| Timers            | The 1 s maintenance timer runs only while something is connected or loaded. At rest exactly one timer may be armed: the idle-exit deadline. No polling loop decides idleness.                                                                                                                   |
| Idle exit         | `ULSP_DAEMON_IDLE_EXIT` after going at rest (default 30 min; `0` never). Exit status 0: not a failure to a service manager.                                                                                                                                                                     |
| Socket activation | systemd (`$LISTEN_FDS`, fd 3) and launchd (`launch_activate_socket`) may hand over the listening socket. The daemon checks it is bound where the shim connects, never unlinks it, and speaks `sd_notify` natively (`READY=1`, `STOPPING=1`). No libsystemd.                                     |
| Service units     | `packaging/` ships them; `ulsp service install` writes them filled in for the running binary and prints the enable command. The engine never runs `systemctl`/`launchctl` ([0003](0003-no-external-language-servers.md)).                                                                       |
| Priority          | Background pool: nice +10 relative and I/O best-effort level 7 — not `SCHED_IDLE` or the idle I/O class, because demand indexing for a waiting request runs on that pool and would starve under a build.                                                                                        |

**Consequences.** Idle exit and activation compose: the daemon exits when idle, the
manager keeps the socket, the next connect starts it again. A version hand-off under
activation cannot start the successor early — the manager starts it only after the old
daemon exits, so there the old daemon leaves its MCP sessions to the successor
([below](#amendment-2026-12-25-an-mcp-session-outlives-its-daemon)).

**Rejected.** A watchdog or keep-alive ping (a wake-up by design); libsystemd (a
dependency for two datagrams and one environment check); `PrivateTmp=` in the unit
(repositories under `/tmp` would vanish from the daemon's view).

## Amendment (2026-12-15): idle offload under attached sessions

**Context.** Eviction started only once a workspace had no session. Coding agents keep
sessions open for days over up to ten projects, so nothing was ever evicted.

**Decision.** A workspace no client request used for `ULSP_WORKSPACE_IDLE` (default
1 h) is unloaded, sessions attached or not, and reloads on its next request. What counts
as a use, and what happens to open documents, requests in flight, handles and epochs, is
[daemon.md, "Idle offload"](../../engine/daemon.md#idle-offload). The grace period, the
budget and the daemon's idle exit keep their rules.

**Consequences.** The first request after an idle hour pays the reload. The history
behind `changes_since` restarts with it. Every path that reads a workspace must tolerate
it being evicted under a live session: an LSP request reloads it, where it used to
answer from the open documents alone for the rest of the session.

**Rejected.** Keeping a workspace loaded while a document is open in it (an editor left
open is the case this is for, and buffers never lived in the index); counting watcher
events as use (a build writing files would keep an abandoned project in memory).

## Amendment (2026-12-25): an MCP session outlives its daemon

**Context.** Agents keep sessions for days, and since [0033](0033-ulsp-keeps-itself-up-to-date.md)
the binary changes under them by itself. A daemon that was restarted, killed or out of memory ended
every open session with it, and somebody had to reconnect each agent by hand (issue #434).

**Decision.** The shim owns the session, and the daemon serves it for as long as it lives. The shim
remembers the client's handshake and each request until its answer has come. When the daemon goes, it
takes both to the next one, once the client asks for something. Rules and limits:
[daemon.md](../../engine/daemon.md#a-session-outlives-its-daemon).

- **A daemon of any version takes a session that says `resume`.** Exact match stays the rule for a
  new session. This makes a part of the handshake, and the ending, a contract between versions, which
  [0024](0024-what-one-point-zero-promises.md) had left open: a test has their bytes.
- **At most once for a call that may have written**, at most twice for one that reads.
- **LSP is left as it was.** An editor's unsaved text lives in the daemon.

**Consequences.** The shim reads the messages it used to pass on as bytes: it parses each request, and
of an answer as much as it takes to find the id (ours have it first). It holds an answer until it has
the whole line. It has three threads, all blocked while nothing is said. A session begun with 1.2 or
before ends with its daemon a last time.

**Rejected.**

- **Execute the new binary in the shim's place** (`execve`, the session handed over in a file). There is
  no such call on Windows, and what is handed over would be a format between versions as well, and a
  larger one than one line and the protocol the client already speaks.
- **The shim starts a daemon of its own version.** Its binary is gone from the disk after an update, and
  two versions would hand off to each other for as long as sessions of both ask.
- **Reconnect at once.** Ten idle sessions would start a daemon nobody asked, and one that crashes as it
  loads a workspace would be started for ever.
- **Answer every open call with an error and let the agent repeat it.** Simpler, and most calls only
  read: an agent that is told of a failure may as well give the tool up.
- **Replay `didOpen` for editors.** It takes the text as it is now, so a document store in the shim, for
  clients that start their server again by themselves.

## Amendment (2026-12-25): after an update, and what an unfinished index may say

**Context.** Since 1.1.0 ulsp updates itself, daily, and each version has a cache of its own
([0014](0014-engine-cache-location-and-index-marker.md)). So "a workspace exists because a request
named it" met every user after every release: the command line sent them to `ulsp init`, and the first
question of a session paid for the whole index. And the first answers of a cold workspace were marked
`ok` or `not_found` while thousands of files were pending; on django `impact` said "0 dependents" of a
function with six.

**Decision.**

| Seam                 | Rule                                                                                                                                                                                                                          |
| -------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Consent              | An index of another version, of the tree that is there now, says that the owner wants this repository indexed. This version then builds its own unasked: the command line before it answers, a session from `initialized` on. |
| Any other repository | Stays lazy: nothing is read before the first question.                                                                                                                                                                        |
| Unfinished index     | While files are pending no front-end says that something is not there, or gives a list as whole: MCP `partial`, LSP an error, the command line a note.                                                                        |

**Consequences.** Clients start their servers in every directory they are opened in. Indexing each at
`initialized` was measured and rejected: 18 s of CPU and 220 MiB kept for an hour, for django (3,500
files), in sessions that mostly ask nothing; a first question gets its first answer in about a second
either way. A client that reads `partial` as "ask again" now does so until a cold index is whole, not until
the call's own files are in.
