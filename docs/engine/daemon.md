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

The daemon holds `<uid>.lock` for its whole life, so a second one exits at once; 16
shims started together start exactly one daemon (`engine_daemon_process_test`).
`spawn.cpp` is the product's only spawn site, pinned in
`scripts/lint/no-subprocess-allowlist.ts`.

Handshake, one line each way, before the protocol bytes:

```
client: ulsp/1 hello <version> <lsp|mcp|control> <cwd>
daemon: ulsp/1 ok <version> <pid>   |   ulsp/1 mismatch <version> <pid>
```

On a version mismatch the daemon stops listening, unlinks its socket and releases its
instance lock **before** replying; the shim spawns a daemon of its own version, and
the old one serves its own sessions until they end, then exits. The editor sees an
ordinary server start.

| Lifecycle       | Behaviour                                                                                                   |
| --------------- | ----------------------------------------------------------------------------------------------------------- |
| SIGTERM, `stop` | Stop listening, answer what is in flight, close every session, checkpoint, exit 0.                          |
| idle            | No session and every workspace evicted for `ULSP_DAEMON_IDLE_EXIT_MS` (default 30 min): drain and exit.     |
| kill -9         | Nothing to clean: the next shim respawns; the cache's atomic checkpoint is the only state.                  |
| logs            | `<cache base>/daemon.log`, size-capped and rotated (`core/log.hpp`). No file outside cache and runtime dir. |

`ulsp daemon status` prints every workspace; `ulsp daemon stop` drains.

## Workspaces: lazy, independent, budgeted

- **Created by the first request that names a root** — MCP `projectPath` (default:
  the client's cwd), LSP `workspaceFolders` on the first request. No `init` needed.
  The realpath is the key; sessions on one root share one workspace.
- **One host per workspace**: its own thread, its own background pool (threads at
  background priority), its own index. No lock is shared between workspaces; the
  registry's mutex guards its map only.
- **Demand indexing.** A request integrates the files it needs first: named paths,
  files whose name or content holds a query token, then their imports two hops deep.
  The rest integrates in priority-ordered chunks (doubling from 64 to 2048 files), each
  preemptible by the next request. Every answer's `index:` line counts the files
  still pending (`epoch N · pending K files`); `settle` waits for zero.
- **Grace and budget.** A workspace with no session is evicted after
  `ULSP_WORKSPACE_GRACE_MS` (default 10 min). Over `ULSP_MEMORY_BUDGET` (default
  `min(25 % RAM, 4 GiB)`), the least recently used — idle ones first — checkpoints
  and drops its heap; its next request reloads warm from the cache. `status` reports
  anonymous and mapped RSS apart.

## Many processes, one cache: the writer election

Runner mode (`--no-daemon`) means many processes, several on one repo. Per cache
directory, the process holding `flock(writer.lock)` writes checkpoints; every other
is a reader: it never writes, integrates only what its own requests need, reloads
when the checkpoint's identity changes (inotify on the cache dir, stat otherwise),
and takes the lock over when the writer exits — however it exits. A draining old
daemon beside its replacement is the same case.

## Scheduling: FIFO, deliberately

Request scheduling within each worker pool is plain first-in-first-out, with no
cross-session priority or fairness logic.

**This is a documented, accepted simplification, not an oversight.** A large burst
from one aggressive agent session _can_ measurably delay another session's
interactive request, including a human's. The cheap refinement, if real usage
demands it, is a two-queue split — currently-focused-document requests versus
everything else — not a multi-level fairness scheduler.

## Federation

Workspaces stay separate graphs. A workspace publishes the package its root manifest
names (`package.json`, `go.mod`, `Cargo.toml`, `pyproject.toml`); an import of that
package from another workspace is a moniker `<package>#<name>`. `search` and `symbol`
take `federated: true` to ask every loaded workspace and to list cross-workspace uses.
