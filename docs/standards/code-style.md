# C++ conventions

What the linters do not encode. Formatting is `.clang-format`'s job and never a
decision you make; this is the rest.

## Structure

- **Files ≤ 500 lines.** One file, one job. Guard: `scripts/lint/max-file-loc.ts`.
  Cross-file promotion helpers belong in their own file beside the family
  that declares them, not in `lookup.cpp`. A `Workspace` helper used by
  `Lookup` is no exception: put it in its own source (`include_closure.cpp`,
  `reexports.cpp`), not in the caller's file. When a test file grows past the
  limit, split it by what it tests: move a whole cohesive `describe` block and
  the imports only that block needs into a sibling `*.test.ts` beside the
  original. Move the block, do not duplicate it, and leave the original suite's
  assertions intact. The same split applies to a long QA entry point or a
  C++ test translation unit: move one cohesive set of checks to a sibling file
  (`soak-load-checks.ts`, `registry_idle_test.cpp`), register that file in the
  build beside the original, and delete the moved cases from the caller. Only
  the source file's line count is checked (blank and comment lines included, and
  the empty one after a final newline: 499 lines of text pass, 500 do not), so
  moving code into the project headers it includes also takes it off the
  counter. Delete a helper moved out of the caller all the same. Test files are no exception:
  `scripts/qa/scip-gate.test.ts` holds the `gate` suite split out of the SCIP
  score test to keep both under the ceiling. Raising the limit or trimming
  assertions to pass the guard is not a split. A file already over the limit
  gets no exemption: split its own cases or helpers out until every source file
  the guard sees is under 500.
- **One class or one cohesive free-function group per header.** If a header needs
  a table of contents, it is two headers.
- Headers under `<subsystem>/include/<subsystem>/`; private implementation under
  `<subsystem>/src/`. graph-lite is the exception by design: one public header at
  `graph-lite/include/graph-lite.h`.

## Types and errors

- **Custom error types, never a bare `throw std::runtime_error("...")`.** A caught
  type is self-documenting; a string is a grep.
- An error message names **the value, the seam, and the fix**. `"invalid offset"`
  costs the next debugger an hour; `"utf16 offset 14 lands inside a surrogate pair
  at line 3 (convert at the transport boundary, engine/text/offsets.h)"` does not.
- Make illegal states unrepresentable before validating them. A strong typedef for
  a byte offset versus a code-unit offset prevents the whole position-encoding bug
  class at compile time — which is cheaper than every test that would catch it.
- Exhaustive `switch` over enums, no `default:` that silently swallows a new case.

## Resources

- **RAII for everything with a lifecycle** — sessions, workspace state, worker
  pools, Lua interpreter states, graph handles. Construction acquires, destruction
  releases. This is also what makes test fixtures cheap.
- No naked `new`/`delete`. No owning raw pointers. `std::unique_ptr` by default,
  `shared_ptr` only when ownership is genuinely shared.
- Arena / `std::pmr` allocation is for measured hot paths, with a comment saying
  what was measured. Not a default, and not a vibe.

## Ownership and concurrency

The runtime primitives live in `engine/include/engine/core/`. Later code uses
them; it does not grow its own pool, arena, lock scheme or cancellation flag.

**Ownership**

- Every resource has exactly one owner type. C handles (`TSParser`, `TSTree`,
  `lua_State`, `graph_lite_graph`, …) are owned by `core::Handle<T, free_fn>` —
  a move-only `unique_ptr` whose deleter is the library's free function. Add
  the alias beside the library's include in `core/handles.hpp`; no raw
  `*_delete` / `*_close` call anywhere else. File descriptors: `core::UniqueFd`.
  Mappings: `core::MappedFile`.
- `std::shared_ptr` only for published immutable snapshots (`core::Published<T>`).
  Everywhere else: unique ownership, or borrowing via `std::span` /
  `std::string_view`.
- A view never outlives its arena or job. Memory from a `core::ArenaScope` dies
  with the scope — under ASan, a read after that faults at the read, but only
  until the thread's next scope opens and unpoisons the reused block; from then
  on a stale view silently reads the next job's bytes. Anything that must
  outlive the job is copied or interned.
- Destructors are `noexcept`. Threads are `std::jthread`, joined on destruction;
  never `detach()`.

**Concurrency** ([`docs/engine/concurrency.md`](../engine/concurrency.md))

- Work goes to `core::InteractivePool` (sticky per document, FIFO) or
  `core::BackgroundPool` (FIFO in windows of 16, largest first). No
  `std::thread(` outside `engine/src/core/`.
- Shared indexes are mutated only on the workspace's `core::Strand` (the
  committer); readers acquire a `core::Published<T>` snapshot once per request
  and never lock. A new `std::mutex` outside `core/` needs a reason in the PR.
- No lock held across I/O or a parse. No allocation inside a traversal loop;
  per-thread scratch (`thread_local` visited sets, parsers, Lua states) instead.
- Per-file work carries a `core::JobTicket`: it checks its `stop_token`, and
  the committer drops any result whose generation is no longer current —
  correctness never depends on how fast a job noticed it was cancelled.
- Time comes from an injected `core::Clock`. Tests drive a `core::FakeClock`
  and synchronise on promises or latches, never on `sleep`.
- A suite exercising threads gets `LABELS concurrency` in `ulsp_add_test`; that
  label is what the ThreadSanitizer lane runs.

## Warnings

`-Werror` is on, with `-Wconversion` and `-Wsign-conversion` among others — those
two exist because every index in this project is integer maths on untrusted input.
**Never add a suppression to get green.** Fix the code, or the guard was right.

### Third-party code is the one exception, and it is fenced

Third-party code is someone else's code at a pin: `third_party/manifest.json` lists
each archive URL + sha256, `cmake/ThirdParty.cmake` fetches it at configure time
into the shared CPM cache (never committed, never fetched at runtime — ADR 0011,
amended), `scripts/lint/vendored-licenses.ts` checks the rows. Its warnings are off
by two mechanisms that cannot reach our code:

- its headers are `SYSTEM` include directories, so they stay quiet inside our TUs;
- a per-target `-w` (`ulsp_third_party_target`) on targets that compile only
  third-party sources — the `vendor_*` libraries and the `ts_grammar_<id>` grammars.

Never call `ulsp_third_party_target` on a target that compiles a file we wrote. The
formatter, biome, clang-tidy and `max-file-loc` skip `third_party/` — fetched code
lands there when `CPM_SOURCE_CACHE` points in-tree (pinned by
`scripts/vendor/exclusions.test.ts`). Generated grammar `parser.c` is compiled
`-O2` and uninstrumented even under the `asan` preset; hand-written `scanner.c`
gets the sanitizers. Bumping a pin: edit the row's `archive` (and `tag`/`commit`),
set `sha256` from `curl -fsSL <archive> | sha256sum`, re-configure. google-benchmark
is not in the manifest: it is bench-only and will be fetched like GoogleTest
(`ulsp_fetch` in `cmake/Dependencies.cmake`), so it can never reach a shipped binary.

## Comments

- Comment the **why**, never the what. The code says what.
- A comment asserting a guarantee the code no longer provides is worse than no
  comment — when you change the mechanism, change the sentence.
- A comment saying "be careful here" is a bug report against the tooling. Make the
  machine careful instead: a type, an assertion at the seam, a test, a guard.
