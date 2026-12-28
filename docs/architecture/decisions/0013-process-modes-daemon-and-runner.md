# 0013 — Two process modes: a shared per-user daemon, and `--no-daemon` runner mode

**Status:** Accepted, amended by [0016](0016-distribution-and-explicit-self-update.md) (networking) and
[0033](0033-ulsp-keeps-itself-up-to-date.md) (detached updater spawn)
**Date:** 2026-12-07

## Context

- Spec §6.3 (`docs/spec.md:88-95`) and [daemon.md](../../engine/daemon.md): one
  persistent daemon per user, reached through a stdio shim, shared across editors,
  agents and projects.
- CI runners and agent sandboxes need the opposite (dz contract #8, #9): no detached
  process surviving the job, exit on stdin EOF or parent death, no registry under
  `$HOME`, zero network egress.
- codegraph runs a detached daemon per project with pid files, a watchdog and
  proxies: 288 MB + 50 MB watchdog per root, OOM at 4 GB, unrotated logs, version
  skew bugs ([research](../../plans/2026/12/07/101-finish-engine-replace-codegraph/research.md)).

## Decision

| Mode              | Entry                                           | Behaviour                                                                                                                                                                                                                                                       |
| ----------------- | ----------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **Shared daemon** | shim, `ulsp serve --lsp` / `--mcp`              | Connect to `$XDG_RUNTIME_DIR/ulsp/<uid>.sock` (0600) or an owner-only named pipe. Absent ⇒ `flock` the lockfile, spawn the daemon, wait, forward bytes. Version handshake; mismatch ⇒ drain old, respawn. Idle exit 30 min after the last workspace is evicted. |
| **Runner**        | `ulsp serve --mcp --no-daemon`, batch CLI verbs | In-process engine, one workspace. Exits on stdin EOF or parent death (`PR_SET_PDEATHSIG`, kqueue `NOTE_EXIT`, Windows job object). Creates no file outside the cache dir ([0014](0014-engine-cache-location-and-index-marker.md)).                              |

- **The no-subprocess guard pins the shim's spawn seam.** The shim starts the daemon there and,
  since [0033](0033-ulsp-keeps-itself-up-to-date.md), also starts `ulsp update --auto=run` detached.
  Only the detached updater can wait for Windows sharing contention; the shim goes on serving.
  It spawns this same binary, never another tool ([0003](0003-no-external-language-servers.md)).
  The guard also pins `ulsp update` running the staged binary it installs
  ([0016](0016-distribution-and-explicit-self-update.md#amendment-2026-12-22--the-new-binary-is-run-before-it-replaces-the-old)).
- **Serving never networks.** As amended by 0016 and 0033, networking belongs to separate commands,
  not the serving library. The shim and daemon communicate only over a local socket or named pipe;
  the network guard enforces the separation.
- **No telemetry.** Nothing to opt out of.
- Same engine, same answers in both modes; mode changes lifecycle and transport only.

## Consequences

- Editors and long-lived agents get warm state across sessions and projects.
- Runners get a process tree that dies with the job and leaves only the cache.
- Two lifecycles to test: spawn race (16 shims ⇒ one daemon), version replacement,
  kill -9 recovery for the daemon; EOF / parent-death exit and an `inotify` watch on
  `$HOME` for runner mode.
- Runner mode pays a warm-cache load per process (target ≤ 1 s handshake).

## Alternatives rejected

- **Daemon only.** Detached processes outlive CI jobs and sandboxes; dz contract #8
  forbids them.
- **Runner only.** Every editor window and agent session reloads and re-watches the
  same workspace; spec §6.3's shared warm state is lost.
- **One daemon per project (codegraph).** N processes, N watchers, N memory
  budgets; per-root pid files and watchdogs are where its bugs live.
- **TCP port.** Network-exposed, needs auth; rejected by spec §6.2 and CLAUDE.md.
- **A `--daemon` / `--no-daemon` default flip by config.** The mode is chosen by the
  entry point, not a feature flag.
