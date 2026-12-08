# 0011 — A fixed, vendored, pinned dependency set behind a license allowlist

**Status:** Accepted, amended by [0016](0016-distribution-and-explicit-self-update.md) (three rows)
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

| Dependency                                          | License                | Linked into                                                         |
| --------------------------------------------------- | ---------------------- | ------------------------------------------------------------------- |
| tree-sitter runtime (≥ 0.25)                        | MIT                    | analysis                                                            |
| grammars (`parser.c`, `scanner.c`, `queries/*.scm`) | MIT / Apache-2.0 / CC0 | analysis                                                            |
| xxHash                                              | BSD-2                  | graph-lite (own copy, [0007](0007-graph-lite-format-v2.md)), engine |
| yyjson                                              | MIT                    | engine                                                              |
| ankerl::unordered_dense                             | MIT                    | engine, analysis                                                    |
| Lua 5.4 (PUC)                                       | MIT                    | engine                                                              |
| Asio standalone (not Boost)                         | BSL-1.0                | engine, daemon                                                      |
| mimalloc                                            | MIT                    | daemon and cli binaries only                                        |
| mbedTLS 3.6 LTS (0016)                              | Apache-2.0             | `ulsp_update` only (`self-update`), never `ulsp_engine`             |
| Monocypher (0016)                                   | BSD-2-Clause / CC0-1.0 | `ulsp_update` only                                                  |
| tinf (0016)                                         | Zlib                   | `ulsp_update` only                                                  |
| google-benchmark                                    | Apache-2.0             | bench targets only                                                  |
| GoogleTest (existing)                               | BSD-3                  | tests only                                                          |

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
