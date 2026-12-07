# 24 — CI fast + cheap, releases, GHCR images

> Part of [overview.md](overview.md). Depends on: 07 (presets), 14 (binary). CI speed items can start day 1.
> Owner agent: `engine-dev`. Area: `.github/workflows/`, `scripts/lib/gate.ts`, `scripts/ci-parity.test.ts`, `docker/`, `.dockerignore`.
> Read first: gold-standards `docs/developer-experience/cheap-cicd.md`, `smart-builds.md`, `linting-ci.md`.

## CI: fast, cheap, efficient

| Change                                                                                                                                                                                                                          | Why / effect                                                                |
| ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | --------------------------------------------------------------------------- |
| **Prebuilt CI toolchain image** `ghcr.io/<org>/ulsp-ci:<hash>` (clang-18/gcc-13, clang-format-18, clang-tidy-18, cmake, ninja, ccache, bun, valgrind). Rebuilt only when `docker/ci.Dockerfile` changes (keyed by content hash) | Removes `apt-get` from every job (today every job installs packages)        |
| **ccache** with `actions/cache`: restore everywhere, **save on main only**                                                                                                                                                      | Fixes `ci.yml:128` saving on PRs. Warm rebuilds drop to seconds             |
| PR matrix = **one cell** (clang, dev) + scoped ASan on affected subsystems. The gcc cell, full ASan, TSan, Windows, macOS and arm64 run on `main` + weekly + tags                                                               | gold-standards matrix rule. PR wall time target is **< 5 min**, p50 ≤ 3 min |
| `merge_group` trigger + `workflow_dispatch`                                                                                                                                                                                     | Queue-friendly; main-only jobs can be rerun by hand                         |
| Aggregator asserts `detect.result == success` (fail closed)                                                                                                                                                                     | Today `ci.yml:220` greps only failure/cancelled                             |
| actionlint pinned (no `curl \| bash` from main, `ci.yml:202`), in the gate too                                                                                                                                                  | Parity                                                                      |
| clang-tidy: **incremental** on changed files in PRs, full on main                                                                                                                                                               | Fast; it is CI-only today, which is a parity gap                            |
| `persist-credentials: false` on `detect` (`ci.yml:43`)                                                                                                                                                                          | Workflow-security rule                                                      |
| Nightly workflow: fuzz 30 min/target, corpus, SCIP accuracy, soak, macro benches, self-containment sandbox                                                                                                                      | All heavy work moves off the PR path                                        |
| Billing visibility: a weekly job summary of minutes per job                                                                                                                                                                     | gold-standards cheap-CI checklist                                           |

`scripts/lib/gate.ts` and `ci.yml` change together; `scripts/ci-parity.test.ts`
gains assertions for the new lanes. Runners stay `ubuntu-latest` (macOS and
Windows hosted runners on main/weekly only; parity test updated to allow exactly
those labels).

## Releases (`release.yml`, fixing what the survey found)

| Item       | Detail                                                                                                                                                                                                                                                                       |
| ---------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Fix        | Pin clang-format-18 (`release.yml:33`); SHA-pin `upload-artifact`/`download-artifact` (`:88`, `:100`); `contents: write` only on `publish` (`:12-13`); fail if the tarball has no binary (`:84` uses `\|\| true`); a `graph-lite-v*` tag packages only graph-lite            |
| Targets    | `linux-x64`, `linux-arm64` (static: musl + mimalloc, so it runs on any distro and in scratch containers), `darwin-arm64`, `darwin-x64`, `windows-x64`                                                                                                                        |
| Assets     | `ulsp-<target>.tar.gz` with `bin/ulsp` at depth 1 after `--strip-components=1` (dz contract #21), `SHA256SUMS`, SBOM (CycloneDX from `third_party/manifest.json`), **cosign keyless signatures + GitHub artifact attestations** (removes dz's "no upstream signatures" soak) |
| Version    | One source of truth (`engine/include/engine/version.h`); a test asserts tag == version == `ulsp --version` output                                                                                                                                                            |
| graph-lite | `graph-lite-v*`: source tarball + amalgamated `graph-lite.h`/`graph-lite.c` (SQLite-style drop-in) + prebuilt `libgraph-lite.{so,dylib,dll}` for FFI users                                                                                                                   |
| Changelog  | `CHANGELOG.md` sections per release (it is stale today)                                                                                                                                                                                                                      |

## GHCR images (`docker/`)

| Image                   | Base                                            | Content                                                | Tags                                                                  |
| ----------------------- | ----------------------------------------------- | ------------------------------------------------------ | --------------------------------------------------------------------- |
| `ghcr.io/<org>/ulsp`    | `scratch` (static binary) + a `-debian` variant | `ulsp` only; entrypoint `ulsp serve --mcp --no-daemon` | `latest`, `vX.Y.Z`, `sha-<commit>`; multi-arch amd64+arm64 via Buildx |
| `ghcr.io/<org>/ulsp-ci` | ubuntu 24.04                                    | toolchain for CI and devcontainer                      | content hash                                                          |

Promotion follows gold-standards: build when no image carries the build hash; move
`latest` in a serialized job only after the tip is green; base images pinned by
digest. Smoke test inside the image: `ulsp --version`, `init` and `explore` on a
fixture repo.

## Done when

- PR CI p50 ≤ 3 min, p95 ≤ 5 min, measured over 20 PRs and recorded in status evidence.
- A tagged release publishes 5 targets + signatures + SBOM + multi-arch image; the
  dz pin flow (26) can consume it.
