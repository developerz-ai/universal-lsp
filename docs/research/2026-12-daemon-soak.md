# The daemon soak: ten real repositories, one daemon, an hour

**As of 2026-12-21**, on `main` at `e6279c6e` plus the reader fix below, release preset
(`RelWithDebInfo`). Issue #363; the tool is `bin/qa daemon-soak`
([qa.md](../engine/qa.md#the-daemon-soak)). The fairness decision these numbers fed is
[ADR 0023](../architecture/decisions/0023-per-workspace-fair-queueing.md).

**The host** is an 8-core, 23 GiB Linux box shared with other agents' builds and
`clang-tidy` runs. Its 1-minute load average was 15–25 for the first 30 minutes and 2–8
after; the report records it beside memory. Latency in the loaded half is the machine as
much as the engine: compare windows, not runs.

## The run

Ten local checkouts, cloned with `git clone --local --no-hardlinks` into a scratch
directory (the originals are only read), named here by language and size only. Two
agents per repository: 20 MCP sessions on one daemon for 62 minutes, 56,371 calls.

| repository        | files  | role                                                               |
| ----------------- | ------ | ------------------------------------------------------------------ |
| typescript-medium | 3,261  | the aggressive neighbour: no think time in alternate 5-min windows |
| typescript-large  | 14,398 | idle cohort                                                        |
| ruby-large        | 14,971 | branch switches; the old session that lingers through the upgrade  |
| ruby-small        | 364    | idle cohort                                                        |
| cpp-medium        | 3,395  | branch switches                                                    |
| python-medium     | 556    | idle cohort                                                        |
| javascript-small  | 245    | branch switches                                                    |
| elixir-medium     | 2,945  | idle cohort                                                        |
| rust-small        | 185    | branch switches                                                    |
| markdown-small    | 127    | idle cohort                                                        |

Events: the upgrade from the installed 0.5.0 to this build at 5 min (one rename at the
install path, as `ulsp update` does), SIGKILL of the daemon at 21.7 and 43.4 min, 19
branch switches, idle offload at 4 min (`ULSP_WORKSPACE_IDLE_MS=240000`), and after the
hour a daemon in its own user namespace with 64 inotify watches on ruby-large.

Every check passed: no stale answer, no lost call, no session that ended without a kill
or the upgrade to explain it, every repository served after each kill, 46 of 74 idle
periods ended offloaded (the others met a kill or the upgrade), every switch settled.

## Latency per workspace

Steady answers of the new binary, until the complete answer: an answer that says to ask
again (`status: partial` with `retry_after`, 220 of them, all while a workspace indexed)
was asked again, and its latency runs to the answer that was complete.

The whole hour, then the calm half (30–60 min, host load 2–6):

| repository        | calls  | p50    | p99    | max    | calm p50 | calm p99 |
| ----------------- | ------ | ------ | ------ | ------ | -------- | -------- |
| typescript-medium | 13,659 | 43 ms  | 3.45 s | 43.2 s | 32 ms    | 1.45 s   |
| typescript-large  | 1,797  | 189 ms | 3.53 s | 407 s  | 157 ms   | 2.13 s   |
| ruby-large        | 5,216  | 121 ms | 5.46 s | 273 s  | 98 ms    | 2.14 s   |
| ruby-small        | 2,601  | 22 ms  | 7.76 s | 25.3 s | 18 ms    | 1.64 s   |
| cpp-medium        | 7,010  | 51 ms  | 6.85 s | 71.9 s | 40 ms    | 1.56 s   |
| python-medium     | 2,587  | 41 ms  | 7.94 s | 25.3 s | 21 ms    | 1.38 s   |
| javascript-small  | 7,705  | 22 ms  | 6.80 s | 30.2 s | 19 ms    | 1.45 s   |
| elixir-medium     | 3,065  | 11 ms  | 7.70 s | 25.2 s | 10 ms    | 1.20 s   |
| rust-small        | 7,641  | 21 ms  | 6.94 s | 30.2 s | 17 ms    | 1.48 s   |
| markdown-small    | 3,107  | 17 ms  | 3.58 s | 24.7 s | 15 ms    | 1.30 s   |

- **p50 follows the workspace; p99 does not.** A 127-file repository's own work is a few
  milliseconds, and its calm p99 (1.30 s) is within a factor of two of the 15,000-file
  ones' (2.1 s). Every workspace's tail is the same tail: the shared interactive pool
  (below).
- The maxima of minutes (407 s, 273 s) are calls asked while their workspace was
  indexed again from source after the upgrade (another version's cache format) and
  answered partial, again and again, until complete.

## Memory

Anonymous and total RSS of the daemons (two during the upgrade), highest reading per
slice:

| until  | RSS MiB | anon MiB | daemons | loaded workspaces | host load |
| ------ | ------- | -------- | ------- | ----------------- | --------- |
| 4 min  | 1,482   | 1,427    | 1       | 9                 | 18.5      |
| 8 min  | 2,571   | 2,468    | 2       | 9                 | 19.6      |
| 12 min | 3,349   | 3,245    | 2       | 9                 | 25.5      |
| 17 min | 1,855   | 1,796    | 1       | 10                | 15.4      |
| 25 min | 1,730   | 1,670    | 1       | 9                 | 14.4      |
| 33 min | 1,596   | 1,417    | 1       | 10                | 7.8       |
| 41 min | 1,702   | 1,523    | 1       | 10                | 3.3       |
| 50 min | 1,232   | 1,028    | 1       | 10                | 2.7       |
| 58 min | 1,641   | 1,462    | 1       | 9                 | 5.1       |
| 62 min | 1,691   | 1,512    | 1       | 9                 | 8.0       |

- Ten workspaces, 40,000 files, hold 1.0–1.9 GiB anonymous; the upgrade's overlap holds
  both daemons' (3.2 GiB at the peak). After 25 minutes the anonymous slope is
  −2.6 MiB/min: idle offload gives back what the cohort held, and nothing grows.
- The idle cohort's offloads are visible as the dips (1,028 MiB at 50 min): five of ten
  workspaces unloaded with their sessions attached.

## Reload after offload, recovery after a kill

| what                                  | n   | p50    | max    |
| ------------------------------------- | --- | ------ | ------ |
| first answer after an idle offload    | 46  | 345 ms | 4.64 s |
| ... typescript-large (14,398 files)   | 6   | 4.25 s | 4.64 s |
| ... the small and medium ones         | 40  | 201 ms | 2.85 s |
| session lost to SIGKILL → next answer | 40  | 5.6 s  | 23.3 s |

A kill ends every session; each agent opens a new one, the first shim spawns a daemon
(listening within a second of the kill), and every workspace loads from its checkpoint at
once: the 5.6 s median is ten workspaces reloading together, the 23 s maximum
typescript-large's own reload. No call was lost beyond the ones in flight, no answer was stale after
it.

## The upgrade with sessions live

0.5.0 to this build. Old sessions answered 607 calls after the new binary was in place;
each agent restarted its session after 20 s, and the first new session made the old
daemon hand off. One old session on ruby-large stayed open, asking every 30 s: the new
daemon held a complete index of that workspace 389 s after the upgrade, with the old
daemon still its writer, and the old daemon exited 29 s after that session closed.

**The bug this found** (fixed here, `engine_daemon_unreadable_writer_test`): the new
daemon is a reader of every workspace the old one keeps, and it refuses the old cache
format. It waited for the writer's checkpoints anyway: with one old session open on a
2,737-file repository it held 47 files, for as long as the session lived, and every
later old-format checkpoint made it reopen and discard again. A reader whose cache was
refused now indexes on its own, ignores checkpoints it cannot read, and writes from its
own index when the old writer leaves ([daemon.md](../engine/daemon.md#many-processes-one-cache-the-writer-election)).

## Branch switches

19 switches between each repository's newest other branch (or 20 commits back) and home,
in the five repositories that never idle; a session of the driver's own called `settle`
until nothing was pending. 0.3–1.7 s for the small ones, 1.1–14 s for the medium ones,
8.7–18 s for ruby-large (212 files differ), and 137 s once, while ruby-large was still
being indexed again after the upgrade.

## Watch limit exhausted

ruby-large under a daemon whose user namespace allows 64 inotify watches (the machine's
limit untouched). Status said `watch: native, degraded` and named the directory where the
limit was reached. An edit at the root, which has a watch, was answered 1.3 s after it
was written; one in a deep directory without a watch, after 17.1 s: the 30 s rescan
stands in for the watch, as [filesystem-changes.md](../engine/filesystem-changes.md)
says.

## Fairness: one workspace's waits are every workspace's tail

The first repository's agents asked without thinking in alternate 5-minute windows
(about 8 calls/s). The other nine, in the calm half:

| neighbour  | windows (calm half) | others' p50 | others' p99 |
| ---------- | ------------------- | ----------- | ----------- |
| aggressive | 30, 40, 50, 60 min  | 30–40 ms    | 1.67–2.07 s |
| ordinary   | 35, 45, 55 min      | 12–21 ms    | 1.28–1.82 s |

An aggressive neighbour on a warm workspace doubles the others' median and leaves their
tail where it was. The tail comes from somewhere else, and an isolated probe shows where
(`ULSP_MAX_THREADS=8`, the same loaded host, 45 s each):

| a small warm workspace's `search`, beside           | n   | p50    | p90    | max    |
| --------------------------------------------------- | --- | ------ | ------ | ------ |
| nothing                                             | 166 | 1.3 ms | 16 ms  | 211 ms |
| 12 clients flooding another small, warm workspace   | 281 | 8.6 ms | 113 ms | 1.85 s |
| 12 clients of a 15,000-file workspace being indexed | 18  | 116 ms | 7.57 s | 18.8 s |

MCP requests go round-robin onto the interactive pool's lanes, each a FIFO, and a request
waiting for its workspace (demand indexing, a reload, `settle`) holds its worker up to its
8 s answer deadline. Twelve such waits fill eight lanes, and a 1 ms question about another
repository queues behind them. That is the per-workspace fairness problem; a busy agent on
a warm workspace is not.

**After ADR 0023 (2026-12-22).** The same probe, scripted, old and new release builds
back to back on the same host (load average 20–30 from other agents' builds, so compare
the rows, not with the table above): a 245-file warm workspace's `search`, 45 s,
beside nothing and beside 12 no-think-time clients of a 14,398-file workspace indexed
from a cold cache, `ULSP_MAX_THREADS=8`, an isolated runtime directory per run.

| build                | beside                    | n   | p50    | p90    | p99    | max    |
| -------------------- | ------------------------- | --- | ------ | ------ | ------ | ------ |
| round-robin lanes    | nothing                   | 141 | 9.2 ms | 111 ms | 3.22 s | 8.08 s |
| round-robin lanes    | 12 clients of the indexed | 7   | 6.3 ms | 91.0 s | 91.0 s | 91.0 s |
| per-workspace queues | nothing                   | 173 | 3.9 ms | 50 ms  | 768 ms | 5.71 s |
| per-workspace queues | 12 clients of the indexed | 191 | 5.3 ms | 85 ms  | 320 ms | 492 ms |

Before, the probe got 7 answers in 45 s and one of them waited 91 s; after, the warm
workspace's latency beside the indexing one is what it is alone.

## The settle bench on the flush path

`settle_p50_ms` (one comment-only save of `crates/searcher/src/searcher/mod.rs` →
settled, in-process, 40 saves a run), `engine_settle_bench` from the perf preset, three
builds alternating on one ripgrep copy, 15 rounds each:

| build                             | settle p50 (median of runs) | p50 range    | settle p99 (median) | live anon |
| --------------------------------- | --------------------------- | ------------ | ------------------- | --------- |
| before #328 (`f270185d`)          | 14.3 ms                     | 8.9–18.9 ms  | 147 ms              | 6.0 MB    |
| #328, the flush path (`ae1890ab`) | 14.9 ms                     | 9.0–20.8 ms  | 126 ms              | 6.0 MB    |
| `main` (`e6279c6e`)               | 18.3 ms                     | 11.8–27.1 ms | 124 ms              | 6.8 MB    |

- **#328's flush path costs a save nothing measurable:** +0.5 ms on the median, inside the
  spread of either side.
- **`main` is 3.4 ms slower than #328**, from the 19 commits after it; this bench does not
  split them.
- The pinned baseline no longer predates #328: `bench/baselines/ripgrep.json` was re-pinned
  to 6.25 ms from perf.yml on PR 353 (2026-12-19, after #328). Locally this host reads
  about 2.5× the runner (12.3 ms here for the runner's 4.09 then, per the re-pin note), so
  18.3 ms is about 7 ms on the runner: inside the 50 % tolerance. No re-pin.

## The first run

An earlier hour on the same ten repositories, before the harness asked partial answers
again: it counted 104 `status: partial` answers (each with `retry_after: 1s`) as stale,
and its upgrade check gave up on the lingering workspace at 10 minutes, 1,327 files short
under a host load of 15–25 that starves the daemon's background threads (nice +10). The
reader fix was in that build too. Every other check passed; its numbers agree with the
ones above within the host's noise.

## Re-running it

```bash
TMPDIR=<short dir> ULSP_BIN=build/release/ulsp heavy bin/qa daemon-soak <repo...> \
  --minutes 62 --agents 2 --upgrade-from <an older ulsp> --watch-limit 64
```

The watch-limit scenario needs passwordless sudo, `unshare` and `setpriv` (it is a gap
without them). A run writes `tmp/qa/<date>/daemon-soak.{json,md}` and the daemon's log.
