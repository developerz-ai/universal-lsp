# Releasing

How a version of `ulsp` gets built, signed and published, and how a consumer
checks what they downloaded. Two workflows do the work; nobody builds a release
by hand. The channels users install from (install script, npm, Homebrew, Scoop,
winget, deb/rpm) and `ulsp self-update` are in [distribution.md](distribution.md).

| Workflow                                             | Runs on                                   | Publishes                                                |
| ---------------------------------------------------- | ----------------------------------------- | -------------------------------------------------------- |
| [`release.yml`](../../.github/workflows/release.yml) | a `v*` or `graph-lite-v*` tag             | the GitHub release: tarballs, checksums, SBOM, signature |
| [`images.yml`](../../.github/workflows/images.yml)   | push to `main`, a `v*` tag, CI completing | `ghcr.io/developerz-ai/ulsp` and `ulsp-ci`               |

## Cut a release

1. **Bump the version in a PR.** It is said in two places that must agree:
   `engine/include/engine/version.h` (all four macros) and `project(… VERSION …)`
   in the root `CMakeLists.txt`. Add the `CHANGELOG.md` section. Merge.
2. **Wait for `main` to be green** on that commit.
3. **Tag that commit** `vX.Y.Z` and push the tag:

   ```bash
   git tag v0.1.0 <commit> && git push origin v0.1.0
   ```

Everything else is the workflow. If the tag does not equal the version in the
tree, the first step of the first job fails with the fix in the message. A tag is
immutable and a published release is never overwritten (`gh release create`
refuses an existing one), so a wrong tag is fixed by the next patch version, not
by moving the tag.

Check before tagging, from the commit you intend to tag:

```bash
bun run scripts/release/version-check.ts --tag v0.1.0
```

## What a `v*` tag runs

| Job                   | Does                                                                                                                      | Token                      |
| --------------------- | ------------------------------------------------------------------------------------------------------------------------- | -------------------------- |
| `verify`              | tag == version, then the full gate (`bin/check`)                                                                          | read                       |
| `linux`               | `linux-x64`, `linux-arm64`: the `artifact` stage of `docker/release.Dockerfile`, each on its own CPU                      | read                       |
| `native`              | `darwin-arm64`, `darwin-x64`, `windows-x64`: the `release-static` preset on hosted runners                                | read                       |
| `sbom`                | CycloneDX from `third_party/manifest.json`                                                                                | read                       |
| `windows-zip`         | `ulsp-windows-x64.zip` from the windows tarball's own tree (Scoop, winget, install.ps1 read zip)                          | read                       |
| `linux-packages`      | `.deb` and `.rpm` for amd64/arm64 with a pinned, checksum-verified nfpm                                                   | read                       |
| `installers`          | `install.sh`, `install.ps1` as release assets                                                                             | read                       |
| `sign`                | `SHA256SUMS`, its minisign signature (`ULSP_MINISIGN_KEY`), cosign keyless signature, GitHub build-provenance attestation | `id-token`, `attestations` |
| `manifests`           | Homebrew formula, Scoop and winget manifests rendered from the signed `SHA256SUMS`                                        | read                       |
| `publish`             | re-checks the sums, creates the release (a prerelease or graph-lite release never takes "latest")                         | `contents: write`          |
| `npm-packages`, `npm` | packs the npm packages; publishes them with provenance (skips without `NPM_TOKEN`)                                        | `id-token` (`npm` only)    |
| `homebrew`            | pushes the formula to the organisation's `homebrew-tap` repository (skips without `HOMEBREW_TAP_TOKEN`)                   | read                       |

Every build job runs `ulsp --version` on the binary it just built and compares it
with the tag, byte for byte. **Five targets or none:** `sign` refuses to continue
if any tarball is missing, so a target that fails to compile blocks the release
rather than shipping a partial one.

`sign` is the only job that holds an OIDC token. It checks out nothing, runs no
script from the tree and restores no cache; its only inputs are the artifacts
uploaded earlier in the same run. `scripts/release-parity.test.ts` asserts that shape,
along with SHA-pinned actions, per-job permissions, timeouts and the runner set.

A `graph-lite-v*` tag runs `verify`, packages the library's sources, and goes
through the same `sign` and `publish`. It builds no engine binary.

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

> **Verified so far:** `linux-x64`, built and smoke-tested locally. `linux-arm64`
> uses the same Dockerfile on an arm64 runner and has not run yet. The macOS and
> Windows cells have never run: if one fails on the first tag, it fails its own
> cell loudly and nothing is published. Fix the build; do not drop the target.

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
signed by the release key (what `ulsp self-update` checks):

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
| `sha-<commit>` | the image for a commit on `main` or a tag               | never        |
| `src-<hash>`   | identity: a hash of everything the Dockerfile copies in | never        |
| `latest`       | the newest `main` commit whose CI run is green          | on promotion |

Pin `vX.Y.Z` or a digest. `latest` is a channel, not a version.

### How images are built and promoted

- **Build only when the inputs changed.** `scripts/release/build-hash.ts` hashes
  what `docker/release.Dockerfile` copies in, reading the list from the
  Dockerfile's own `COPY` lines. If `src-<hash>` already exists the build is
  skipped and the commit's `sha-` tag is a manifest copy. The question is "does
  an image with this hash exist", so a failed build is retried by the next run.
- **Smoke test before push.** Each architecture runs `docker/smoke.sh` on the
  image it built, on its own CPU, before pushing: `--version`, then an MCP
  `initialize` and a `status` call on a fixture workspace with the network
  removed. It will grow `init` and `explore` checks when those commands exist.
- **`latest` moves only to a green tip.** The `promote` job is serialized
  (`promote-ulsp-latest`) and promotes the tip of `main`, never "its own" image,
  and only once the tip's `Aggregate CI` job succeeded. It runs after the image is
  published and again when CI completes, so whichever finishes last promotes.
- **`ulsp-ci:<hash>`** is the toolchain image (`docker/ci.Dockerfile`: clang-18,
  gcc-13, clang-format-18, clang-tidy-18, cmake, ninja, ccache, mold, valgrind,
  the pinned bun). It is rebuilt only when that file changes.

Base images are pinned by digest. To move one, change the tag and the digest
together:

```bash
docker buildx imagetools inspect alpine:3.23 --format '{{.Manifest.Digest}}'
```

## One-time repository setup

- **`ULSP_MINISIGN_KEY` (required).** The unencrypted secret key matching
  `packaging/minisign.pub` (`minisign -G -W`), as a repository secret. `sign`
  fails without it and checks the signature against the committed public key, so
  a mismatched secret fails before anything is published. Rotation:
  [distribution.md § The signing key](distribution.md#the-signing-key).
- **`NPM_TOKEN` (optional).** An npm automation token that can publish the
  `@developerz-ai` scope. Without it the `npm` job prints a notice and succeeds.
- **`HOMEBREW_TAP_TOKEN` (optional)** and the organisation's `homebrew-tap`
  repository. A token with `contents: write` on it; without it the `homebrew` job
  prints a notice and succeeds.

- The first push of each GHCR package is private. Make `ulsp` (and `ulsp-ci`, if
  CI is to pull it anonymously) public in the package settings, and confirm the
  repository has write access to both.
- Artifact attestations need the repository to be public, or a plan that includes
  them for private repositories.
