# Changelog

Notable changes to **graph-lite**, which is versioned and released on its own
(`graph-lite-vX.Y.Z` tags).

Each release section below is written by the release PR from the conventional
commit subjects that touched `graph-lite/` since the previous release; do not
edit one by hand.
Versioning: [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.2.7](https://github.com/developerz-ai/universal-lsp/compare/graph-lite-v0.2.6...graph-lite-v0.2.7) (2026-12-28)


### Bug Fixes

* **graph-lite:** a project that vendors the library with `add_subdirectory` links; what to compile it with is named in `GRAPH_LITE_PRIVATE_LIBRARIES` ([75fddd6](https://github.com/developerz-ai/universal-lsp/commit/75fddd6f2d2dead0146f19f21b4305125d8fc139))
* **graph-lite:** the release archive holds all that its build needs: up to 0.2.6 CMake refused it ([75fddd6](https://github.com/developerz-ai/universal-lsp/commit/75fddd6f2d2dead0146f19f21b4305125d8fc139))

## [0.2.6](https://github.com/developerz-ai/universal-lsp/compare/graph-lite-v0.2.5...graph-lite-v0.2.6) (2026-12-28)


### Bug Fixes

* **graph-lite:** graph_lite_load returns GRAPH_LITE_ERR_IO, where it ended the process with SIGBUS, when the file is cut short or the disk refuses a page before its checksums are verified, on Linux 5.14 and later ([123f1d3](https://github.com/developerz-ai/universal-lsp/commit/123f1d35fc86c340dcda04e12ba15d85a94b6633))


### Performance

* **graph-lite:** 8 bytes less for each node and each edge of a compacted graph whose ids have no gaps ([123f1d3](https://github.com/developerz-ai/universal-lsp/commit/123f1d35fc86c340dcda04e12ba15d85a94b6633))
* **graph-lite:** graph_lite_load does not sort properties that are in order, 7% fewer instructions for 50k nodes with 3 properties each ([123f1d3](https://github.com/developerz-ai/universal-lsp/commit/123f1d35fc86c340dcda04e12ba15d85a94b6633))


### Documentation

* **graph-lite:** a call that returns GRAPH_LITE_ERR_OUT_OF_MEMORY leaves the nodes, edges, tags and properties of the graph as they were, graph_lite_remove_node included, and may be made again ([123f1d3](https://github.com/developerz-ai/universal-lsp/commit/123f1d35fc86c340dcda04e12ba15d85a94b6633))

## [0.2.5](https://github.com/developerz-ai/universal-lsp/compare/graph-lite-v0.2.4...graph-lite-v0.2.5) (2026-12-28)


### Bug Fixes

* **graph-lite:** a file that cannot be read is an I/O error, not a corrupt file ([d068c8e](https://github.com/developerz-ai/universal-lsp/commit/d068c8e703e419374f75ddee11ee6ac214154470))
* **graph-lite:** a new file is saved on NFS and FUSE filesystems too ([d068c8e](https://github.com/developerz-ai/universal-lsp/commit/d068c8e703e419374f75ddee11ee6ac214154470))


### Performance

* **graph-lite:** path searches stop at the first meeting, and a batch keeps room for late ids only when it has any ([d068c8e](https://github.com/developerz-ai/universal-lsp/commit/d068c8e703e419374f75ddee11ee6ac214154470))
* **graph-lite:** saving, loading and snapshots share string values instead of copying them ([d068c8e](https://github.com/developerz-ai/universal-lsp/commit/d068c8e703e419374f75ddee11ee6ac214154470))

## [0.2.4](https://github.com/developerz-ai/universal-lsp/compare/graph-lite-v0.2.3...graph-lite-v0.2.4) (2026-12-20)


### Bug Fixes

* **graph-lite:** the bulk-load order is built at its size, which g++-13 at -O3 misread as a write through null when resized ([4abd16f](https://github.com/developerz-ai/universal-lsp/commit/4abd16f3d5dc9b51f3793cf7d147739c6040d9db))

## [0.2.3](https://github.com/developerz-ai/universal-lsp/compare/graph-lite-v0.2.2...graph-lite-v0.2.3) (2026-12-17)


### Bug Fixes

* **macos:** read errors, unreadable snapshots and strict umasks behave as on Linux ([#332](https://github.com/developerz-ai/universal-lsp/issues/332)) ([f270185](https://github.com/developerz-ai/universal-lsp/commit/f270185ddf81f00951cd838328243156cd9dbc9a))

## [0.2.2](https://github.com/developerz-ai/universal-lsp/compare/graph-lite-v0.2.1...graph-lite-v0.2.2) (2026-12-15)


### Bug Fixes

* **gate:** size gate workers by memory and probe linker relr support ([#225](https://github.com/developerz-ai/universal-lsp/issues/225)) ([3027309](https://github.com/developerz-ai/universal-lsp/commit/3027309a2a1b5db2682127a14af958732652ca92))


### Performance

* faster graph-lite walks and ranks, tested language bindings, CI in ~3 min ([#286](https://github.com/developerz-ai/universal-lsp/issues/286)) ([56fa470](https://github.com/developerz-ai/universal-lsp/commit/56fa470ba477202f010847415fb7f2d763d45b44))
* **graph-lite:** faster walks, batches and PageRank; one owner per OS resource ([#241](https://github.com/developerz-ai/universal-lsp/issues/241)) ([f893749](https://github.com/developerz-ai/universal-lsp/commit/f893749f62d44c9594b5442c7cff69d7131e6e6d))

## [0.2.1](https://github.com/developerz-ai/universal-lsp/compare/graph-lite-v0.2.0...graph-lite-v0.2.1) (2026-12-09)


### Bug Fixes

* build the release on macOS and Windows, and rehearse it nightly ([#124](https://github.com/developerz-ai/universal-lsp/issues/124)) ([4b4d5a0](https://github.com/developerz-ai/universal-lsp/commit/4b4d5a017899ed38ef896946dcdf9ee95d1a6734))
* restore Nightly QA — prototyped grammar scanners, clang asan, baseline-graded smoke ([#139](https://github.com/developerz-ai/universal-lsp/issues/139)) ([0ff058f](https://github.com/developerz-ai/universal-lsp/commit/0ff058f7d3ff05a1f9d4364b5916db89f5f60dbd))


### Performance

* **graph-lite:** finish M1 v2 — lazy tag filters, leaner algorithm copies, single-pass load hashing ([#144](https://github.com/developerz-ai/universal-lsp/issues/144)) ([de76fcb](https://github.com/developerz-ai/universal-lsp/commit/de76fcb3ba9c1ffd8b4a6aebca86d3e0648e06ce))

## [0.2.0](https://github.com/developerz-ai/universal-lsp/compare/graph-lite-v0.2.0...graph-lite-v0.2.0) (2026-12-08)


### Features

* add external ABI reference bindings ([#26](https://github.com/developerz-ai/universal-lsp/issues/26)) ([be56c9a](https://github.com/developerz-ai/universal-lsp/commit/be56c9a4d9751fbdf0e1879a504482bb439390a8))
* add graph-lite BFS and DFS traversal ([#27](https://github.com/developerz-ai/universal-lsp/issues/27)) ([13d87b2](https://github.com/developerz-ai/universal-lsp/commit/13d87b2cef9896bc5676bb1bae96a4ffb2b26bce))
* graph-lite CSR base + delta overlay storage ([#58](https://github.com/developerz-ai/universal-lsp/issues/58)) ([ae278a3](https://github.com/developerz-ai/universal-lsp/commit/ae278a3414ca5a715d09dada65727050f44121c7))
* graph-lite format v2 + snapshots, batches, algorithms (supersedes [#61](https://github.com/developerz-ai/universal-lsp/issues/61), [#62](https://github.com/developerz-ai/universal-lsp/issues/62)) ([#64](https://github.com/developerz-ai/universal-lsp/issues/64)) ([b7f58a4](https://github.com/developerz-ai/universal-lsp/commit/b7f58a423038e198f439a141668570c61a4ed7e5))
* **graph-lite:** add cursor handles and END status to the C ABI ([#24](https://github.com/developerz-ai/universal-lsp/issues/24)) ([f2144fe](https://github.com/developerz-ai/universal-lsp/commit/f2144feb8cb88f85c6535d893913b6840b5584bf))
* **graph-lite:** add direction-aware path queries ([#28](https://github.com/developerz-ai/universal-lsp/issues/28)) ([373a8f7](https://github.com/developerz-ai/universal-lsp/commit/373a8f77e7ec140714a9d3b259e4dae171898f76))
* **graph-lite:** add startup version compatibility check ([#31](https://github.com/developerz-ai/universal-lsp/issues/31)) ([7042353](https://github.com/developerz-ai/universal-lsp/commit/7042353aee966624a8bd500699d06e0243011abc))
* **graph-lite:** contiguous forward+reverse adjacency storage ([#22](https://github.com/developerz-ai/universal-lsp/issues/22)) ([5526546](https://github.com/developerz-ai/universal-lsp/commit/5526546473c8723a9f622253922a4f66fc5e576b))
* **graph-lite:** make the public surface a C ABI ([#9](https://github.com/developerz-ai/universal-lsp/issues/9)) ([4988e6a](https://github.com/developerz-ai/universal-lsp/commit/4988e6a7da32a30032a0c3eabfbbb4fc74f66ecd))
* **graph-lite:** stable-id node and edge model with separated properties ([#23](https://github.com/developerz-ai/universal-lsp/issues/23)) ([0fa6006](https://github.com/developerz-ai/universal-lsp/commit/0fa6006a74e0bf01333717b6c2a563e8e3bfc9cc))
* pin graph-lite persistence v1 format with verified atomic loads and saves ([#46](https://github.com/developerz-ai/universal-lsp/issues/46)) ([4474f07](https://github.com/developerz-ai/universal-lsp/commit/4474f07e490e59e25bb5392e0bd6062f903f619e))
* release-please automation, release notes, version sync, README polish ([#90](https://github.com/developerz-ai/universal-lsp/issues/90)) ([7cc272e](https://github.com/developerz-ai/universal-lsp/commit/7cc272ee7f897d176c50a3bfb460f144824f5806))
* static release builds, signed releases, GHCR multi-arch images ([#68](https://github.com/developerz-ai/universal-lsp/issues/68)) ([7220698](https://github.com/developerz-ai/universal-lsp/commit/72206983014123d708e4ccc66ef4b421852111a2))


### Bug Fixes

* **build:** declare preset schema v5 so CMake 3.24 can read both preset files ([#36](https://github.com/developerz-ai/universal-lsp/issues/36)) ([8bedb9d](https://github.com/developerz-ai/universal-lsp/commit/8bedb9d0916c11c7c8783f22d9e145935c2424b0))
* close two holes CI found on the first run ([e4d3da9](https://github.com/developerz-ai/universal-lsp/commit/e4d3da99d90b12430a50d0fb4c2a005892dfd8b4))
* graph-lite standalone isolation and failure evidence ([#43](https://github.com/developerz-ai/universal-lsp/issues/43)) ([a892d16](https://github.com/developerz-ai/universal-lsp/commit/a892d168db785b232610e88ed61f653bab9b7a8b))
* pinpoint stored file checksum corruption ([#51](https://github.com/developerz-ai/universal-lsp/issues/51)) ([93ba14d](https://github.com/developerz-ai/universal-lsp/commit/93ba14dedb5881aa9c031657534ee646ee7f16f0))
* restrict graph-lite shared-library exports ([#29](https://github.com/developerz-ai/universal-lsp/issues/29)) ([04b7847](https://github.com/developerz-ai/universal-lsp/commit/04b7847600112ac68f152649d94877e4f5333899))
* Support atomic graph-lite saves on Windows ([#52](https://github.com/developerz-ai/universal-lsp/issues/52)) ([b223a29](https://github.com/developerz-ai/universal-lsp/commit/b223a293e45fca374c584dcfc646ee7a917d44c3))


### Performance

* meet the memory and cache targets on developerz.ai; gate them ([#111](https://github.com/developerz-ai/universal-lsp/issues/111)) ([53fc255](https://github.com/developerz-ai/universal-lsp/commit/53fc255371a17674d1d2dcbdd6d39c9ceb5b12e4))

## 0.1.x and earlier: before the first release

Hand-written while there was no release automation. No 0.1.0 or 0.0.1 was ever
tagged or published; 0.2.0 is the first release and contains all of it.

- Persistence v1 (#46, #51, #52): `graph_lite_save` / `graph_lite_load` /
  `graph_lite_format_version`; a pinned, checksummed format
  ([persistence.md](../docs/graph-lite/persistence.md)) with atomic replacement on
  POSIX and Windows; a single corrupted byte is reported at its exact offset.
- Shared-library exports restricted to the public C entry points, guarded by
  `scripts/lint/graph-lite-exports.ts` (#29).
- Direction-aware filtered any-path and unweighted shortest-path queries (#28).
- BFS and DFS traversal (#27).
- Cursor handles and the `END` status code in the C ABI (#24).
- Stable-id node and edge model with typed properties stored apart from adjacency
  (#23), on contiguous forward + reverse adjacency storage (#22).
- `0.1.0` — synchronized build, public-header, and runtime version reporting,
  plus startup detection of header/binary version incompatibility (#31).
- `0.0.1` — public surface established as a **C ABI** (`graph-lite.h`): C linkage,
  opaque handles, integer status codes. `graph-lite.hpp` is header-only C++
  ergonomics over it and exports nothing of its own. A C translation unit in the
  suite is compiled as C and linked, so the header cannot stop being C-compatible
  silently. Version and status-code entry points only; the node/edge model,
  storage, traversal and persistence land in build phase 1.
  ([ADR 0004](../docs/architecture/decisions/0004-graph-lite-c-abi.md))
