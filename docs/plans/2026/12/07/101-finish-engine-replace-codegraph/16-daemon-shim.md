# 16 — Daemon, shim, sessions, multi-project

> Part of [overview.md](overview.md). Depends on: 07, 08, 12, 13, 15, 01 (ADR 0013). Blocks: 22, 24, 26.
> Owner agent: `engine-dev`. Area: `daemon/`, `engine/src/daemon/`, `engine/src/session/`, `tests/engine/daemon/`.
> Read first: `docs/engine/daemon.md`, spec §6.3.

## Why

One warm process serves many editor windows, many agent sessions and many unrelated
projects (spec §6.3). codegraph runs one detached daemon per project and has
recurring pid-file, watchdog and version-skew bugs (research.md). dz needs the
opposite for runners: no detached process at all (dz contract #17).

## Files

| File                                              | Job                                                                                                                                                                                                                                                                                                                                                                                         |
| ------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `daemon/main.cpp`                                 | Wiring only: the `universal-lsp` daemon target (declared in `daemon/CMakeLists.txt`, which today is comments only).                                                                                                                                                                                                                                                                         |
| `daemon/shim_main.cpp`                            | `universal-lsp-shim` (or `ulsp serve --lsp/--mcp` without `--no-daemon`): connect to the socket. If it is absent, take a lock with `flock` on the lockfile, spawn the daemon (the **only** allowlisted spawn in the no-subprocess guard), wait for the socket, then forward bytes both ways. Version handshake on connect: on mismatch, ask the old daemon to drain and exit, then respawn. |
| `engine/src/daemon/socket.{hpp,cpp}`              | Unix socket at `$XDG_RUNTIME_DIR/ulsp/<uid>.sock` (0600), or a Windows named pipe with an owner-only DACL. Never a TCP port (ADR rejects it).                                                                                                                                                                                                                                               |
| `engine/src/session/session.{hpp,cpp}`            | Per-connection LSP or MCP handshake, open-document set, focus history, dedup set.                                                                                                                                                                                                                                                                                                           |
| `engine/src/session/workspace_registry.{hpp,cpp}` | Root → `WorkspaceState`, refcounted, grace period (default 10 min) after the last session. Workspaces are fully independent (no cross-workspace locks).                                                                                                                                                                                                                                     |
| `engine/src/session/memory_budget.{hpp,cpp}`      | Global budget (default min(25% RAM, 4 GiB), or set in config). LRU eviction drops heap state and unmaps; mapped clean pages are free to reclaim. Anon RSS and mapped bytes are reported separately.                                                                                                                                                                                         |
| `engine/src/session/federation.{hpp,cpp}`         | Multi-project: cross-workspace edges resolved by package name → `(workspace, symbol key)` (SCIP-style moniker strings, stored per export). Federated walk, never a merged graph.                                                                                                                                                                                                            |
| `engine/src/daemon/lifecycle.{hpp,cpp}`           | Idle exit after the last workspace is evicted plus 30 min. Log rotation (size-capped). No registry files outside the cache and runtime dirs. SIGTERM drains. Crash-safe: no state the cache can't rebuild.                                                                                                                                                                                  |

## Runner mode (`--no-daemon`, ADR 0013)

In-process engine, single workspace. Exits on stdin EOF or parent death (14).
Zero network (there is no networking code in the binary at all: the guard flags
socket APIs outside `daemon/socket`). `DO_NOT_TRACK` is moot because there is no
telemetry. Handshake ≤ 1 s with a warm cache.

## Tests (`tests/engine/daemon/`, label `integration`)

- Spawn race: 16 shims started at once give exactly one daemon.
- Version mismatch: an old daemon is drained and replaced; clients reconnect transparently.
- Isolation: a pathological workspace (a 5M-line generated file, a watch storm) does not move another workspace's p99 by more than 10%.
- Eviction under budget: the LRU workspace is evicted; a reconnect reloads warm from cache.
- Kill -9 the daemon mid-index: the next shim respawns it, the cache stays consistent.
- Runner mode: no file is created outside the cache dir (checked by an `inotify` watch on `$HOME` during the test).

## Done when

- Two editors, three MCP agents and two projects run concurrently against one daemon in the soak test (22) for 1 h with flat RSS and no errors.
