# Changelog

Notable changes to the **engine** (`ulsp`). graph-lite is versioned and released
independently; its changes are in [graph-lite/CHANGELOG.md](graph-lite/CHANGELOG.md),
because an embedder tracking the library should not have to read engine entries
to find them.

Each release section below is written by the release PR from the conventional
commit subjects merged since the previous release; do not edit one by hand
([releasing.md](docs/engine/releasing.md)).
Versioning: [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.2.1](https://github.com/developerz-ai/universal-lsp/compare/v0.2.0...v0.2.1) (2026-12-08)


### Bug Fixes

* skip UBSan function-type check on grammar scanners only ([#128](https://github.com/developerz-ai/universal-lsp/issues/128)) ([5e7cd49](https://github.com/developerz-ai/universal-lsp/commit/5e7cd49a688e31b3ec8f8f7c120f3bb89f6391bb))

## [0.2.0](https://github.com/developerz-ai/universal-lsp/compare/v0.1.0...v0.2.0) (2026-12-08)


### Features

* cache hygiene — last-use stamp, root identity, sweep, `ulsp cache ls|prune` ([#120](https://github.com/developerz-ai/universal-lsp/issues/120)) ([449c346](https://github.com/developerz-ai/universal-lsp/commit/449c346ca4a590f8e6fcc82f1dfe52304d88c93c))


### Bug Fixes

* build the release on macOS and Windows, and rehearse it nightly ([#124](https://github.com/developerz-ai/universal-lsp/issues/124)) ([4b4d5a0](https://github.com/developerz-ai/universal-lsp/commit/4b4d5a017899ed38ef896946dcdf9ee95d1a6734))

## [0.1.0](https://github.com/developerz-ai/universal-lsp/compare/v0.0.1...v0.1.0) (2026-12-08)


### Features

* 35+ more languages at Tier 1 + tags (C#, PHP, Kotlin, Swift, Elixir, GDScript, SQL, Terraform, Vue, Svelte, …) ([#77](https://github.com/developerz-ai/universal-lsp/issues/77)) ([eb4f7dd](https://github.com/developerz-ai/universal-lsp/commit/eb4f7dd522724e5031c6f8a63a87598355ece7ac))
* add external ABI reference bindings ([#26](https://github.com/developerz-ai/universal-lsp/issues/26)) ([be56c9a](https://github.com/developerz-ai/universal-lsp/commit/be56c9a4d9751fbdf0e1879a504482bb439390a8))
* agent power features — dedup handles, diff impact, repo map, structural search, safe edits, agent packs, evals ([#92](https://github.com/developerz-ai/universal-lsp/issues/92)) ([def9da4](https://github.com/developerz-ai/universal-lsp/commit/def9da436934753115cdf2f92d44b98eb78d627b))
* dev QA harness — corpus smoke, MCP sessions, codegraph differential, soak, sandbox, evals ([#72](https://github.com/developerz-ai/universal-lsp/issues/72)) ([2f17741](https://github.com/developerz-ai/universal-lsp/commit/2f17741bcbb37c0f2581392cdbd18c70a01c68f1))
* distribution channels (install.sh, npm/npx, Homebrew, scoop, winget, deb/rpm) + verified self-update ([#76](https://github.com/developerz-ai/universal-lsp/issues/76)) ([1776cf0](https://github.com/developerz-ai/universal-lsp/commit/1776cf00bd3ee6fd89987469651d5dbdca5dd521))
* engine runtime core — errors, arenas, pools, cancellation, snapshots, UTF-8/16/32 positions ([#59](https://github.com/developerz-ai/universal-lsp/issues/59)) ([81e878e](https://github.com/developerz-ai/universal-lsp/commit/81e878e692831bb7b1de93f96c90113960c0b78e))
* full LSP surface — navigation, references, rename, hierarchies, semantic tokens, hover, completion ([#80](https://github.com/developerz-ai/universal-lsp/issues/80)) ([9a21aba](https://github.com/developerz-ai/universal-lsp/commit/9a21aba16bbbd0397c55dc8087ec1f1291ed3569))
* graph-lite format v2 + snapshots, batches, algorithms (supersedes [#61](https://github.com/developerz-ai/universal-lsp/issues/61), [#62](https://github.com/developerz-ai/universal-lsp/issues/62)) ([#64](https://github.com/developerz-ai/universal-lsp/issues/64)) ([b7f58a4](https://github.com/developerz-ai/universal-lsp/commit/b7f58a423038e198f439a141668570c61a4ed7e5))
* **graph-lite:** add startup version compatibility check ([#31](https://github.com/developerz-ai/universal-lsp/issues/31)) ([7042353](https://github.com/developerz-ai/universal-lsp/commit/7042353aee966624a8bd500699d06e0243011abc))
* **graph-lite:** contiguous forward+reverse adjacency storage ([#22](https://github.com/developerz-ai/universal-lsp/issues/22)) ([5526546](https://github.com/developerz-ai/universal-lsp/commit/5526546473c8723a9f622253922a4f66fc5e576b))
* **graph-lite:** make the public surface a C ABI ([#9](https://github.com/developerz-ai/universal-lsp/issues/9)) ([4988e6a](https://github.com/developerz-ai/universal-lsp/commit/4988e6a7da32a30032a0c3eabfbbb4fc74f66ecd))
* JSON-RPC transport, MCP + LSP servers, ulsp binary (slice 13/15 base) ([#67](https://github.com/developerz-ai/universal-lsp/issues/67)) ([057c346](https://github.com/developerz-ai/universal-lsp/commit/057c34604352df671faad1ed7dc9b213ce0641db))
* MCP tools — explore (dz-compatible), impact on diffs, repo map, structural search, safe symbol edits ([#71](https://github.com/developerz-ai/universal-lsp/issues/71)) ([d4b73b2](https://github.com/developerz-ai/universal-lsp/commit/d4b73b2d68cada22e4c236cc175f7f25f5b48d3e))
* near-zero idle daemon — lazy pools, idle exit, systemd/launchd socket activation, sandboxed service ([#79](https://github.com/developerz-ai/universal-lsp/issues/79)) ([5686610](https://github.com/developerz-ai/universal-lsp/commit/568661070d1a60a0e1ce9560c66ba21c0edbb5ce))
* official plugins for 10 languages; plugin tables drive extraction ([#69](https://github.com/developerz-ai/universal-lsp/issues/69)) ([b93e36f](https://github.com/developerz-ai/universal-lsp/commit/b93e36fe6f44f447c0e3ef7ae8a8320ed05ed434))
* parsing, FileFacts, cross-file resolution, symbol search (slices 09–11) ([#66](https://github.com/developerz-ai/universal-lsp/issues/66)) ([651c924](https://github.com/developerz-ai/universal-lsp/commit/651c924051a1276577f7d0ffaa9e1aebd0a7c271))
* pin graph-lite persistence v1 format with verified atomic loads and saves ([#46](https://github.com/developerz-ai/universal-lsp/issues/46)) ([4474f07](https://github.com/developerz-ai/universal-lsp/commit/4474f07e490e59e25bb5392e0bd6062f903f619e))
* release-please automation, release notes, version sync, README polish ([#90](https://github.com/developerz-ai/universal-lsp/issues/90)) ([7cc272e](https://github.com/developerz-ai/universal-lsp/commit/7cc272ee7f897d176c50a3bfb460f144824f5806))
* shared daemon, many teams × many repos, lazy on-demand workspaces, cross-process single-writer cache ([#73](https://github.com/developerz-ai/universal-lsp/issues/73)) ([8df8c9c](https://github.com/developerz-ai/universal-lsp/commit/8df8c9cd0c982ed94092be04462ece1e18e25750))
* static release builds, signed releases, GHCR multi-arch images ([#68](https://github.com/developerz-ai/universal-lsp/issues/68)) ([7220698](https://github.com/developerz-ai/universal-lsp/commit/72206983014123d708e4ccc66ef4b421852111a2))
* Tier 3 type engine — HM unification with occurs check, budgets, provenance; Lua + TypeScript ([#83](https://github.com/developerz-ai/universal-lsp/issues/83)) ([574fd6b](https://github.com/developerz-ai/universal-lsp/commit/574fd6bb46364b6ff0ea65f48803d90a64c13e79))
* vendor tree-sitter + 14 grammars, Lua 5.4, yyjson, Asio, xxHash, unordered_dense, mimalloc ([#60](https://github.com/developerz-ai/universal-lsp/issues/60)) ([d44b49b](https://github.com/developerz-ai/universal-lsp/commit/d44b49b9a5d987b1cad5ccdb3d448b06b44f7633))
* workspace indexer, persistent cache, ulsp CLI verbs (slices 12, 14) ([#70](https://github.com/developerz-ai/universal-lsp/issues/70)) ([e0c5483](https://github.com/developerz-ai/universal-lsp/commit/e0c5483978d1344f558004fbd7ed0968295d19f9))
* workspace walk/watch/settle + Lua 5.4 plugin system (slices 08, 17) ([#65](https://github.com/developerz-ai/universal-lsp/issues/65)) ([58ed0af](https://github.com/developerz-ai/universal-lsp/commit/58ed0afd3acdfc6815300122490881395fa693f9))


### Bug Fixes

* batch fleet work into at most five PRs per day ([#42](https://github.com/developerz-ai/universal-lsp/issues/42)) ([0bc9612](https://github.com/developerz-ai/universal-lsp/commit/0bc96129e9ab4b3cb69c292d2d1009e3179d9f5f))
* build all grammars with -fno-strict-aliasing; re-pin grammars with fixed array.h ([#103](https://github.com/developerz-ai/universal-lsp/issues/103)) ([e23868a](https://github.com/developerz-ai/universal-lsp/commit/e23868aca9e0bd3fbcd0f861cba0bd1edc1fe97f))
* **build:** declare preset schema v5 so CMake 3.24 can read both preset files ([#36](https://github.com/developerz-ai/universal-lsp/issues/36)) ([8bedb9d](https://github.com/developerz-ai/universal-lsp/commit/8bedb9d0916c11c7c8783f22d9e145935c2424b0))
* C++ nested namespaces, monorepo package imports, leaner explore, fast hook — beat codegraph on evals ([#110](https://github.com/developerz-ai/universal-lsp/issues/110)) ([41b3102](https://github.com/developerz-ai/universal-lsp/commit/41b310275152be5355adf735116442f9b5a1066c))
* close two holes CI found on the first run ([e4d3da9](https://github.com/developerz-ai/universal-lsp/commit/e4d3da99d90b12430a50d0fb4c2a005892dfd8b4))
* ctest runs one worker per core, never every test at once ([#85](https://github.com/developerz-ai/universal-lsp/issues/85)) ([b93778f](https://github.com/developerz-ai/universal-lsp/commit/b93778f82d2c79f4f024be0e171106fbb07efb31))
* keep release-please changelogs out of Biome ([#115](https://github.com/developerz-ai/universal-lsp/issues/115)) ([dec510d](https://github.com/developerz-ai/universal-lsp/commit/dec510d1e09d174270ed8c982bc24768b05e4512))
* **public-tree:** no internal MCP service in the tree, and a guard ([#33](https://github.com/developerz-ai/universal-lsp/issues/33)) ([5c0983f](https://github.com/developerz-ai/universal-lsp/commit/5c0983f7f464a2ac487ac5d0015a0b4d5d72633c))
* QA round 1 — per-file failure isolation, vendored excludes, callers precision, strict tool args, GCC release build ([#75](https://github.com/developerz-ai/universal-lsp/issues/75)) ([d5a8d6b](https://github.com/developerz-ai/universal-lsp/commit/d5a8d6b9fbe714507bbc5659a0b1e0b6ad4e46ca))
* release-build segfault in Haskell parsing + optimized-build grammar smoke ([#102](https://github.com/developerz-ai/universal-lsp/issues/102)) ([2d4cfa4](https://github.com/developerz-ai/universal-lsp/commit/2d4cfa431db43890f9f6742be96d6dd5a03bb888))
* restrict graph-lite shared-library exports ([#29](https://github.com/developerz-ai/universal-lsp/issues/29)) ([04b7847](https://github.com/developerz-ai/universal-lsp/commit/04b7847600112ac68f152649d94877e4f5333899))
* **setup:** a failed apt-get update no longer fails setup before the install ([#25](https://github.com/developerz-ai/universal-lsp/issues/25)) ([73d0ab5](https://github.com/developerz-ai/universal-lsp/commit/73d0ab5585fa8efe1e46adc4c39c63363d3c52ce))
* **setup:** install the missing required apt packages on a passwordless-sudo box ([#16](https://github.com/developerz-ai/universal-lsp/issues/16)) ([2b581a2](https://github.com/developerz-ai/universal-lsp/commit/2b581a2c3cf731cb94745c1e15950db6c65c6b27))
* the public-tree guard narrows the tree with git grep ([#100](https://github.com/developerz-ai/universal-lsp/issues/100)) ([88c7515](https://github.com/developerz-ai/universal-lsp/commit/88c7515f95182e786c0c448abf21e6fdcc5e0d45))
* the release image copies the signing key its configure reads ([#94](https://github.com/developerz-ai/universal-lsp/issues/94)) ([2bcf8af](https://github.com/developerz-ai/universal-lsp/commit/2bcf8af5ddd1768507ec4abed3528e46f25e9827))
* tidy scope fails closed on any unowned non-prose file; file before passthrough args ([#81](https://github.com/developerz-ai/universal-lsp/issues/81)) ([0d98a07](https://github.com/developerz-ai/universal-lsp/commit/0d98a07de6c4761307b190d1a00d3cda1c10968b))


### Performance

* committer memory, incremental checkpoint, cache size, perf gates ([#96](https://github.com/developerz-ai/universal-lsp/issues/96)) ([8f5c512](https://github.com/developerz-ai/universal-lsp/commit/8f5c512db1f60c1e11df3ca010f3f9f781b513a4))
* incremental checkpoint + read model, single-owner facts, mmap warm start ([#74](https://github.com/developerz-ai/universal-lsp/issues/74)) ([40ef0b3](https://github.com/developerz-ai/universal-lsp/commit/40ef0b312637687e80ca6c8613c988f0683e3d69))
* meet the memory and cache targets on developerz.ai; gate them ([#111](https://github.com/developerz-ai/universal-lsp/issues/111)) ([53fc255](https://github.com/developerz-ai/universal-lsp/commit/53fc255371a17674d1d2dcbdd6d39c9ceb5b12e4))


### Documentation

* ADRs 0005–0014, spec amendments, doc staleness ([#56](https://github.com/developerz-ai/universal-lsp/issues/56)) ([8aba847](https://github.com/developerz-ai/universal-lsp/commit/8aba847ef9f3e97fc16db1998e5bd9c2bd149cb0))
* declare health brief checks as `## Rows` ids ([#20](https://github.com/developerz-ai/universal-lsp/issues/20)) ([cc507bd](https://github.com/developerz-ai/universal-lsp/commit/cc507bd145b51168c472a16c00cd851e01c060dc))
* link issue templates by file so doc-links guard resolves ([#21](https://github.com/developerz-ai/universal-lsp/issues/21)) ([03db3e2](https://github.com/developerz-ai/universal-lsp/commit/03db3e23fa5ef9fd9cdf3df8cc41fad2d2ec2a0c))
* plan 101 to finish the engine, QA it and replace codegraph ([#55](https://github.com/developerz-ai/universal-lsp/issues/55)) ([3e134ae](https://github.com/developerz-ai/universal-lsp/commit/3e134ae8411533526e888f545b0efe95e9b17730))

## 0.0.x: before the first release

Hand-written while there was no release automation. Everything here ships in 0.1.0.

### Added

- Release pipeline: a `release-static` preset (LTO, per-architecture baseline,
  musl-static on Linux), tarballs for five targets with separate debug symbols,
  `SHA256SUMS`, a CycloneDX SBOM, cosign keyless signing and build-provenance
  attestations; multi-arch `ulsp` and `ulsp-ci` images on GHCR with `latest`
  promoted only to a green `main` ([releasing.md](docs/engine/releasing.md)).
- Repository foundation: CMake + presets (`dev`, `asan`, `release`), GoogleTest +
  CTest wiring, a three-tier gate (`bin/check --files` / `--changed` / full),
  and CI with a matrix build, a standalone graph-lite build, and a sanitizer job.
- Mechanical guards for the one-way dependency rule
  (`graph-lite-vocabulary`, `graph-lite-boundary`), plus `max-file-loc` and
  `doc-links` — each with its own test.
- The documentation set: [spec](docs/spec.md), [research findings](docs/research/things-to-know.md),
  per-subsystem design docs, three ADRs, and the standards.
- External ABI reference bindings (Ruby, JavaScript, Python probes under
  `bindings/`) that load graph-lite through its C ABI (#26).
- PR cadence standard: fleet work batched into at most five PRs per day
  ([pr-cadence.md](docs/standards/pr-cadence.md), #42).
- Public-tree guard (`scripts/public-tree.test.ts`): no internal host, private
  reference or home directory in the tree (#33).
- ADRs 0005–0014 and spec amendments for plan 101: language tiers, graph-lite CSR
  storage, format v2 and thread contract, symbol keys, candidate edges, vendored
  dependencies, the MCP tool surface, process modes, cache location; numeric
  targets in [performance.md](docs/engine/performance.md).
- Engine runtime core (`engine/include/engine/{core,text}/`): error hierarchy and
  `Result<T>`, strong ids, per-job arena with ASan poisoning, interactive (sticky)
  and background (LPT) worker pools, per-file cancellation generations, strand,
  published snapshots, mapped files, injected clock, rotating JSON-lines log,
  striped metrics, C-handle owners; UTF-8/16/32 position conversion and the line
  index. `ulsp_add_test` gains `LABELS` (`concurrency` marks the TSan lane's suites).

### Fixed

- `bin/setup`: a failed `apt-get update` no longer aborts before the install (#25).
- Preset files declare schema v5 so CMake 3.24 reads them (#36).
- CI never cancels runs on `main`; one toolchain pin and one local gate (#44).
- graph-lite standalone isolation documented with its failure evidence
  ([standalone-isolation.md](docs/graph-lite/standalone-isolation.md), #43).
