# 07 — Runtime core: memory, RAII, concurrency, parallelism, text

> Part of [overview.md](overview.md). Depends on: 01, 06. Blocks: 08–16.
> Owner agent: `engine-dev`. Area: `engine/include/engine/core/`, `engine/src/core/`, `tests/engine/core/`, `CMakePresets.json`, `cmake/`, `docs/standards/code-style.md`.

The substrate every engine subsystem stands on. Built once, here, so no later
slice invents its own pool, arena, or cancellation scheme. "One seam per invariant."

## Files (each ≤ 500 lines, one job each)

| File                        | Job                                                                                                                                                                                                                                                                                                                                                                                                                                                                |
| --------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `core/error.hpp`            | Error hierarchy: `ulsp::Error` base (code + seam + fix text) → `ConfigError`, `ProtocolError`, `IoError`, `PluginError`, `BudgetExceeded`, `Cancelled`. No bare `std::runtime_error` (code-style). Expected-failure paths return `Result<T>` — an in-house ~60-line type shaped like `std::expected` (project is C++20; swap to `<expected>` only if the standard is bumped, by ADR). Exceptions for bugs/invariants (fail fast); `Result` for I/O, parse, budget. |
| `core/arena.hpp`            | `JobArena`: thread-local 1 MiB block feeding `std::pmr::monotonic_buffer_resource`, upstream = `std::pmr::new_delete_resource()` (mimalloc underneath in binaries). RAII `ArenaScope` resets on destruction. Debug builds poison freed blocks (ASan manual poisoning API) so a view outliving the job faults.                                                                                                                                                      |
| `core/intern.hpp/.cpp`      | `Interner`: 64 shards (mutex + `ankerl::unordered_dense` map + arena chunk), returns `StringId` (strong u32). Lock-free read of already-interned ids via shard snapshot. Compacted at checkpoint when garbage > 30%.                                                                                                                                                                                                                                               |
| `core/strong_id.hpp`        | `StrongId<Tag, Rep>` template — `FileId`, `SymbolIdx`, `StringId`, `ByteOffset`, `Utf16Offset`, `LineNo`. Mixing them is a compile error (code-style asks for strong typedefs for offsets).                                                                                                                                                                                                                                                                        |
| `core/small_vector.hpp`     | **Not built** unless a profile shows > 5% in small allocs outside arenas (design rule; listed so nobody adds one speculatively).                                                                                                                                                                                                                                                                                                                                   |
| `core/thread_pool.hpp/.cpp` | `WorkerPool`: fixed `std::jthread` set, mutex+condvar FIFO (spec §6.3 mandates FIFO). `submit()` returns `TaskHandle`. Background pool pops **chunks of 16, largest-first** (LPT). Interactive pool: sticky routing `hash(doc) % n`. Sizing: `min(hw_concurrency, cgroup cpu quota, ULSP_MAX_THREADS)` — low-resource boxes respected.                                                                                                                             |
| `core/cancel.hpp`           | `std::stop_source`/`stop_token` per job + **generation counter** per file; committer drops stale-gen results so correctness never depends on prompt cancellation.                                                                                                                                                                                                                                                                                                  |
| `core/strand.hpp`           | `Strand`: serial executor over a pool (one per workspace = the committer). Replaces locks around shared indexes.                                                                                                                                                                                                                                                                                                                                                   |
| `core/snapshot.hpp`         | `Published<T>`: `std::atomic<std::shared_ptr<const T>>` publish/acquire; acquire once per request.                                                                                                                                                                                                                                                                                                                                                                 |
| `core/mapped_file.hpp/.cpp` | RAII read: `read()` into thread-local buffer < 64 KiB, `mmap` above (ripgrep heuristic). Views valid only within `ArenaScope`.                                                                                                                                                                                                                                                                                                                                     |
| `core/hash.hpp`             | xxh3-64/128 wrappers; `ContentHash` strong type.                                                                                                                                                                                                                                                                                                                                                                                                                   |
| `core/clock.hpp`            | Injected `Clock` interface (tests use a fake; no `sleep` in tests — `docs/standards/testing.md`).                                                                                                                                                                                                                                                                                                                                                                  |
| `core/log.hpp/.cpp`         | Structured JSON-lines log to stderr / rotating file in cache dir (size-capped, never unbounded — dz pain: unrotated `daemon.log`). Levels; per-request id.                                                                                                                                                                                                                                                                                                         |
| `core/metrics.hpp`          | Lock-free counters/histograms (per-thread, merged on read) for `status`/observability (spec §13).                                                                                                                                                                                                                                                                                                                                                                  |
| `text/line_index.hpp/.cpp`  | Lazy per-file line table (`\n`, `\r\n`, `\r`); position never inside an EOL (spec §11).                                                                                                                                                                                                                                                                                                                                                                            |
| `text/position.hpp/.cpp`    | UTF-8 ⇄ UTF-16 ⇄ UTF-32 conversion; SIMD-friendly ASCII fast path; negotiation helper for `positionEncoding`.                                                                                                                                                                                                                                                                                                                                                      |

## Ownership / RAII rules (add to `docs/standards/code-style.md`)

- Every resource has one owner type: `unique_ptr` with custom deleter for C handles
  (`TSParser`, `TSTree`, `TSQuery`, `lua_State`, `graph_lite_graph`, fds, mappings).
  Wrappers in `core/handles.hpp`; move-only; no raw `*_delete` calls elsewhere
  (review rule + clang-tidy `cppcoreguidelines-owning-memory`; no new lint script —
  dev-exp budget, see 25).
- `std::shared_ptr` only for published immutable snapshots; everywhere else unique
  ownership or borrowing via `std::span`/`std::string_view`.
- Views never outlive their arena/job; anything that does is interned.
- No naked `new`/`delete` (clang-tidy `cppcoreguidelines-owning-memory` already on).
- Destructors `noexcept`; threads are `std::jthread` (join on destruction — no
  detached threads, ever; review rule).

## Concurrency model (spec §6.4, made concrete)

```
I/O thread (Asio)  ──decode──▶ request router ──▶ interactive pool (sticky per doc)
                                           └──▶ background pool (FIFO, LPT chunks)
workers produce FileFacts / results ──▶ per-workspace Strand (committer)
committer: apply graph-lite batch, update SoA indexes, publish Snapshot
readers: acquire Snapshot once per request, never lock
```

Hot-path rules: no lock held across I/O or parse; no allocation in the traversal
loop; per-thread scratch (`thread_local` visited sets, parsers, Lua states).
Contention budget: committer busy < 50% during full index (metric), else revisit
multi-writer (ADR 0008 note).

## Build / sanitizer additions

- `CMakePresets.json`: add `tsan` (ThreadSanitizer, own build dir; TSan and ASan
  cannot share), `dev-lite` (Debug, 4 grammars, `-O1`, unity build for third_party,
  for low-RAM boxes), `fuzz` (clang, `-fsanitize=fuzzer,address`), `bench`
  (Release + `-fno-omit-frame-pointer`).
- ccache auto-detected in `cmake/` (`CMAKE_<LANG>_COMPILER_LAUNCHER`) — local and CI.
- `-fno-plt`, LTO (`INTERPROCEDURAL_OPTIMIZATION`) and `-march=x86-64-v2` baseline in
  `release`; PGO left for 23 once the corpus bench exists.
- Gate: `tsan` lane runs only `*concurrency*`-labelled suites (CTest label
  `concurrency`) to keep cost bounded; full tsan weekly (24).

## Tests (`tests/engine/core/`, prefix `engine_`)

| Suite                    | Proves                                                                                                                                                                           |
| ------------------------ | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `engine_position_test`   | The required table in `docs/engine/position-encoding.md` (astral, ZWJ, CRLF, lone `\r`, round trip, mid-surrogate rejection). Property test: random UTF-8 ⇒ round trip identity. |
| `engine_line_index_test` | All EOL mixes; position inside CRLF clamps.                                                                                                                                      |
| `engine_arena_test`      | Scope reset frees; poisoned view faults under ASan (death test).                                                                                                                 |
| `engine_intern_test`     | Concurrent intern from 16 threads ⇒ unique ids; TSan clean.                                                                                                                      |
| `engine_pool_test`       | FIFO order; LPT chunking; sticky routing; `jthread` shutdown joins; cancellation observed. Fake clock.                                                                           |
| `engine_snapshot_test`   | Readers see consistent version under concurrent publish (label `concurrency`).                                                                                                   |
| `engine_handles_test`    | Every wrapper frees exactly once (counting fakes).                                                                                                                               |

## Done when

- `dev`, `asan`, `tsan` green for `engine_`.
- `docs/standards/code-style.md` has the ownership/concurrency section; executors of
  later slices use only these primitives (reviewable by grep for `std::thread(`,
  `std::mutex` outside `core/`).
