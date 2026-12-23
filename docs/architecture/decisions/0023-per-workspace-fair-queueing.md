# 0023 — Interactive requests queue per workspace; FIFO within one, no priorities

**Status:** Accepted; built 2026-12-22 (see Implementation)
**Date:** 2026-12-21

## Context

- Spec §6.3 and CLAUDE.md chose FIFO per worker pool with no cross-session fairness, as
  an accepted v1 trade: one aggressive session may delay another's request. #363 asked
  for the decision again, from a soak of the real thing.
- The daemon already isolates workspaces where they do background work: each has its own
  host thread, background pool and index, and at most two index in bulk at once
  (`session::IndexSlots`). What they share is the interactive pool: one FIFO lane per
  core, and each MCP session's requests go to the lanes in turn (`rpc::Dispatcher::lane_for`).
- A request that must wait for its workspace (demand indexing, a reload after offload or
  a kill, `settle`) waits on its worker, up to the 8 s answer deadline.
- The soak ([results](../../research/2026-12-daemon-soak.md#fairness-one-workspaces-waits-are-every-workspaces-tail)):
  - An aggressive agent on a warm workspace (8 calls/s, no think time) took the other
    nine workspaces' median from 12–21 ms to 30–40 ms and left their p99 where it was
    (1.3–1.8 s without it, 1.7–2.1 s with it).
  - Every workspace had the same tail: in the calm half hour a 127-file repository's
    p99 was 1.30 s, a 15,000-file one's 2.1 s, though the small one's own work is a few
    milliseconds.
  - Isolated: a small warm workspace's `search` answered in 1.3 ms (p50) alone, 8.6 ms
    beside twelve clients flooding another warm workspace, and 116 ms p50, 7.6 s p90,
    18.8 s max beside twelve clients of a 15,000-file workspace being indexed. Twelve
    waiting requests filled the eight lanes; a 1 ms question queued behind them.

## Decision

- **Interactive requests queue per workspace.** A worker that comes free takes the next
  request of the next workspace with one waiting, in turn: a free worker serves another
  workspace before it serves this one twice.
- **One workspace holds at most half the workers, and never fewer than one:** its cap is
  `max(1, workers / 2)`, rounded down. Its further requests wait in its own queue, not on
  a worker, however many sessions ask. The floor is what keeps a one-worker pool (a
  single-core host) serving at all: there half the pool is zero workers, and every
  request would wait forever; with it one workspace may hold the only worker.
- **FIFO within a workspace, no priorities.** No priority classes, no per-session
  shares, no focused-document queue: the soak found no case they would fix, and every
  one is a state nobody has run.
- LSP document lanes keep their stickiness inside the document's workspace.

## Consequences

- A workspace that loads, reloads, settles or indexes on demand delays its own requests,
  and no other workspace's beyond the half of the workers it may hold. On a one-worker
  pool the floor gives that one worker to whichever workspace has it: there no cap can
  isolate workspaces, and a waiting request delays every other until it answers.
- An aggressive session still slows its neighbours' median through the CPU it uses:
  measured at about 2× on a warm workspace, and accepted.
- The thread pool's "FIFO per pool, deliberately" comment and daemon.md's "Scheduling"
  section describe today's pool until this is built.
- Pinned when built: an in-process test of the soak's probe (a warm workspace's p99
  beside a cold one's waiting requests stays within a fixed factor of its p99 alone),
  one of a one-worker pool answering every workspace's requests, and
  `bin/qa daemon-soak`'s calm-window p99 per workspace.

## Alternatives rejected

- **Keep round-robin lanes (no change).** The tail of every workspace is the slowest
  workspace's waits; at ten repositories on one daemon, the 1 ms question waits seconds.
- **Release the worker while a request waits for its workspace** (a continuation when
  the host has integrated what it needs). Removes the cause at its root, and rewrites
  every tool handler around a callback; the cap above bounds the same harm with one
  queue.
- **Least-loaded lane instead of round-robin.** Helps until every lane holds a waiter,
  which is exactly the case measured.
- **Priority for the focused document or for humans** (the spec's "cheap refinement").
  Agents, the primary client, have no focused document; and the delay measured is
  between workspaces, not between kinds of client.

## Implementation (2026-12-22)

- `core::InteractivePool` over `core::detail::FairQueue` replaces the per-worker lanes.
  The cap is `max(1, workers / 2)`: a one-worker pool still runs every workspace (FIFO,
  as before), and it holds when the pool is otherwise idle, or the next workspace's
  first request would wait for a worker — the measured case.
- **The queue key is a scheduling hint, not an identity.** The I/O thread computes it for
  every message, and every connection shares that thread: the key comes from the message
  and from what the connection fixed at its start, never from the disk and never under a
  lock a worker may hold. Which workspace answers is resolved on the worker
  (`Session::workspace`), so a key that differs from it costs fairness, never an answer.
  - An MCP call's key is the root its `projectPath` names, joined to the session's working
    directory, without `.` and doubled or trailing slashes. `..` is kept as spelled: after
    a symlink it is the parent of the link's target, which only the disk knows, and
    collapsing it would put one workspace's calls under another's cap.
  - So a root spelled through a symlink or with `..` is a queue of its own, as is the
    directory of a client started below its repository's root (only the disk knows that
    root): a workspace asked for under two spellings may hold two shares of the workers.
  - An LSP session is one queue: the first folder its `initialize` named (its working
    directory when it named none), taken once. Editors start every server in one
    directory, so that directory says nothing; and a document's order holds within one
    queue only, so the key must not change. The session's other folders share that queue.
    Two editors with the same document open share its serial as well: their messages for
    it take turns, in arrival order.
  - The first task under that key opens the session's folders, which reads the disk: the
    I/O thread answers `initialize` without them. What the client sends next waits for it
    in the session (`rpc::Dispatcher::run_ahead`), not under a serial key of the queue:
    a serial would run those messages one at a time, and they may run side by side.
- Tasks that may run are kept apart from those that wait for their document or for their
  workspace's cap: a dequeue looks at one of each, however many wait, because every
  session's submissions wait for the lock it holds.
- A document's messages carry a serial key: never two at once, in arrival order, on
  whichever worker is free. The old same-worker stickiness bought exactly that.
- Releasing the worker while a request waits was reconsidered in two cheaper forms and
  rejected again: re-running the handler once the host is ready needs every handler,
  the write tools included, to be safe to run twice; managed blocking (a spare thread
  takes the slot of a waiting one) grows threads with waiting requests, not cores.
- Pinned by `engine_mcp_fairness_test` (failed before: twelve sessions whose workspace
  never finishes loading, and a warm workspace's searches beside them),
  `engine_fair_queue_test` (the order, and what a dequeue looks at, by counting) and
  `engine_pool_test` (the cap on one- and two-worker pools).
- The probe's bound is counted, not the p99 factor planned above: a p99 on a shared
  two-core runner is the runner's. Every warm answer arrives while every stuck call still
  waits; and while the warm workspace gives one answer beside them, the same workspace with
  a pool to itself gives at most ten, in the median of 50 (one or two measured).
