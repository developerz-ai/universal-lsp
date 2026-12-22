# Releasing

How a version of `ulsp` or of graph-lite gets versioned, built, signed and
published, and how a consumer checks what they downloaded. Three workflows do the
work; nobody bumps a version, pushes a tag or builds a release by hand. The
channels users install from (install script, npm, Homebrew, Scoop, winget,
deb/rpm) and `ulsp update` are in [distribution.md](distribution.md).

| Workflow                                                           | Runs on                                                   | Does                                                               |
| ------------------------------------------------------------------ | --------------------------------------------------------- | ------------------------------------------------------------------ |
| [`release-please.yml`](../../.github/workflows/release-please.yml) | push to `main`                                            | keeps one release PR per product; tags a merged one, opens a draft |
| [`release.yml`](../../.github/workflows/release.yml)               | dispatched at a `v*` / `graph-lite-v*` tag                | fills the draft (tarballs, checksums, SBOM, signature), publishes  |
| [`images.yml`](../../.github/workflows/images.yml)                 | dispatched at a `v*` tag; `ulsp-ci` when its file changes | `ghcr.io/developerz-ai/ulsp` and `ulsp-ci`                         |
| [`rust-truth.yml`](../../.github/workflows/rust-truth.yml)         | dispatched at a `v*` tag                                  | the Rust ground truth, on a throwaway machine; `release.yml` waits |
| [`pr-title.yml`](../../.github/workflows/pr-title.yml)             | a PR opened or its title edited                           | refuses a title that is not a conventional commit                  |

## Two products, two versions

|                | Engine (`ulsp`)                                          | graph-lite                                                     |
| -------------- | -------------------------------------------------------- | -------------------------------------------------------------- |
| Tag            | `vX.Y.Z`                                                 | `graph-lite-vX.Y.Z`                                            |
| Commits        | everything outside `graph-lite/`                         | anything touching `graph-lite/`                                |
| Changelog      | [`CHANGELOG.md`](../../CHANGELOG.md)                     | [`graph-lite/CHANGELOG.md`](../../graph-lite/CHANGELOG.md)     |
| Version stated | `engine/include/engine/version.h`, root `CMakeLists.txt` | `graph-lite/include/graph-lite.h`, `graph-lite/CMakeLists.txt` |
| "Latest"       | a stable release takes it; a prerelease never            | never                                                          |

`.release-please-manifest.json` holds the last released version of each. The
[`version-sync`](../../scripts/lint/version-sync.ts) guard fails the gate when a
file above disagrees with it, when a version line loses the `x-release-please-*`
marker the release PR rewrites, or when a version file is missing from
`release-please-config.json`. `packages/npm/ulsp/package.json` says `0.0.0` on
purpose: it is a template, and `scripts/release/npm.ts` stamps the tag's version
into the packages it builds.

A commit that touches both trees appears in both changelogs. A commit that only
touches `tests/graph-lite/` or `docs/graph-lite/` appears in neither.

## Cut a release

1. **Merge PRs with conventional titles.** PRs are squash-merged, so the title is
   the commit subject, and the subject decides the changelog section and the
   bump: `feat:` a minor, `fix:` and `perf:` a patch, `feat!:` (or a
   `BREAKING CHANGE:` footer) a breaking change, which before 1.0.0 is a minor.
   `docs:`, `refactor:`, `test:`, `build:`, `ci:` and `chore:` release nothing by
   themselves. `pr-title.yml` refuses any other title.
2. **Read the release PR.** After every push to `main`, `release-please.yml`
   opens or refreshes `chore(main): release X.Y.Z` (the engine) and
   `chore(main): release graph-lite X.Y.Z`. Each bumps its version files and
   the manifest and adds the new section to its changelog. Edit nothing in it:
   the next push to `main` regenerates it. To change what it says, fix the
   commit subject's source, a PR title, before merging that PR.
3. **Run the deep checks on `main`**: `heavy bin/check --deep`. Fuzzing, the soak, TSan,
   SCIP ground truth in six languages and the corpus smoke: no workflow runs them, and
   this is the only time they run. It names any missing toolchain (Go, a JDK) in its
   first step, and goes on after a fix with `--from <step>`. Rust's ground truth is left out,
   as its last lines say: it runs a stranger's build scripts, so `rust-truth.yml` does it at the
   tag. To know before you merge the release PR: `gh workflow run rust-truth.yml --ref main`. The release PR runs only the
   guards in CI: its diff is versions and prose (`scripts/lib/release-only.ts`), and
   `release.yml` requires green CI on every commit under the tag down to the last that
   was built and tested (`scripts/release/ci-passed.ts`).
4. **Its CI starts by itself.** GitHub holds the `pull_request` runs of a PR
   `GITHUB_TOKEN` opened as `action_required`, with no jobs, and a dispatched run's
   check never joins the PR's own (seen on #235, which became mergeable only once
   the held run passed). So `release-please.yml` approves the held runs at the
   PR's head instead of starting CI anywhere else. **If the release PR shows no
   checks**, or none running: read the failed `approve` job of the latest
   `Release PR` run on `main`, it names the fix. A held run: read the diff
   (version files, manifest, changelog, nothing else), then press "Approve
   workflows to run" on the PR, or
   `gh api -X POST repos/{owner}/{repo}/actions/runs/<id>/approve`. No run at
   all: close and reopen the PR, which starts one. Never `gh workflow run
   ci.yml`: that run's `Aggregate CI` does not count for the PR.
5. **Merge it when `main` is what you want to ship**, with its CI green. Squash,
   title untouched. With both release PRs open, merge one and wait for
   `release-please.yml` to refresh the other: they edit neighbouring lines of the
   manifest, so the second conflicts until it is regenerated
   (`always-update` in `release-please-config.json` is what makes that happen).
6. **Nothing else.** `release-please.yml` runs on that merge, tags the merge
   commit, opens the tag's GitHub release as a **draft**, and dispatches
   `release.yml` (and, for the engine, `rust-truth.yml`, which `release.yml` waits for, `images.yml`, `micro.yml` and `perf.yml`) at the tag. `release.yml`
   builds, signs, attaches every asset to the draft, writes its body and
   publishes it as the last step.

**No stored credential runs a release.** `release-please.yml` acts with the
run's own `GITHUB_TOKEN`, which expires with the job. GitHub starts no workflow
for a tag that token creates, so the workflow starts `release.yml` at each new
tag itself with `gh workflow run`, GitHub's documented exception, and approves
the release PR's held `pull_request` runs (step 4). `release.yml` refuses to run
from any ref that is not a `v*` or `graph-lite-v*` tag, and its `tag` input must
name the same tag. npm publishes through trusted publishing (OIDC), not a token.
A personal access token or an App key would expire or go stale and stop
releases with nobody noticing until a release is due; nothing here can.

A draft is invisible to `releases/latest/download/…`, to `install.sh` and to
`ulsp update`, so nobody sees a release without its binaries and signature.
If `release.yml` fails, the draft stays a draft and nothing is public. A
transient failure (a runner, a registry): re-run the failed jobs; the tag and the
draft are still there. A release run that never started (the dispatch failed):
`gh workflow run release.yml --ref <tag> -f tag=<tag>`. A failure in the tree: delete the draft, leave the tag,
fix it on `main` with a `fix:` PR and merge the next release PR, which is the
next patch version. A tag is immutable and a published release is never
overwritten: `publish` refuses a release that is no longer a draft, and refuses a
tag pushed by hand, because no draft exists for it.

Check what a tag would be verified against, from any commit:

```bash
bun run scripts/release/version-check.ts --tag v0.1.0
bun run scripts/release/version-check.ts --tag graph-lite-v0.2.0
```

### Pinning a version

The commits decide the version. To override that once, set `"release-as":
"X.Y.Z"` on the package in `release-please-config.json` (a `chore:` PR). The pin
is not consumed: after that version is tagged, delete the line in another
`chore:` PR. Until then `release-please.yml` fails on every push to `main` and
names the line, rather than open a second release PR for the same version.

### Prereleases

`publish` marks a `vX.Y.Z-<anything>` tag as a prerelease and never as "latest";
`ulsp update --channel beta` is what reads those. **No prerelease can be cut
yet:** `version-check.ts` requires `X.Y.Z` exactly, and CMake's
`project(VERSION)` cannot hold a suffix. Making `-rc.N` releasable means carrying
the suffix in `ULSP_VERSION_STRING` only; that is its own change, with its own
tests.

## The first releases

`release-please-config.json` pins both first versions, because the history
before the automation would otherwise compute its own:

| Product    | `release-as` | Why                                                                            |
| ---------- | ------------ | ------------------------------------------------------------------------------ |
| graph-lite | `0.2.0`      | format v2 and the ABI that came with it have landed; nothing was tagged before |
| engine     | `0.1.0`      | the first engine release                                                       |

Order: graph-lite first (its run is short and exercises tagging, signing and
publishing without the five-target build), then the engine. After both are
published, delete both `release-as` lines.

### The path to 1.0.0

- **Engine 0.x**: every release until the dz cutover (dz running on `ulsp` in
  place of codegraph, [plan 101](../plans/2026/12/07/101-finish-engine-replace-codegraph/overview.md)).
  Breaking changes to the LSP surface, the MCP tool names or the cache format are
  allowed and bump the minor. `1.0.0` is cut after the cutover, by pinning
  `"release-as": "1.0.0"` on the `.` package. From then on a breaking change is a
  major version and needs an ADR.
- **graph-lite 0.x**: the header and the persistence format may still change in a
  minor. `1.0.0` is the promise that `graph-lite.h` and the on-disk format are
  stable; the spec does not make it until the library has been proven inside the
  engine ([spec.md](../spec.md) non-goals). It is pinned the same way, on the
  `graph-lite` package, independently of the engine.

## What a release run does

| Job                   | Does                                                                                                                                                                     | Token                      |
| --------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | -------------------------- |
| `verify`              | tag == version in the tree, then waits for CI's required `Aggregate CI` on the tagged commit (`scripts/release/ci-passed.ts`); a red or absent verdict stops the release | read, `checks: read`       |
| `linux`               | `linux-x64`, `linux-arm64`: the `artifact` stage of `docker/release.Dockerfile`, each on its own CPU                                                                     | read                       |
| `native`              | `darwin-arm64`, `darwin-x64`, `windows-x64`: `scripts/release/native-build.ts` on hosted runners ([off Linux](#off-linux))                                               | read                       |
| `sbom`                | CycloneDX from `third_party/manifest.json`                                                                                                                               | read                       |
| `windows-zip`         | `ulsp-windows-x64.zip` from the windows tarball's own tree (Scoop, winget, install.ps1 read zip)                                                                         | read                       |
| `linux-packages`      | `.deb` and `.rpm` for amd64/arm64 with a pinned, checksum-verified nfpm                                                                                                  | read                       |
| `installers`          | `install.sh`, `install.ps1` as release assets                                                                                                                            | read                       |
| `sign`                | `SHA256SUMS`, its minisign signature (`ULSP_MINISIGN_KEY`), cosign keyless signature, GitHub build-provenance attestation                                                | `id-token`, `attestations` |
| `manifests`           | Homebrew formula, Scoop and winget manifests rendered from the signed `SHA256SUMS`                                                                                       | read                       |
| `notes`               | the release body: the version's changelog section, install/upgrade/verify text, the checksums table                                                                      | read                       |
| `publish`             | re-checks the sums, fills the draft, publishes it (a prerelease or graph-lite release never takes "latest")                                                              | `contents: write`          |
| `npm-packages`, `npm` | packs the npm packages; publishes them by trusted publishing in the `npm-publish` environment ([npm bootstrap](#npm-bootstrap))                                          | `id-token` (`npm` only)    |
| `homebrew`            | pushes the formula to the organisation's `homebrew-tap` repository (skips without `HOMEBREW_TAP_TOKEN`)                                                                  | read                       |

Every build job runs `ulsp --version` on the binary it just built and compares it
with the tag, byte for byte. **Five targets or none:** `sign` refuses to continue
if any tarball is missing, so a target that fails to compile blocks the release
rather than shipping a partial one.

### Off Linux

The macOS and Windows builds are one script, `scripts/release/native-build.ts`:
configure and build `release-static`, stage the symbols (macOS: `.dSYM`, strip,
ad-hoc re-sign), then `ulsp --version` and the grammar smoke. `release.yml` runs it at the
tag, and its `macos` job runs the whole engine suite there (`native-build.ts --macos-dev`)
before anything is signed. A failure in either leaves the release a draft: fix it on `main`
and merge the next release PR. No macOS runner to be had is the same stop: `sign` needs both, so
the job waits or fails and nothing is signed or published; `gh run rerun <id> --failed` goes on
from there.

Before that, a break shows where it is cheap to see. ci.yml's `portability` job builds and
tests Windows after every engine merge, and macOS after one that names code macOS runs
differently (`MACOS_SOURCES` in `scripts/lib/affected.ts`). The pull request ran both first,
on the suites that can differ there, for a diff that names that system's code, and builds
graph-lite standalone for a graph-lite change.

Windows builds with the **clang bundled in Visual Studio** (`VC\Tools\Llvm\x64\bin`,
found by `vswhere`), never a standalone LLVM. The MSVC STL refuses any clang older
than the one it shipped with (`STL1000: Unexpected compiler version`); the v0.1.0
run failed exactly so, when the runner's Visual Studio outran its `C:\Program
Files\LLVM`. The bundled clang moves with its own STL, and its directory goes
first on `PATH` so lld and llvm-ar are the same release.

`sign` and `npm` are the only jobs that hold an OIDC token. It checks out nothing, runs no
script from the tree and restores no cache; its only inputs are the artifacts
uploaded earlier in the same run. `scripts/release-parity.test.ts` asserts that shape,
along with SHA-pinned actions, per-job permissions, timeouts and the runner set.

A `graph-lite-v*` tag runs `verify`, packages the library's sources, and goes
through the same `sign`, `notes` and `publish`. It builds no engine binary.

### The release body

`notes` runs [`scripts/release/notes.ts`](../../scripts/release/notes.ts) over a
template per product in [`.github/release-notes/`](../../.github/release-notes/):
`{{changelog}}` is the version's section of the product's changelog, `{{tag}}`
and `{{version}}` fill the install, upgrade and verify commands, `{{checksums}}`
is the signed `SHA256SUMS` as a table. A placeholder the script does not know, or
a changelog with no section for the version, fails the job before anything is
published. [`.github/release.yml`](../../.github/release.yml) only groups
GitHub's own "Generate release notes" view by label; no published body comes
from it.

## The binary

The `release-static` CMake preset: `Release`, LTO, one CPU baseline per
architecture (`x86-64-v2`, `armv8-a`), mimalloc as the allocator, graph-lite
linked in statically.

| Target                       | Link                                                            | Debug symbols |
| ---------------------------- | --------------------------------------------------------------- | ------------- |
| `linux-x64`, `linux-arm64`   | fully static against musl: runs on any distro and in `scratch`  | `ulsp.debug`  |
| `darwin-arm64`, `darwin-x64` | system libraries only (macOS has no static libc), ad-hoc signed | `ulsp.dSYM`   |
| `windows-x64`                | clang, static CRT                                               | `ulsp.pdb`    |

Build the Linux binary locally exactly as the release does:

```bash
docker build -f docker/release.Dockerfile --target artifact -o out .   # out/ulsp, out/ulsp.debug
docker build -f docker/release.Dockerfile -t ulsp . && docker/smoke.sh ulsp
```

> **Verified:** every cell built and published for `v0.2.1` (2026-12-08); its
> release carries the linux, darwin and windows archives. A cell that fails on a
> tag fails loudly and nothing is published. Fix the build; do not drop the target.

## Release assets

| Asset                                                               | Content                                                                       |
| ------------------------------------------------------------------- | ----------------------------------------------------------------------------- |
| `ulsp-<target>.tar.gz`                                              | `ulsp-<target>/bin/ulsp`, `LICENSE`, `licenses/` (every shipped dependency's) |
| `ulsp-<target>-debug.tar.gz`                                        | the separate debug symbols for that exact binary                              |
| `ulsp.cdx.json`                                                     | CycloneDX 1.5 SBOM                                                            |
| `ulsp-windows-x64.zip`                                              | the same tree as the windows tarball, for Scoop, winget and `install.ps1`     |
| `ulsp_<ver>_{amd64,arm64}.deb`, `ulsp-<ver>-1.{x86_64,aarch64}.rpm` | `/usr/bin/ulsp`, built by nfpm from the release binary                        |
| `install.sh`, `install.ps1`                                         | the install scripts ([distribution.md](distribution.md))                      |
| `SHA256SUMS`                                                        | sha256 of every asset above                                                   |
| `SHA256SUMS.minisig`                                                | minisign signature by the key compiled into `ulsp` (`packaging/minisign.pub`) |
| `SHA256SUMS.sigstore.json`                                          | cosign bundle: signature, certificate, transparency-log entry                 |
| `ulsp.rb`, `ulsp.json`, `DeveloperzAI.ulsp*.yaml`                   | Homebrew formula, Scoop and winget manifests for this release                 |

The tarball layout is a contract (`scripts/release/package.ts` and its test):
`tar --strip-components=1` leaves `bin/ulsp`. `licenses/` comes from the build
tree that produced the binary (`--licenses <build>/licenses`, one notice per
`third_party/manifest.json` row, written at configure time from the fetched
archives): the packager refuses a tarball missing any row's notice.

## Install and verify

```bash
version=v0.1.0 target=linux-x64        # or linux-arm64, darwin-arm64, darwin-x64
base=https://github.com/developerz-ai/universal-lsp/releases/download/$version
curl -fsSLO "$base/ulsp-$target.tar.gz" -O "$base/SHA256SUMS"
sha256sum --check --ignore-missing SHA256SUMS      # macOS: shasum -a 256 --check --ignore-missing
mkdir -p ~/.local && tar -xzf "ulsp-$target.tar.gz" -C ~/.local --strip-components=1
~/.local/bin/ulsp --version
```

The checksum proves the download is intact. To prove `SHA256SUMS` itself is
signed by the release key (what `ulsp update` checks):

```bash
curl -fsSLO "$base/SHA256SUMS.minisig"
minisign -Vm SHA256SUMS -P RWTT4h6T+2/P1umIsP0FYzdNHNibCOjOfTdOhGl4h0Kx9SFWLoQavYdB
```

Or that it came from this repository's release workflow at that tag:

```bash
curl -fsSLO "$base/SHA256SUMS.sigstore.json"
cosign verify-blob SHA256SUMS \
  --bundle SHA256SUMS.sigstore.json \
  --certificate-oidc-issuer https://token.actions.githubusercontent.com \
  --certificate-identity "https://github.com/developerz-ai/universal-lsp/.github/workflows/release.yml@refs/tags/$version"
```

Or check one tarball's build provenance with the GitHub CLI:

```bash
gh attestation verify "ulsp-$target.tar.gz" --repo developerz-ai/universal-lsp
```

## The image

```bash
docker pull ghcr.io/developerz-ai/ulsp:v0.1.0
docker run --rm -i --network none -v "$PWD:/work:ro" -w /work ghcr.io/developerz-ai/ulsp:v0.1.0
```

`scratch` plus the static binary, for `linux/amd64` and `linux/arm64`. The
entrypoint is `ulsp serve --mcp --no-daemon`: MCP over stdio, the workspace is
the working directory, the process exits on stdin EOF. It needs no network, so
run it with `--network none`. There is no shell in the image; for anything other
than serving, override the entrypoint:

```bash
docker run --rm --entrypoint /ulsp ghcr.io/developerz-ai/ulsp:v0.1.0 --version
```

| Tag            | Means                                                   | Moves        |
| -------------- | ------------------------------------------------------- | ------------ |
| `vX.Y.Z`       | a release                                               | never        |
| `sha-<commit>` | the image of a release's commit                         | never        |
| `src-<hash>`   | identity: a hash of everything the Dockerfile copies in | never        |
| `latest`       | the newest stable release                               | at a release |

Pin `vX.Y.Z` or a digest. `latest` is a channel, not a version.

### How images are built and promoted

- **Built at a release**, not at every merge: an engine merge always changes the inputs, so
  each one was two cold static builds.
- **Build only when the inputs changed.** `scripts/release/build-hash.ts` hashes
  what `docker/release.Dockerfile` copies in, reading the list from the
  Dockerfile's own `COPY` lines. If `src-<hash>` already exists the build is
  skipped and the release's tags are a manifest copy. The question is "does
  an image with this hash exist", so a failed build is retried by the next run.
- **Smoke test before push.** Each architecture runs `docker/smoke.sh` on the
  image it built, on its own CPU, before pushing: `--version`, then an MCP
  `initialize` and a `status` call on a fixture workspace with the network
  removed. It will grow `init` and `explore` checks when those commands exist.
- **`latest` follows the published release.** `scripts/release/promote-latest.sh` moves it to
  the newest published stable release whose release.yml `publish` job succeeded, so a release
  whose CI or Rust ground truth failed, and stays a draft, never becomes the channel. It runs
  at both ends, under one lock (`promote-ulsp-latest`): images.yml's `promote` once the image
  is pushed, and release.yml's `latest` once the release is published. Whichever finishes
  last promotes; the other skips, and nothing waits. It never picks "this run's tag", so
  re-running an old release neither takes `latest` back nor skips a newer one.
- **`ulsp-ci:<hash>`** is the toolchain image (`docker/ci.Dockerfile`: clang-18,
  gcc-13, clang-format-18, clang-tidy-18, cmake, ninja, ccache, mold, valgrind,
  the pinned bun). It is rebuilt only when that file changes.

Base images are pinned by digest. To move one, change the tag and the digest
together:

```bash
docker buildx imagetools inspect alpine:3.23 --format '{{.Manifest.Digest}}'
```

## One-time repository setup

- **Actions may open pull requests.** Settings → Actions → General → "Allow
  GitHub Actions to create and approve pull requests", or
  `gh api -X PUT repos/developerz-ai/universal-lsp/actions/permissions/workflow -F can_approve_pull_request_reviews=true`.
  `release-please.yml` opens the release PRs with `GITHUB_TOKEN`; no secret is
  involved.
- **`ULSP_MINISIGN_KEY` (required).** The unencrypted secret key matching
  `packaging/minisign.pub` (`minisign -G -W`), as a repository secret. `sign`
  fails without it and checks the signature against the committed public key, so
  a mismatched secret fails before anything is published. Rotation:
  [distribution.md § The signing key](distribution.md#the-signing-key).
- **The `npm-publish` environment**, admitting `v*` tags only:
  `bun run scripts/repo-settings.ts --create-npm-environment`. npm's Trusted
  Publisher names it, and the `npm` job is the only job that deploys to it.
- **The npm bootstrap, once** — [below](#npm-bootstrap).
- **`HOMEBREW_TAP_TOKEN` (optional)** and the organisation's `homebrew-tap`
  repository. A token with `contents: write` on it; without it the `homebrew` job
  prints a notice and succeeds.

- The first push of each GHCR package is private. Make `ulsp` (and `ulsp-ci`, if
  CI is to pull it anonymously) public in the package settings, and confirm the
  repository has write access to both.
- Artifact attestations need the repository to be public, or a plan that includes
  them for private repositories.

## npm bootstrap

The `npm` job publishes with npm **trusted publishing**: npm exchanges the job's
GitHub OIDC token for a publish token that lives minutes, after checking it
against the Trusted Publisher configured on each package. No npm token is stored,
so none expires or leaks, and provenance is automatic. Trusted publishing cannot
create a package, so each of the six is bootstrapped by hand, once. Until all six
exist the `npm` job **fails** with an error naming this section; it never skips.

1. `npm login` as a member of the `@developerz-ai` organisation with publish
   rights.
2. Publish a first version of each package from the signed tarballs of an
   existing release (download `npm-packages` from its `release.yml` run, or build
   them: `bun run scripts/release/npm.ts --version <v> --dist <dir> --out npm`),
   platform packages first:
   `@developerz.ai/ulsp-linux-x64`, `@developerz.ai/ulsp-linux-arm64`,
   `@developerz.ai/ulsp-darwin-arm64`, `@developerz.ai/ulsp-darwin-x64`,
   `@developerz.ai/ulsp-win32-x64`, then `@developerz.ai/ulsp`. Each:
   `npm publish ./<package>.tgz --access public`.
3. On npmjs.com, for each of the six: Settings → Trusted Publisher → GitHub
   Actions: organisation `developerz-ai`, repository `universal-lsp`, workflow
   `release.yml`, environment `npm-publish`. Then, under publishing access,
   require two-factor authentication and disallow tokens.
4. Re-run the failed `npm` job of the release that stopped, if any. Versions npm
   already holds are skipped.
   A package that exists but lacks its Trusted Publisher (or names another
   workflow or environment) fails at publish with `ENEEDAUTH`, and the job
   says so: that is step 3 not done for that package. v0.2.1 stopped there.

The job pins Node `22.14.0` (trusted publishing's floor) and npm `11.5.2`: npm
11.6.x installs globally without a resolvable `sigstore` and a provenance publish
dies "Cannot find module 'sigstore'". It sets no `registry-url` and writes no
`.npmrc`: an `_authToken` line with no token is an empty credential npm prefers
over the OIDC exchange (`ENEEDAUTH`). Each package is one `npm publish`, so each
exchanges its own token.

## Repo settings

What the repository's settings page should say. Changing them is a maintainer's
decision and a maintainer's command; this list is the reviewed copy, and
`bun run scripts/repo-settings.ts --check` reports where the live repository
differs from it (it reads through `gh api` and writes nothing).

```json
{
  "description": "One static binary that gives editors (LSP) and AI agents (MCP) code intelligence for 50+ languages: definitions, references, call graphs, impact of a change. No external language servers, ever. Ships graph-lite, an embeddable property-graph library with a C ABI.",
  "homepage": "https://github.com/developerz-ai/universal-lsp/blob/main/docs/README.md",
  "topics": [
    "ai-agents",
    "call-graph",
    "code-intelligence",
    "code-navigation",
    "cpp",
    "cpp20",
    "developer-tools",
    "embedded-database",
    "graph-database",
    "knowledge-graph",
    "language-server",
    "language-server-protocol",
    "lsp",
    "lua",
    "mcp",
    "mcp-server",
    "model-context-protocol",
    "static-analysis",
    "tree-sitter"
  ],
  "has_discussions": true,
  "allow_squash_merge": true,
  "squash_merge_commit_title": "PR_TITLE"
}
```

- `squash_merge_commit_title` is the one the release automation needs:
  `PR_TITLE` makes the checked PR title the commit subject. With GitHub's default
  (`COMMIT_OR_PR_TITLE`) a single-commit PR is merged under its commit's subject,
  which `pr-title.yml` never saw.
- `has_discussions`: questions and plugin show-and-tell belong there, not in
  issues. Once it is on, add a Discussions link to
  `.github/ISSUE_TEMPLATE/config.yml`.

To apply:

```bash
gh repo edit developerz-ai/universal-lsp --description "<description>" --homepage "<homepage>" \
  --enable-discussions --enable-squash-merge --add-topic call-graph,mcp-server
gh api -X PATCH repos/developerz-ai/universal-lsp -f squash_merge_commit_title=PR_TITLE
```

Labels the automation expects: `autorelease: pending` and `autorelease: tagged`
(created by release-please on its first run), and `type:perf` beside the existing
`type:feat`, `type:fix` and `type:docs` for `.github/release.yml`.
