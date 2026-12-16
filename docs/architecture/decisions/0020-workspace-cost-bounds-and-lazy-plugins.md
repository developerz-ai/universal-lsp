# 0020 — Workspace cost bounds, lazy plugins, and load-test-gated fairness

**Status:** Accepted
**Date:** 2026-12-16

## Context

An agent session opens many workspaces and keeps few of them in focus. Four costs
compete: the memory of loaded indexes, the threads spent on cold indexes, the
latency of reacting to out-of-editor writes, and the Lua/rule state held for
languages a workspace may never use. PR #288 shipped the first version of the
bounds: memory-budget eviction with `choose_evictions`, an idle grace, a demand
scheduler with interactive priority, `Debouncer::flush` for request-time settle,
`ulsp.lock` install/store, structural rules and rename-aware `changes_since`.
The sections below were left open while those seams were being finished; the
decisions recorded here are the ones the delivered code implements:

- `WorkspaceRegistry::tick` (`engine/src/session/workspace_registry.cpp:128`)
  orders waiting-request hosts before background hosts and limits cold indexes
  with `max_cold_indexes`. Idle eviction counts from `last_interaction()`, which
  client requests touch, not from `last_used()` or attachment: an attached but
  inactive session must not keep a loaded workspace alive forever.
- Out-of-editor writes are the default: an agent edits on disk and issues no
  `didChange`. With the old 150 ms quiet / 1000 ms max_wait defaults, a query
  immediately after a multi-file write could answer from a stale snapshot.
  `DebounceConfig` (`engine/include/engine/watch/debounce.hpp:28`) declares
  2500/10000 ms and `flush()` exists for the request path.
- Rules compile on first use, not at startup: `LanguageRegistry::builtin()`
  builds metadata-only specs, and each language records its extractor version.
  The official plugin table is parsed and shared process-wide
  (`analysis/src/grammars/official_languages.cpp`); each worker thread pins those
  plugins into its own Lua state on first use
  (`engine/include/engine/plugin/registry.hpp:4`). `plugins_for`
  (`engine/src/session/host_state.cpp:92`) builds a per-workspace selector and
  registry over official plus `ulsp.lock` plugins, keyed by workspace root and
  store. A plugin's language id is a selector id, not a grammar id.
- No nonproduction workload had measured these costs together at ten-repo,
  one-hour scale. `scripts/qa/soak.ts` exercised one repo with an edit storm;
  `scripts/qa/soak-load.ts` now provides the ten-repo load workload.

## Decision

1. **Idleness is independent of attachment.** Two clocks decide eviction in
   `WorkspaceRegistry::tick`, now and at acceptance: no session for the 5 minute
   grace (`RegistryOptions::grace`), or no client request for the 1 hour idle
   limit (`RegistryOptions::idle`), counted from `WorkspaceHost::last_interaction()`.
   An attached session is evicted after 1 h of no requests; attachment affects
   cancellability and priority, not the right to hold a full index indefinitely.
   A request (`prepare`, `settle`) touches the interaction clock; a watcher wake
   (`wake`) touches attachment state and does not count as a request. Eviction
   does not break a session, it drops loaded state until the next request. Both
   durations are configurable (`ULSP_WORKSPACE_GRACE_MS`,
   `ULSP_WORKSPACE_IDLE_MS`).
2. **Cold indexes are bounded, prioritized at the daemon seam.** The registry
   admits at most `max_cold_indexes` concurrent cold loads, default 2, and 0
   means uncapped for non-daemon paths. `WorkspaceRegistry::tick` collects hosts
   with a waiting request first, then background-only hosts, and applies the
   same cap to both; a host cannot see other workspaces' demand. Per-workspace
   demand selection (`engine/include/engine/session/demand.hpp`) stays a
   separate concern.
3. **Writes settle at 2.5 s quiet / 10 s max_wait, and a request can force it.**
   `DebounceConfig` defaults are 2500/10000 ms; a non-positive window or a
   `max_wait` below `quiet` is a `ConfigError` at construction. An interactive
   request calls `Debouncer::flush()` so the answer is computed over the pending
   batch instead of waiting out the timer. The timer remains for background
   work; the two are not alternative paths.
4. **Detection and tier metadata load without rules; rules load on first use.**
   `LanguageRegistry::builtin()` builds metadata-only `LanguageSpec`s, so
   detection, tier and extractor version are answerable without compiling rules;
   each `Language` compiles its rules and queries on first use and records the
   extractor version actually used. The official plugin table is parsed once and
   shared process-wide; each worker thread pins it into its own Lua state, so
   there is one state per thread, not one per registry. `plugins_for` loads
   workspace-local plugins from the store through `load_locked_plugins` and
   builds a selector and `LanguageRegistry` per workspace (keyed by root and
   store), so one workspace's `ulsp.lock` cannot claim another's language id.
   A plugin language id is a selector id, distinct from a compiled grammar id;
   the mapping is explicit and checked at load time. A plugin never spawns a
   process, opens a connection or reads the clock, and an unhandled construct
   degrades to unknown, never to a confident wrong type.
5. **The load test decides fairness.** `bin/qa soak <minutes> --load` runs ten
   real repos and ten simulated agents for at least an hour (acceptance defaults:
   `LOAD = { minutes: 60, repos: 10, agents: 10 }` in `scripts/qa/soak-load.ts`),
   samples per-workspace p50/p99 latency and VmRSS/RssAnon over time, and
   exercises three disruptions: kill mid-session, live upgrade and watch-limit
   exhaustion. Repo count, agent count, duration and the debounce windows are
   configurable for a short smoke; only a full run can pass the `acceptance
   scale` check. Results carry the harness commit SHA and binary checksum.
   No daemon-wide fairness queue is added by this ADR: priority is limited to
   waiting-request before background. Per-workspace fairness is added only if
   that workload demonstrates starvation; the measured starvation is the
   precondition and the same workload is the verification. A short run is a
   smoke of the same path and never proves acceptance scale.

## Consequences

- An idle attached session may see its workspace go cold and answer after a
  reload. That is the intended trade: a session is a lease on a path, not a
  permanent reservation of an index.
- A bounded cold-admission queue makes a large batch of workspace opens take
  longer to become warm; a waiting request is admitted ahead of them, so the
  cost falls on background work.
- A 2.5 s quiet period delays background re-representation of a save by seconds,
  bounded by 10 s under a burst that never goes quiet. Interactive flush removes
  that delay where a person or agent is waiting.
- A plugin's language id and a grammar id are different namespaces. A plugin
  that names an unknown or community grammar is rejected at load with a
  `ConfigError` naming the plugin and the fix, not silently mapped by string
  equality.
- The load test is nonproduction QA, not a merge gate. A short run cannot prove
  the acceptance scale check; only the full ten-repo, ten-agent, hour-long run
  can.

## Alternatives rejected

- **Evict only detached workspaces.** Simple, but an agent that leaves ten
  sessions open then switches workspaces pins ten indexes indefinitely. The
  memory budget then has nothing to reclaim and the bound is not a bound.
- **Cap cold indexes inside each host.** A host has no view of the other
  workspaces competing for threads; per-host caps multiply rather than bound.
- **Restore 150 ms / 1000 ms debounce and rely on `settle` calls.** Agents edit
  on disk and query immediately; they do not know to settle. Five raw events per
  save would reindex three to five times and answer from stale state in between.
- **Shorten the debounce and index every raw event.** The quiet period exists to
  coalesce exactly those bursts; removing it trades a bounded latency for
  repeated work on every keystroke-sized write.
- **Load all official rules at startup for simplicity.** Detection and tier are
  answerable without rules; building every language's Lua state on every daemon
  start pays for languages a workspace never sees and grows with the plugin set.
- **One global plugin registry for all workspaces.** An installed plugin in one
  project would claim its language id in every other project that shares the
  daemon, with no lockfile to explain the collision.
- **Map plugin language ids onto grammar ids by name.** They are different
  namespaces: one is a selector in a workspace's plugin set, the other a
  compiled-in grammar. String equality would let a plugin silently shadow a
  grammar it does not implement.
- **Add a fairness queue now.** No measurement in this repo shows starvation.
  Priority plus a bounded queue is the whole mechanism the load test is meant
  to evaluate; adding a second scheduler first would make the result
  uninterpretable and violate the one-path rule.
