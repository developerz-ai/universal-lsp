# 0032 — Work on the whole index runs behind answers, never in front of one

**Status:** Accepted, amended by [0034](0034-a-change-starts-from-what-was-saved.md): going live no
longer reads the whole index back
**Date:** 2026-12-22

## Context

- The docs promised a save in the index within about 0.3 s. On repositories of 24k files and
  450k symbols it took 10 to 80 s. `settle` ran out of its 8 s, answered from the text before
  the edit, and said `pending 0 files` beside it.
- A commit was cheap already: 42 ms of CPU for a body edit. What stood in front of it was not:
  the first save after a load restored the resolver and the graph (9 s of CPU), a due
  checkpoint encoded every resolution and rebuilt the search (6.8 s), the first search after a
  save rebuilt the search index (2.3 s), and one new file resolved every file again that
  imports from any `src` directory.
- All of it ran on threads at `nice` +10. Beside a build on every core those get about a
  tenth of one, and a request that waits for them has that priority too.
- The bench did not show it: `engine_settle_bench` prepares the index first and never
  checkpoints, which the host never did and always did.

## Decision

1. **Work whose cost is the size of the index runs before anything asks for it, or after the
   answer is out.** Never between a save and its answer.
2. **The cache writer's host goes live as soon as the workspace is loaded**
   (`prepare_live`), and the memory budget counts it.
3. **A checkpoint is a job.** It reads the committer in slices with commits between them; a
   commit calls it off while it still reads. After that it works on immutable data.
4. **What a request waits for runs at the request's priority**, on a pool of its own. Only bulk
   work has background priority.
5. **An index over rows is shared between versions**: the next version indexes the rows
   appended since. The search does what the name and handle indexes did already.
6. **A new or removed file resolves again only what an import now resolves otherwise.** Sharing
   a directory name with the import is what asks the question, not the answer.
7. **An answer cut short says what it lacks and what it waited for**, and never passes for
   reconciled when the disk was not read for it.
8. **The guard counts work, not time**: `engine_save_growth_test` runs the same edits in two
   workspaces, one ten times the other, and compares files resolved, files written, rows
   indexed and bytes allocated.

## Consequences

- A loaded workspace holds the graph and the resolver although nobody edits it: 1.15 KB a
  symbol, 560 MB for 450k of them where the answers alone take 41 MB. Idle offload and the
  budget are what bounds it.
- Measured on 24,682 files against 0.7.0 ([performance.md](../../engine/performance.md)), CPU
  per save, two turns: a file added 566 and 666 → 113 and 103 ms, a checkpoint due 4.5 and
  4.1 s → 65 and 36 ms, the search after a save 2.1 and 1.9 → 0.2 and 0.1 s. A body edit is no
  cheaper that we can show: 69 and 90 → 173 and 80 ms. **A renamed export is dearer: 646 and
  634 → 916 and 1,013 ms.** It resolves the same files; performance.md says what grew.
- A save within seconds of a load still waits for going live, 7 s of CPU at that size, and so
  does the first question when files changed since the last process. The answer says so.
- Under edits that never pause for a few seconds no checkpoint is written. The next process
  then integrates what is newer than the last one; eviction and shutdown write one always.
- PageRank may be off by the edges of many small commits until the next checkpoint. One commit
  that changes more than 1% of the edges still recomputes it at once.
- A pinned number for a phase is worth what the phase order is: `engine_save_bench` drives the
  host a client talks to, not its parts.

## Alternatives rejected

- **A longer deadline for `settle`.** The caller waits as long; the work stays wrong.
- **Committing before the workspace is live.** Half of going live fills the resolver, its name
  tables above all, which every commit asks: the save would wait for that half all the same.
- **Loading when an MCP client lists its tools**, as an editor's folders load at `initialize`.
  Agent harnesses list tools in every session, and most sessions never ask: 600 MB and 7 s of
  CPU each, against ADR 0015's promise that nothing loads until someone asks.
- **Going live at the first change on disk.** Less memory for workspaces nobody edits, and the
  first save pays all of it, which is the defect.
- **A checkpoint per edit, made cheap.** Two thirds of its cost is encoding every resolution as
  one section. Making that incremental is a format of its own and saves nothing a request sees.
- **Copying the resolutions for a consistent view.** 100 MB more at the peak, to spare a retry.
- **One pool with two priorities.** A thread's OS priority is per thread: a request would still
  wait for whichever thread took its job.
