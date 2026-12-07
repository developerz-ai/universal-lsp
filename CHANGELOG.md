# Changelog

Notable changes to the **engine** (`ulsp`). graph-lite is versioned and released
independently; its changes are in [graph-lite/CHANGELOG.md](graph-lite/CHANGELOG.md),
because an embedder tracking the library should not have to read engine entries
to find them.

Each release section below is written by the release PR from the conventional
commit subjects merged since the previous release; do not edit one by hand
([releasing.md](docs/engine/releasing.md)).
Versioning: [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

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
