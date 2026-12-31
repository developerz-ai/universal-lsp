# Concurrency

## Thread roles

| Thread / pool    | Owns                     | Must never                                                    |
| ---------------- | ------------------------ | ------------------------------------------------------------- |
| I/O thread       | transport decode/encode  | parse, analyse, read a workspace's disk, or wait for a worker |
| Interactive pool | open/focused documents   | be blocked by background work                                 |
| Background pool  | whole-workspace indexing | outrank an interactive request                                |

In the daemon one I/O thread serves every session, so what holds it holds them all.

An open document's messages run **one at a time, in arrival order**, on whichever
interactive worker is free, so its syntax tree needs no cross-thread lock — the
pool's ordering is the synchronisation. The interactive pool queues per workspace:
workspaces take turns for a free worker and one holds at most half of them
([ADR 0023](../architecture/decisions/0023-per-workspace-fair-queueing.md),
`core::InteractivePool`).

A session gives the pool a message only once it may start
(`rpc::detail::MessageOrder`): a request that reads other documents than its own after
every text sync that came before it ([lsp.md](lsp.md#what-a-request-waits-for)), and
nothing before the work it depends on, the opening of the session's folders. Until then it
waits in the session, not on a worker, and only ever for messages older than itself.

In the daemon each workspace has two pools of its own while it is loaded:

| Pool                      | OS priority                 | Runs                                                                                              |
| ------------------------- | --------------------------- | ------------------------------------------------------------------------------------------------- |
| `IndexOptions::bulk_pool` | background (`nice` +10)     | extraction of more than 256 files at once, the last part of a checkpoint                          |
| `IndexOptions::pool`      | normal, as the request's is | what a request waits for: the walk, reads, extraction of a save's files, every commit, going live |

A pool starts a thread for a task that no idle worker is left for, up to its size. The host ends
them once it was quiet for ten seconds (`HostOptions::rest_after`): from then on it asks at every
tick, and when no task ran since the one before, all but the one that worked last end, and the host
collects what their heaps held, which nobody else would (`BackgroundPool::rest`). The pool of a
command, which ends with it, is never asked.

Not sooner: between two saves of an agent there is many a quiet tick. A thread that ends leaves the
pages in which other threads still have blocks to nobody, and what is freed there later stays
resident until some thread happens to take the segment over. With threads that ended after 200 ms a
server in the [soak](qa.md#the-soaks-memory-gate) grew by 3 to 8 MiB a minute; with threads that
never end it was flat, and mimalloc's `abandoned_reclaim_on_free` changed nothing (3.8, 5.1).

They do not end with the burst they were started for, as a thread keeps what its first task built:

| State of a thread                                                   | Its first task pays                | Stays                |
| ------------------------------------------------------------------- | ---------------------------------- | -------------------- |
| the thread, a parser, a cursor                                      | 110,000 instructions               | 7 KB                 |
| the arena of a job                                                  | in the line above; 1 MiB asked for | 1 MiB, what was used |
| a Lua state (plugins with callbacks alone; no official one has any) | 420,000 instructions a plugin      | 19 KB, 8 KB a plugin |

A save is three to five tasks, each waited for before the next, and starts no thread: a worker is
idle before the handle of its task is complete. Only what a commit gives back
(`core::Confined::run`) is there a moment earlier than its worker, so a task pushed in that moment
may start one, which stays until the pools rest. `engine_thread_limit_test` and `engine_save_growth_test`
pin this; what it saves is in [daemon.md](daemon.md#resource-footprint).

The first keeps one repository that indexes on every core from starving another's
queries: `engine_pool_test` pins the priority, and
`engine_daemon_registry_test.RegistryTest.AWorkspaceThatIsHeldHoldsNoOtherUp` that no answer waits
for another workspace's thread or worker.
The second exists because the first is no place to wait on: beside a build on every core a
thread at `nice` +10 gets about a tenth of one, so a one-file commit that needed 60 ms of
CPU took seconds. A request must never wait for a thread below its own priority.

**One question may use several cores** where it reads thousands of files: the search for a name in the
text (`relations`, `rename`, `map` with `mode: unreferenced`, `affected`). It has threads of its own
(`core::Helpers`, `NameScan::threads`), joined before the answer is out: a workspace may be unloaded
while a request still answers from its snapshot, and its pools with it. The files are judged in any
order and put together in the order of the index, so the answer is the one that one thread gives
(`engine_name_threads_test`). Each thread looks at the request's deadline and at its cancellation for
itself, between two files and between two names.

**Work on the whole index does not stand between a save and its answer.** What reads or
writes all of it — going live, a checkpoint with its compaction, a PageRank recomputed for
many small changes — runs before anything asks for it or after the answer is out, and
gives way to a commit
([ADR 0032](../architecture/decisions/0032-whole-index-work-behind-answers.md)).

## Shared state

Favour reader-friendly structures over broad locks: sharded maps, snapshots,
copy-on-write. The requirement this satisfies is concrete — background reindexing
must not stall an interactive query, and a single mutex over the symbol index
guarantees it will.

## Cancellation is a requirement, not a feature

An in-flight background job for a file must be **cancellable and superseded
immediately** when that file becomes interactively relevant. Without it the
priority split is decorative: the interactive request still waits for a background
job that is already wrong.

## Sizing

Tune pools around CPU-bound cost — parsing, scope resolution, type solving. There
are no subprocesses to wait on, so the usual "oversubscribe for I/O wait" instinct
produces contention rather than throughput.

## Budgets that degrade, not hang

Type solving has pathological cases: naive Hindley-Milner-style inference can hit
exponential behaviour on tuple/record-heavy code or deeply nested polymorphic
let-bindings. A per-file or per-expression step/time budget that degrades to
"unknown type" is mandatory — an interactive worker thread that hangs is worse
than an answer that admits it does not know.

Same shape for the occurs check: unifying a type variable with a type containing
itself must be detected and rejected. Omitting it does not produce a wrong answer,
it produces infinite recursion — the symptom is "the editor stopped responding".
