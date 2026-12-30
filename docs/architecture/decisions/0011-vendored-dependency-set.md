# 0011 — A fixed, vendored, pinned dependency set behind a license allowlist

**Status:** Accepted, amended by [0016](0016-distribution-and-explicit-self-update.md) (three rows),
below (fetched at configure time, not committed), and below (SQLite, export only)
**Date:** 2026-12-07

## Context

- As of 2026-12-07 the only dependency is GoogleTest, test-only, system or pinned
  fetch (`cmake/Dependencies.cmake`).
- Doctrine: static binary, no runtime fetch, no network, no external process
  ([0003](0003-no-external-language-servers.md), spec §13 self-containment).
- The engine needs parsing, hashing, JSON-RPC, hash maps, an embedded scripting
  runtime for plugins, an event loop, an allocator for musl static builds, and
  microbenchmarks. `CLAUDE.md` bans Boost except possibly Asio.
- Generated grammar `parser.c` files are tens of thousands of lines; vendored code
  must not trip `max-file-loc` or `-Werror`.

## Decision

| Dependency                                          | License                  | Linked into                                                         |
| --------------------------------------------------- | ------------------------ | ------------------------------------------------------------------- |
| tree-sitter runtime (≥ 0.25)                        | MIT                      | analysis                                                            |
| grammars (`parser.c`, `scanner.c`, `queries/*.scm`) | MIT / Apache-2.0 / CC0   | analysis                                                            |
| xxHash                                              | BSD-2                    | graph-lite (own copy, [0007](0007-graph-lite-format-v2.md)), engine |
| yyjson                                              | MIT                      | engine                                                              |
| ankerl::unordered_dense                             | MIT                      | engine, analysis                                                    |
| Lua 5.4 (PUC)                                       | MIT                      | engine                                                              |
| Asio standalone (not Boost)                         | BSL-1.0                  | engine, daemon                                                      |
| mimalloc                                            | MIT                      | daemon and cli binaries only                                        |
| mbedTLS 3.6 LTS (0016)                              | Apache-2.0               | `ulsp_update` only (`ulsp update`), never `ulsp_engine`             |
| Monocypher (0016)                                   | BSD-2-Clause / CC0-1.0   | `ulsp_update` only                                                  |
| tinf (0016)                                         | Zlib                     | `ulsp_update` only                                                  |
| SQLite amalgamation (amendment below)               | blessing (public domain) | `ulsp export --sqlite` only (`engine/src/export/`)                  |
| Zstandard                                           | BSD-3-Clause             | `ulsp_index` cold cache sections                                    |
| google-benchmark                                    | Apache-2.0               | bench targets only                                                  |
| GoogleTest (existing)                               | BSD-3                    | tests only                                                          |

- **One manifest**, `third_party/manifest.json`: name, upstream URL, commit,
  SPDX id, path, kept files. Single source of truth.
- **Pinned by commit**, fetched by a dev-time script only; never in the gate, never
  at build time. Generated `parser.c` is committed. GoogleTest alone keeps its
  system-or-pinned-fetch path: test-only, never linked into a shipped binary.
- **Guard** `scripts/lint/vendored-licenses.ts`: every `third_party/` dir has a
  manifest row, a pin, a LICENSE, and an SPDX id in
  `{MIT, BSD-2-Clause, BSD-3-Clause, Apache-2.0, BSL-1.0, CC0-1.0, Zlib}`.
- Third-party targets build with warnings off via `SYSTEM` includes and per-target
  `-w`. This is the vendored-C pattern, not a suppression in our code.
- `third_party/**` is path-excluded from `max-file-loc`, pinned in the guard and
  tested.

## Consequences

- `bin/setup` on a clean, offline box builds everything from the checkout.
- Adding a dependency is a manifest row plus a guard pass — and an ADR amendment
  if it is not in this table.
- Binary size grows with grammars; a release-lane guard caps it (start 100 MB,
  ratchet down only). Amended from 60 MB when the breadth languages (#77) landed:
  the grammar parse tables alone are ~68 MB. They are read-only `.rodata`, so the
  kernel demand-pages only the tables of languages a session actually parses;
  resident memory does not grow with the grammar count, only the download does.
- graph-lite keeps exactly one vendored file set (xxHash) inside its own tree, so
  the standalone build and the boundary guard still hold.

## Alternatives rejected

- **Boost** — repo doctrine; build weight. Asio is taken standalone.
- **abseil** — build weight for maps we get from one header.
- **simdjson** — read-only; JSON-RPC must write.
- **nlohmann/json** — allocation-heavy DOM on every message.
- **LuaJIT** — instruction-count hook unreliable under traces; the plugin budget
  depends on it.
- **libgit2** — deferred to its own ADR when git-history features are picked up.
- **efsw** (file watching) — three thin native adapters are cheaper than the
  dependency.
- **wasmtime / WASM grammars** — runtime weight for no gain over compiled C.
- **FetchContent at configure time for everything** — network at build time; a
  floating upstream makes a red build ambiguous.

## Amended 2026-12-07 — fetched at configure time, not committed

Committing the sources (~1,580 files, ~425 MB, mostly generated `parser.c`) made every
clone pay for every grammar and every bump a megabyte diff nobody reviews. The set,
the licenses and the allowlist above are unchanged; **where the bytes live** is not.

- **Fetched at CMake configure time**, never committed. `cmake/ThirdParty.cmake`
  makes one `CPMAddPackage` call per `third_party/manifest.json` row
  ([CPM.cmake](https://github.com/cpm-cmake/CPM.cmake), MIT, itself pinned by
  version + sha256 in `cmake/GetCPM.cmake`). `DOWNLOAD_ONLY`: upstream build
  systems never run; `cmake/deps/*.cmake` and `cmake/Grammars.cmake` define the
  targets from each row's extracted archive.
- **Pinned by sha256.** Each row carries an `archive` URL (GitHub
  `archive/<commit>.tar.gz`, or the upstream release tarball) and the archive's
  `sha256`; tagged rows keep `tag` + `commit` and the archive must be that commit.
  A re-uploaded or moved archive fails the configure, naming the row.
- **Cached, shared.** Archives land in `CPM_SOURCE_CACHE` (default
  `$XDG_CACHE_HOME/CPM` or `~/.cache/CPM`), at `<name>/<sha256>`: every build tree,
  worktree and CI run on a box shares one download; a re-pin is a new directory.
  CI restores it by exact key on the manifest and saves it from `main` only — no
  prefix fallback, so a re-pin never carries the superseded sources forward.
- **Offline mode.** `-DULSP_DEPS_OFFLINE=ON` (or
  `FETCHCONTENT_FULLY_DISCONNECTED=ON`) configures from the cache only and fails
  naming the missing row. `bin/dev deps` prefetches; `bin/dev deps
  --offline-check` proves a cache is enough. `-DCPM_<name>_SOURCE=<dir>` points one
  row at a local checkout.
- **Runtime is still zero-network.** Fetching is a build step, like the compiler.
  The shipped binary is static and self-contained; nothing here changes
  [0003](0003-no-external-language-servers.md) or spec §13.
- **Guard** `scripts/lint/vendored-licenses.ts` now checks manifest rows only —
  allowlisted SPDX, `sha256`, full `commit` matching the `archive`, a relative
  `license` path inside the archive, resolvable query paths — and fails on any
  file committed under `third_party/` other than the manifest. That the archive
  really contains the license file is checked at configure time.
- **Notices ship from the archive that was compiled.** The configure writes each
  row's license text to `<build>/licenses/<name>.txt` (a `{extract, from, to}`
  row has its comment block cut out); `scripts/release/package.ts --licenses`
  copies them into the release tarball and refuses one with a row missing.
- GoogleTest goes through the same fetch helper (`cmake/Dependencies.cmake`, system
  package first) so it shares the cache and the offline mode; it stays out of the
  manifest because the manifest lists what ships. `bin/dev deps` hides the system
  package, so a prefetched cache always holds the pinned one.
- **graph-lite stays offline-buildable.** Its own xxHash (one header + LICENSE
  under `graph-lite/third_party/`, [0007](0007-graph-lite-format-v2.md)) stays
  committed: `cmake -S graph-lite` must build with no network and no knowledge of
  this repo.

Consequence replaced: `bin/setup` on a clean box needs network on the first
configure, or a populated `CPM_SOURCE_CACHE`. The rejected alternative "FetchContent
at configure time for everything" is now taken in a narrower form: what it
rejected — a floating upstream — is excluded by the sha256 pin.

## Amendment 2026-12-08 — SQLite, for `ulsp export --sqlite` only

Plan 101 slice 21 F12: "also sqlite?" is answered with an export, never a store. The
SQLite amalgamation (3.50.4, `third_party/manifest.json` row `sqlite`) is compiled
with `SQLITE_THREADSAFE=0`, `SQLITE_OMIT_LOAD_EXTENSION` and `SQLITE_OMIT_DEPRECATED`.

- **License.** Public domain, SPDX `blessing`; added to the allowlist
  (`scripts/vendor/manifest.ts`). The blessing ships in the release notices like any
  other row (`{extract, from, to}` out of `sqlite3.c`).
- **Boundary.** Only `engine/src/export/` may include `sqlite3.h` or call `sqlite3_*`
  (`scripts/lint/sqlite-boundary.ts`): nothing reads an export back, and no query path
  touches SQLite (spec §2 — recursive CTEs measured 100x slower than native traversal).
- **Cost.** About 1.5 MB of the static binary, under the release size guard.

## Note 2026-12-30 — what the size came to

The source of 1.6.0 is 97.5 MB as it was published, and 94.1 MB with a profile for the compiler
([0037](0037-the-compilers-profile-is-in-the-tree.md)): what never runs is compiled for size. The cap is as it
was. It goes down to 98 MB with the first release that has the profile, if that is under it.
