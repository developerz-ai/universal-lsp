# Releasing

How a version of `ulsp` or of graph-lite gets versioned, built, signed and
published, and how a consumer checks what they downloaded. `bin/release` and the
workflows do the work; nobody bumps a version, pushes a tag or builds a release by hand. The
channels users install from (install script, npm, Homebrew, Scoop, winget,
deb/rpm) and `ulsp update` are in [distribution.md](distribution.md).

| Workflow                                                           | Runs on                                                        | Does                                                                              |
| ------------------------------------------------------------------ | -------------------------------------------------------------- | --------------------------------------------------------------------------------- |
| `bin/release pr`, `bin/release tag`                                | whoever cuts the release                                       | opens the release PR of each product; tags a merged one, opens a draft            |
| [`release-please.yml`](../../.github/workflows/release-please.yml) | push to `main`                                                 | refuses a [pin](#pinning-a-version) that is used up                               |
| [`release.yml`](../../.github/workflows/release.yml)               | dispatched at a `v*` / `graph-lite-v*` tag                     | fills the draft (tarballs, checksums, SBOM, signature), publishes; then the image |
| [`release-build.yml`](../../.github/workflows/release-build.yml)   | called by `release.yml`; a PR that changes its recipe; by hand | every file of an engine release, unsigned; alone, [the rehearsal](#the-rehearsal) |
| [`profile.yml`](../../.github/workflows/profile.yml)               | `bin/dev profile-release`                                      | [the profile](#the-profile) that the compiler gets, for each system               |
| [`images.yml`](../../.github/workflows/images.yml)                 | `docker/ci.Dockerfile` changes on `main`; by hand              | `ghcr.io/developerz-ai/ulsp-ci`, the toolchain                                    |
| [`deep.yml`](../../.github/workflows/deep.yml)                     | by hand on `main`; dispatched at a `v*` tag                    | [the deep checks](#the-deep-checks); `release.yml` waits                          |
| [`rust-truth.yml`](../../.github/workflows/rust-truth.yml)         | dispatched at a `v*` tag                                       | the Rust ground truth, on a throwaway machine; `release.yml` waits                |
| [`pr-title.yml`](../../.github/workflows/pr-title.yml)             | a PR opened or its title edited                                | refuses a title that is not a conventional commit                                 |

## Two products, two versions

|                | Engine (`ulsp`)                                                         | graph-lite                                                                 |
| -------------- | ----------------------------------------------------------------------- | -------------------------------------------------------------------------- |
| Tag            | `vX.Y.Z`                                                                | `graph-lite-vX.Y.Z`                                                        |
| Commits        | everything outside `graph-lite/`                                        | anything touching `graph-lite/`                                            |
| Changelog      | a file for each version, listed in [`CHANGELOG.md`](../../CHANGELOG.md) | [`graph-lite/CHANGELOG.md`](../../graph-lite/CHANGELOG.md), in its archive |
| Version stated | `engine/include/engine/version.h`, which CMake reads                    | `graph-lite/include/graph-lite.h`, `graph-lite/CMakeLists.txt`             |
| "Latest"       | a stable release takes it; a prerelease never                           | never                                                                      |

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
   `BREAKING CHANGE:` footer) a breaking change: a major, or a minor while the product is 0.x.
   `docs:`, `refactor:`, `test:`, `build:`, `ci:` and `chore:` release nothing by
   themselves. `pr-title.yml` refuses any other title.
   The PR's body is the rest of that commit, and nothing else of the branch reaches
   release-please: a `BREAKING CHANGE:` footer in one of its commits is lost unless the body
   says it. Of several in one commit the changelog keeps one, so each is a commit of its own in
   the body, which `pr-title.yml` checks. This writes them, to go at the body's end:

   ```bash
   bun run scripts/release/commit-message.ts --breaking origin/main..HEAD
   ```

   The title then goes without a `!`, which would be one breaking change more.
   No line of the changelog names a user of GitHub: release-please makes a link of every `@name` in one, in
   backticks too, so `pr-title.yml` refuses it. Write the `property` decorator, without its `@`.
2. **Open the release PR: `bin/release pr`**, and read it. It opens `chore(main): release X.Y.Z` (the
   engine) and `chore(main): release graph-lite X.Y.Z`, each where there is something to release, as
   [the account that runs it](#who-makes-a-release). Each bumps its version files and the manifest and
   writes what changed: of the engine a file of its own and a line in the index (`scripts/lib/changelog.ts`),
   of graph-lite a section of its one changelog. Edit nothing in it: run again, the command writes it anew. To
   change what it says, fix the commit subject's source, a PR title, before merging that PR. **After
   any other merge to `main` run it again:** the next release begins behind this one's merge, so what
   came in between would be in no changelog, and `bin/pr merge` refuses such a release PR. `--dry-run`
   prints the version and the changelog and writes nothing.
3. **Run the deep checks on `main`**: `gh workflow run deep.yml --ref main`, about an hour, and merge the
   release PR once they are green and before anything else is merged ([the deep checks](#the-deep-checks):
   what they are, and why `bin/pr merge` refuses a release without them). Rust's ground truth runs at the tag by
   itself; to know before:
   `gh workflow run rust-truth.yml --ref main`, and after a change to what is compiled
   `gh workflow run release-build.yml --ref main` ([the rehearsal](#the-rehearsal)). When that says
   how well [the profile](#the-profile) fits and it is under 90 %, take a new one first. The release PR
   runs only the guards in CI: its diff is versions and prose (`scripts/lib/release-only.ts`), and
   `release.yml` requires green CI on every commit under the tag down to the last that
   was built and tested (`scripts/release/ci-passed.ts`).
   After a change to extraction or resolving also `bin/qa big --against <the last release>`, about
   two hours on a machine that does nothing else, and read each `lost.txt` and the times of `init`
   ([real projects](real-projects.md)): the last run before 1.3 ended on two crashes, in ktor and in
   Rails, and found 14 functions of a Redis header gone, with every suite green. The one before 1.4
   found swift-nio slower to index, which no bench times. And `bin/qa sweep --against <the last release>`, which
   applies the same renames with both and lists each line that only one of them wrote: read it
   ([the sweep](qa.md#the-sweep-binqa-sweep)).
4. **Merge it when `main` is what you want to ship**: `bin/pr merge <N> --wait`, once you have read its
   diff. It is a pull request as any other: its CI starts by itself, and it is reviewed. With both
   release PRs open, merge one, then `bin/release pr` again: they edit neighbouring lines of the manifest,
   so the second conflicts until it is written anew (`always-update` in `release-please-config.json`).
5. **`bin/release tag`**, after a `git pull`: it refuses while `main` here is not the one on GitHub. It
   tags the merge commit, opens the tag's GitHub release as a **draft**, and starts `release.yml` (and,
   for the engine, `rust-truth.yml` and `deep.yml`, which `release.yml` waits for, `micro.yml` and
   `perf.yml`) at the tag. `release.yml` builds, signs, attaches every asset to the draft, writes its
   body and publishes it as the last step. **When it fails half way, run it again**: it reads what GitHub
   has, and does the rest.

   | It ended with                      | The next run                                                                                                                       |
   | ---------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------- |
   | the PR merged, and no tag          | does all of it                                                                                                                     |
   | the tag, and no draft              | opens the draft; a tag at another commit it refuses                                                                                |
   | the draft, and the PR not labelled | labels it, and opens no second draft, which GitHub would take                                                                      |
   | a run that GitHub did not start    | starts the ones that are missing, a bench also when the release is public by then. One that was red is re-run, not started (below) |

### Who makes a release

The account whose token opens a pull request or a draft release stays its author on GitHub, whoever
merges or publishes it. Until 1.6.0 that was the token of a workflow, so each release was one of
`github-actions[bot]`. Now it is the account of whoever runs `bin/release`: the one `gh` is signed in
with, or the one of `GH_TOKEN`, an app's too. It refuses the bot, and a release PR that the bot opened.
`scripts/release-automation.test.ts` holds every workflow to making none of them.

What is released is still decided by release-please: `bin/release` calls its library
(`scripts/release/cut.ts`), pinned in `bun.lock`, with the same two configuration files.

**No stored credential runs a release.** The repository holds none for it: `bin/release` takes the login of
the machine it runs on, hands it to GitHub alone and prints it nowhere. From the tag on the runs have their
own `GITHUB_TOKEN`, which expires with the job: with it `release.yml` fills and publishes the draft, whose
author stays who opened it. Its files are uploaded by the bot, which GitHub's API shows and its page does
not. `release.yml` refuses to run from any ref that is not a `v*` or `graph-lite-v*` tag, and its `tag`
input must name the same tag. npm publishes through trusted publishing (OIDC), not a token. A personal
access token or an App key in the repository's secrets would expire or go stale and stop releases with
nobody noticing until a release is due; nothing here can.

### When a release fails

A draft is invisible to `releases/latest/download/…`, to `install.sh` and to
`ulsp update`, so nobody sees a release without its binaries and signature.
If `release.yml` fails, the draft stays a draft and nothing is public. A
transient failure (a runner, a registry): re-run the failed jobs; the tag and the
draft are still there. A release run that never started: `bin/release tag`. A failure
in the tree: delete the draft, leave the tag, fix it on `main` with a `fix:` PR and merge the next release PR, which is the
next patch version. A tag is immutable and a published release is never
overwritten: `publish` refuses a release that is no longer a draft, and refuses a
tag pushed by hand, because no draft exists for it. One public release it accepts: its own,
with the same `SHA256SUMS`. GitHub can publish and lose the answer; re-run the failed job, and
npm and the image go on.

Check what a tag would be verified against, from any commit:

```bash
bun run scripts/release/version-check.ts --tag vX.Y.Z
bun run scripts/release/version-check.ts --tag graph-lite-vX.Y.Z
```

### The deep checks

What is too slow for a pull request: half-typed code of every language, what Python itself says a name
means, an index after a pull, SCIP ground truth in six languages, a build with the oldest GCC that is
promised, a soak, the thread check, every suite in other orders, the random saves from many more
seeds, and half an hour for each fuzz target. `scripts/lib/deep.ts` says what each job of
[`deep.yml`](../../.github/workflows/deep.yml) runs. One of them here:
`bin/check --deep --group <job>`; all of them, for hours: `heavy bin/check --deep`. Both are red at once on a
machine that lacks a tool of theirs.

`release.yml` signs no release of the engine until the check "Deep checks" is green on the tagged commit. One
of graph-lite waits for its own part of them, a job of `release.yml` (the last point below). 1.6 was one
command from going out without: it did not build with GCC 13, and the thread check had not linked for
weeks.

| Case                                           | What happens                                                                                      | Costs the release |
| ---------------------------------------------- | ------------------------------------------------------------------------------------------------- | ----------------- |
| green on `main`, then the release PR is merged | the run at the tag finds that verdict and starts no job                                           | nothing           |
| not over on `main`                             | `bin/pr merge <N> --wait` waits for them                                                          | nothing           |
| green, and then something else came to `main`  | `bin/pr merge` refuses the release PR, and names the commits that made them void                  | the run once more |
| red or cancelled on `main`, or nobody ran them | the same refusal, with what to do                                                                 | the run           |
| merged by hand all the same                    | the run at the tag does all of them, beside the builds: no verdict but a green one counts         | about 40 minutes  |
| red at the tag                                 | nothing is signed, the draft stays: re-run a flake, or fix `main` and take the next patch version | the version       |

- **The tag is never the commit that was checked**: it is the release PR's, one on top. So a green run
  counts for the commit above it that adds what release-please writes and nothing else: the version, on
  the lines it marks, and the changelog (`sameToDeepChecks` in `scripts/release/ci-passed.ts`, which reads
  the changes and not the titles). Two releases in a row are such commits. Any other change in between,
  a script or a page of docs too, and all of it runs at the tag: start the run on the head of `main`
  that the release PR will be merged on.
- **Before the merge, not after**: a defect that is found at the tag costs a version, because a tag never
  moves. On `main` it costs a pull request. So `bin/pr merge` asks before a release of ulsp is merged
  (`scripts/lib/deep-verdict.ts`), by the same rule as the run at the tag. While 1.7 was being cut a pull request came to
  `main` during the run, which made it void, and nobody was told.
- **A cancelled run is a red one.** Its last job says so, and the release stops at once instead of waiting
  for a verdict that never comes.
- A second run on one commit waits for the first and then has nothing to do. `gh run rerun <id> --failed`
  asks the red jobs again.
- **A release of graph-lite asks what of them is graph-lite's**, and no more: its three fuzzers, half an hour
  each, and its suites that start threads, under ThreadSanitizer (`graph-lite-deep` in `release.yml`). Such a
  release took 2 minutes and now takes about 40. To know before the merge: a green `deep.yml` on `main`, or
  `bin/dev remote 'bin/dev fuzz graph-lite 1800'`.

### Pinning a version

The commits decide the version. To override that once, set `"release-as":
"X.Y.Z"` on the package in `release-please-config.json` (a `chore:` PR). The pin
is not consumed: after that version is tagged, delete the line in another
`chore:` PR. Until then `release-please.yml` fails on every push to `main` and
names the line, and `bin/release pr` refuses, rather than open a second release PR for the same version.

### Prereleases

`publish` marks a `vX.Y.Z-<anything>` tag as a prerelease and never as "latest";
`ulsp update --channel beta` is what reads those. **No prerelease can be cut
yet:** `version-check.ts` requires `X.Y.Z` exactly, and CMake's
`project(VERSION)` cannot hold a suffix. Making `-rc.N` releasable means carrying
the suffix in `ULSP_VERSION_STRING` only; that is its own change, with its own
tests.

### A bad release

An install that [updates itself](distribution.md#automatic-updates) takes a release 24 hours after it is
published. Until then a bad one can be pulled, and nobody gets it unasked:

```bash
gh release edit vX.Y.Z --prerelease                    # no `ulsp update` takes it any more
gh release view --json tagName                         # `latest` is the one before: install.sh and .ps1
npm dist-tag add @developerz.ai/ulsp@A.B.C latest      # the one before, for npx and npm i
image=ghcr.io/developerz-ai/ulsp                       # and for docker
docker buildx imagetools create -t $image:latest $image:vA.B.C
```

The Homebrew tap goes back with `latest` by itself, but not to a release before 1.7.0, whose formula
nobody signed: its run is red then, and the pulled one is served until `Formula/ulsp.rb` is deleted there.

Then fix it and cut the next patch. Do not move the tag: the signature names it, and somebody has it.
After the 24 hours the next patch is all there is, and it waits its own day too: whoever cannot wait
runs `ulsp update`, or `ulsp update --rollback`, after which the bad one does not come back.

## Cutting 1.0.0

Once. What 1.0 promises is [stability.md](stability.md) and
[ADR 0024](../architecture/decisions/0024-what-one-point-zero-promises.md). It is a version of the
engine alone: **graph-lite stays 0.x**, with no pin and no release of its own unless its commits
ask for one. Its 1.0.0 would promise the header and the on-disk format, which the spec does not do
until the library is proven outside the engine ([spec.md](../spec.md) non-goals).

`bump-minor-pre-major` makes a breaking commit before 1.0.0 a minor, so no commit cuts 1.0.0: a
[pin](#pinning-a-version) does. After it the same setting has no effect, and `!` is a major.

1. **The contract is in.** Every `BREAKING CHANGE:` since the last 0.x tag has its line in the
   [migration table](stability.md#from-0x-to-10): the first command lists them. Before each
   merge, its body has every one of its branch ([Cut a release](#cut-a-release), step 1): the
   other two print one number.

   ```bash
   git log v0.7.0..main --format=%B | grep '^BREAKING CHANGE: '
   bun run scripts/release/commit-message.ts --breaking origin/main..HEAD | grep -c '^BREAKING CHANGE: '
   gh pr view --json body --jq .body | grep -c '^BREAKING CHANGE: '
   ```

2. **The deep checks and the rehearsal pass on `main`**: `gh workflow run deep.yml --ref main`,
   `gh workflow run rust-truth.yml --ref main`, and
   `gh workflow run release-build.yml --ref main` ([the rehearsal](#the-rehearsal)).
3. **The dry run passes** ([below](#dry-run)). The release PR runs only the guards in CI, and the
   engine's suite first meets the number 1.0.0 on the release runner. A test that knows the version
   is found here instead.
4. **The pin**: a `chore:` PR that adds `"release-as": "1.0.0"` to the package `.` in
   `release-please-config.json`, and nothing to `graph-lite`.
5. **The release PR** then says `chore(main): release 1.0.0`. Read it as for any release: the
   breaking changes are at the top of its section. All of them: these two print one number, or a
   footer was lost on the way. Then merge it, and `bin/release tag`.

   ```bash
   git log v0.7.0..main --format=%B | grep -c '^BREAKING CHANGE: '
   gh pr view <the release PR> --json body --jq .body | sed -n '/BREAKING CHANGES/,/^### [A-Z]/p' | grep -c '^\* '
   ```

6. **It publishes itself.** From the tag `v1.0.0`:

   | Where            | What                                                                                      | By                                                   |
   | ---------------- | ----------------------------------------------------------------------------------------- | ---------------------------------------------------- |
   | GitHub release   | five binaries, their symbols, deb, rpm, zip, install scripts, manifests, SBOM, signatures | `release.yml`, after `rust-truth.yml` and `deep.yml` |
   | npm              | `@developerz.ai/ulsp` and its five platform packages                                      | `release.yml`, by trusted publishing                 |
   | GHCR             | `ulsp:v1.0.0` and `latest`, once the release is published                                 | `release.yml`                                        |
   | Scoop, winget    | the manifests, as release assets                                                          | `release.yml`                                        |
   | Homebrew         | the formula, once the tap exists                                                          | the tap itself, within two hours                     |
   | the MCP registry | the release's `server.json`, once npm has the version                                     | `mcp-registry.yml`, from `release.yml`               |

7. **Check what users get**, on a machine that never had it:

   ```bash
   curl -fsSL https://github.com/developerz-ai/universal-lsp/releases/latest/download/install.sh | sh
   ~/.local/bin/ulsp --version                       # 1.0.0
   npx -y @developerz.ai/ulsp@1 --version            # 1.0.0
   docker run --rm --entrypoint /ulsp ghcr.io/developerz-ai/ulsp --version
   ulsp update --check                               # from a 0.7 binary: offers 1.0.0
   ```

   A day later, from 1.1.0 on: `ulsp doctor` on a machine with an install by script says that it
   updated itself.

8. **Delete the pin** in another `chore:` PR, at once: until it is gone `release-please.yml` fails
   on every push to `main`.
9. **The owner's steps** below.

### Dry run

On the tree that will be tagged, with `engine/include/engine/version.h` unchanged against `HEAD`. Nothing here is committed or pushed.

```bash
# 1. Set the version, in the file a release PR sets it in.
sed -i 's/ULSP_VERSION_MAJOR [0-9]*/ULSP_VERSION_MAJOR 1/; s/ULSP_VERSION_MINOR [0-9]*/ULSP_VERSION_MINOR 0/; s/ULSP_VERSION_PATCH [0-9]*/ULSP_VERSION_PATCH 0/; s/ULSP_VERSION_STRING "[^"]*"/ULSP_VERSION_STRING "1.0.0"/' engine/include/engine/version.h
bun run scripts/release/version-check.ts --tag v1.0.0      # header and tag agree

# 2. Every suite that can know a version. graph-lite's cannot: it has its own.
heavy bin/dev test '^(engine|plugins|analysis)_'
build/dev/ulsp --version                                   # 1.0.0
bun test scripts/release scripts/readme.test.ts

# 3. The packages, made of the last release's binaries.
gh release download --dir tmp/dry/dist --pattern 'ulsp-*.tar.gz' --pattern SHA256SUMS
bun run scripts/release/npm.ts --version 1.0.0 --dist tmp/dry/dist --out tmp/dry/npm
bun run scripts/release/manifests.ts --version 1.0.0 --sums tmp/dry/dist/SHA256SUMS --out tmp/dry/manifests
grep -h '"version"' tmp/dry/npm/*/package.json tmp/dry/manifests/server.json   # 1.0.0 only

# 4. The binary itself, as release-build.yml's linux job builds and checks it.
heavy docker buildx build -f docker/release.Dockerfile --output type=local,dest=tmp/dry/out .
bun run scripts/release/version-check.ts --tag v1.0.0 --binary tmp/dry/out/ulsp
bun run scripts/grammar-smoke.ts tmp/dry/out/ulsp          # every plugin sample
bun run scripts/binary-smoke.ts tmp/dry/out/ulsp           # index, question, MCP
bun run scripts/lint/binary-size.ts --binary tmp/dry/out/ulsp

# 5. Set it back.
git checkout -- engine/include/engine/version.h
bun run scripts/lint/index.ts                              # version-sync agrees again
rm -rf tmp/dry
```

A suite that fails in step 2 has the old version written in it, or a golden that holds one: make
it read `ulsp::version_string()`. The `version-sync` guard, and so `bin/check`, is red while the
version is set, since release-please's manifest still has the old one: that is the guard working.

## The MCP registry

`mcp-registry.yml` publishes a release's `server.json` asset to the
[official registry](https://registry.modelcontextprotocol.io), logged in by GitHub OIDC: no token is
stored. `release.yml` calls it after `npm`, for a stable engine release. A red job holds back no
other channel; re-run it, or run it for any release that has the asset:

```bash
gh workflow run mcp-registry.yml -f tag=vX.Y.Z
```

A draft, or a release marked prerelease (a pulled one), is refused. A release pulled after it was
listed stays listed: the registry keeps what was published.

A version the registry already lists with the same entry succeeds. A published version cannot be
changed: a different entry for it fails. The entry names the npm package that our name runs, so it is
listed only as the release key signed it: `server.json` is in `SHA256SUMS` from 1.7.0 on, and an older
release is refused.

## What only the owner can do

Accounts, tokens and settings. None of it blocks a release; each says what is missing until it is
done.

1. **Homebrew.** Until then macOS users have the install script and npm. The tap is a repository of its own
   that fetches the formula from our latest release every hour, with the token GitHub gives each of its
   runs: no key is stored here or there, and none expires. It takes the formula only when it is, byte for
   byte, the one in the release's signed `SHA256SUMS`: a formula is a program that every `brew install`
   runs, so right sums in it are not enough. Releases before 1.7.0 did not sign theirs. All of it is
   [`packaging/homebrew/tap/`](../../packaging/homebrew/tap/README.md), tested here
   (`scripts/release/homebrew-tap.test.ts`):

   ```bash
   tap="$(mktemp -d)" && cp -r packaging/homebrew/tap/. "$tap" && cd "$tap"
   git init -b main && git add -A && git commit -m "Follow the releases of ulsp"
   gh repo create developerz-ai/homebrew-tap --public --source . --push --description "Homebrew formulae"
   gh workflow run follow.yml
   ```

   - Check it with `brew install developerz-ai/tap/ulsp`, then add the row to the tables in `README.md`,
     [distribution.md](distribution.md#channels) and `.github/release-notes/ulsp.md`.
   - **GitHub turns the schedule off after 60 days without a commit there**, so after two months without a
     release: `gh workflow enable follow.yml --repo developerz-ai/homebrew-tap`, and run it once.
   - Why not a formula in this repository, which `brew tap <name> <our URL>` reads as well: it has the sums
     of a release, so it changes after each one, and `main` takes no push. Somebody would have to merge a
     pull request for every version, and every user would clone all our history, 40 MB, to get one file.
2. **Immutable releases.** Until then an asset of a published release can be replaced by anyone
   with write access. Settings → General → Releases → "Enable release immutability", or
   `gh api -X PUT repos/developerz-ai/universal-lsp/immutable-releases`. It holds for releases
   published afterwards. `release.yml` attaches everything to the draft and publishes last, so it
   needs no change.
3. **winget.** Until then `winget install DeveloperzAI.ulsp` finds nothing. A pull request to
   `microsoft/winget-pkgs` with the release's three `DeveloperzAI.ulsp*.yaml` files under
   `manifests/d/DeveloperzAI/ulsp/1.0.0/`, or `wingetcreate submit <that directory>`. Once per
   version; its bot validates the installer.
4. **`CLAUDE.md`**'s status line, which only a person edits.
5. **The settings page** still matches: `bun run scripts/repo-settings.ts --check`.

## What a release run does

| Job                             | Does                                                                                                                                                                                                     | Token                      |
| ------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------------------------- |
| `tag`                           | refuses any ref but a release tag, then: tag == version in the tree. Every other job waits for it                                                                                                        | read                       |
| `verify`                        | waits for CI's required `Aggregate CI` on the tagged commit and those under it; at an engine tag also for the Rust ground truth and [the deep checks](#the-deep-checks) (`scripts/release/ci-passed.ts`) | read, `checks: read`       |
| `build`                         | `release-build.yml`, the ten jobs indented here                                                                                                                                                          | read                       |
| · `linux`                       | `linux-x64`, `linux-arm64`: `docker/release.Dockerfile`, each on its own CPU                                                                                                                             | read                       |
| · `native`                      | `darwin-arm64`, `darwin-x64`, `windows-x64`: `scripts/release/native-build.ts` on hosted runners ([off Linux](#off-linux))                                                                               | read                       |
| · `sbom`                        | CycloneDX from `third_party/manifest.json`                                                                                                                                                               | read                       |
| · `windows-zip`                 | `ulsp-windows-x64.zip` from the windows tarball's own tree (Scoop, winget, install.ps1 read zip)                                                                                                         | read                       |
| · `linux-packages`              | `.deb` and `.rpm` for amd64/arm64 with a pinned, checksum-verified nfpm                                                                                                                                  | read                       |
| · `installers`                  | `install.sh`, `install.ps1` as release assets                                                                                                                                                            | read                       |
| · `manifests`                   | `ulsp.rb`, `ulsp.json`, winget's three and `server.json`, from the templates of `packaging/` and the sums of the archives (`scripts/release/manifests.ts`)                                               | read                       |
| · `image`                       | the container image of the two Linux tarballs, on both CPUs, to a registry of its own ([The image](#the-image))                                                                                          | read                       |
| · `cost`                        | not at a tag: [what it costs to index](#the-rehearsal) with the linux-x64 binary, beside the last release's                                                                                              | read                       |
| · `install`                     | on each of the five systems, the files as a user installs them (`scripts/release/install-smoke.ts`)                                                                                                      | read                       |
| `macos`                         | the engine's whole suite on macOS ([off Linux](#off-linux)), from the objects of main's compiler cache                                                                                                   | read                       |
| `graph-lite`, `graph-lite-deep` | at a graph-lite tag alone: the library's archive, built from what is packed; its fuzzers and thread check ([the deep checks](#the-deep-checks))                                                          | read                       |
| `sign`                          | `SHA256SUMS`, its minisign signature (`ULSP_MINISIGN_KEY`), cosign keyless signature, GitHub build-provenance attestation                                                                                | `id-token`, `attestations` |
| `notes`                         | the release body: the version's changelog section, install/upgrade/verify text, the checksums table                                                                                                      | read                       |
| `publish`                       | re-checks the sums, fills the draft, publishes it (a prerelease or graph-lite release never takes "latest")                                                                                              | `contents: write`          |
| `npm-packages`, `npm`           | packs the npm packages; publishes them by trusted publishing in the `npm-publish` environment ([npm bootstrap](#npm-bootstrap))                                                                          | `id-token` (`npm` only)    |
| `mcp-registry`                  | publishes `server.json` to [the MCP registry](#the-mcp-registry), once `npm` is done (stable engine releases)                                                                                            | `id-token`                 |
| `image`                         | the same script as the rehearsal's, on the signed tarballs, to GHCR: `vX.Y.Z`, and `latest` for the newest release                                                                                       | `packages: write`          |
| `published`                     | gets the release from each public place on the five systems (`scripts/release/published.ts`); red: [a bad release](#a-bad-release)                                                                       | read                       |

Every build job runs `ulsp --version` on the binary it just built and compares it
with the tree's version, which `tag` compared with the tag, byte for byte, then parses every plugin sample with it and puts a few
questions to it (`scripts/binary-smoke.ts`). **Five targets or none:** `sign` refuses to continue
if any tarball is missing, so a target that fails to compile blocks the release
rather than shipping a partial one.

**Everything is built beside `verify`, and nothing leaves before it.** `sign` wants `success` of
each job a tag of its kind asks for (`verify`, `build` and `macos`; for graph-lite `verify`,
`graph-lite` and `graph-lite-deep`), and all that signs, writes or publishes waits for `sign`. So:

| What happens                         | Then                                                                                                      |
| ------------------------------------ | --------------------------------------------------------------------------------------------------------- |
| a ref that is no release tag         | `tag` fails in its first step; nothing else starts                                                        |
| a tag that does not name the version | the same, in its last step                                                                                |
| CI or the Rust ground truth is red   | `verify` fails; the builds go on for nothing, and the release stays a draft                               |
| that was a flake, green after re-run | `gh run rerun <id> --failed` runs `verify`, then goes on with the files the first attempt built           |
| a build fails, hangs or is cancelled | `sign` is skipped; the same command builds that one again                                                 |
| one job is run again after the end   | what follows it runs again too; `publish` refuses other files than the public ones and accepts those same |

**A red `verify` while the builds are green** is a failed run, not a finished one. Its page is red, with
`CI passed on what is tagged` the one red job, and says "Nothing is released" with the check, the commit
and the next command. The builds show green, and
everything from `Checksums, signature, provenance` on is grey, `skipped`. The release is still a draft:
`gh release view <tag> --json isDraft` says `true`. GitHub mails at most the account that started it, so
look: `gh run watch <id> --exit-status` ends with the run and fails with it. Then:

1. Open the run that is red: `Aggregate CI` of the commit that is named, or `Rust ground truth`.
2. A flake: `gh run rerun <that run> --failed`, and wait until it is green.
3. Wait until the release run is over, up to 25 minutes after `verify`: GitHub runs nothing again in a
   run that goes on, and one that is cancelled ends as `cancelled`, also with a red job in it, so it
   does not cancel itself. Then `gh run rerun <release run> --failed`. It asks for the verdict again and signs what is
   built already.
4. A defect: `gh release delete <tag> --yes` deletes the draft and leaves the tag. Fix it on `main`, and
   merge the next release PR.

### The rehearsal

The release preset (LTO, musl, a static CRT, a deployment target) is
compiled by no other lane, and a tag that does not build is a version nobody gets. So the build is
a workflow of its own, `release-build.yml`: `release.yml` calls it, and a pull request that changes
the recipe runs the very same jobs. Its `paths` are the files its steps name, the scripts that go into
the Linux image, the presets, the templates of the manifests, the CMake files that are the release's and
the Windows build's last check (`scripts/release-build.test.ts`
holds that list). Not a
required check, since a path filter leaves it absent elsewhere: read it before you merge.

A pull request rehearses each recipe once. A green run leaves a cache entry named after the content
of those files, and the next push that has the same ones builds none of it, whatever it changed in
the engine: a pull request that touches the engine alone rehearses nothing either. To run it again:
`gh workflow run release-build.yml --ref <branch>`, which never skips, nor does a release.

```bash
gh workflow run release-build.yml --ref main     # before the release PR, after a big change
```

It needs no secret and publishes nothing. It costs about 75 machine minutes, 20 to 25 on the
clock: the five builds took 66 on 2026-12-25, where those of 1.1.0 took 105.

**What the shipped binary costs** is counted there and nowhere else: every other check counts a build
with GCC and glibc. The job `cost` indexes our samples of each language (`tests/plugins/`) with the packaged
linux-x64 binary and with the last release's, under valgrind, and is red when a language takes more than
15 % and two million instructions more (`scripts/perf/release-cost.ts`): to start takes six to seven, which is most of
a small sample. The last release is the measure, so there is no number to pin: what one brings is what the next is
held to. From 1.6.0 to 1.7.0 no language with a sample of some size took more than 6 % more; the first rehearsal of
1.7, which was 42 % slower on Elixir's source and green everywhere, is 84 %
over on Elixir's samples. It adds about four machine minutes and none on the clock, beside `image` and `install`. Red and
worth it: say why in the release PR; nothing waits for that job but the mark that a recipe was rehearsed. At a
tag it does not run, for there it could mend nothing. Here:

```bash
gh run download <rehearsal> -n dist-linux-x64 -D tmp/dist && tar -xzf tmp/dist/ulsp-linux-x64.tar.gz -C tmp/dist
bun run scripts/perf/release-cost.ts tmp/dist/ulsp-linux-x64/bin/ulsp     # --against <binary>: than another one
```

**No cache, here or at the tag**, for anything that ships: not the compiler's, not the dependencies',
not Bun's. An entry is what an earlier run of main left, and a release cannot tell what that was.
It would save the builds little anyway: a fifth of the Linux one is the link, which no cache holds.
The `macos` suite ships nothing and starts from main's objects (`scripts/release-parity.test.ts`).

`install` runs on all five systems: `install.sh` or `install.ps1` from a local server over the
built files, then `ulsp update` out of what that installed to a published release, and on Linux
the `.deb` and `.rpm` in Debian 12 and AlmaLinux 8 with no network. GitHub's API answers a shared
address 60 times an hour; an update refused for that is a warning, not a failure.

**Not rehearsed:** the login to GHCR and what it may push; the rest of the image is
([below](#the-image)). Nor the update _to_ the new build from an older release. An installed `ulsp` reads
releases from GitHub alone and accepts nothing the release key has not signed, both compiled in, and
the key is not in a build. That path is `tests/engine/update/`, and
[step 7](#cutting-100) once the release is out. Neither are `sign`, `publish` and npm.

### Off Linux

The macOS and Windows builds are one script, `scripts/release/native-build.ts`:
configure and build `release-static`, stage the symbols (macOS: `.dSYM`, strip,
ad-hoc re-sign), then `ulsp --version` and the grammar smoke. Both macOS binaries are built on
arm64, where Apple's clang makes either and Rosetta runs it: 11 minutes for the Intel one, 30 on an
Intel runner. `lipo` says that it is one, and `install` runs it on an Intel Mac. `release-build.yml` runs it, and
`release.yml`'s `macos` job runs the whole engine suite there (`native-build.ts --macos-dev`)
before anything is signed. A failure in either leaves the release a draft: fix it on `main`
and merge the next release PR. No macOS runner to be had is the same stop: `sign` needs both, so
the job waits or fails and nothing is signed or published; `gh run rerun <id> --failed` goes on
from there.

Before that, a break shows where it is cheap to see. ci.yml's `portability` job builds and
tests Windows after every engine merge, and macOS after one that names code macOS runs
differently (`MACOS_SOURCES` in `scripts/lib/affected.ts`). The pull request ran both first,
on the suites that can differ there, for a diff that names that system's code, and builds
graph-lite standalone for a graph-lite change.

The Windows build has a precompiled header from 1.5.0 on, as the Linux ones do: 789 s and not 1,364,
on a runner. clang loses the copy constructor of an exception thrown in one there, and
`std::exception_ptr` then frees twice what it owns. `cmake/windows_pch_exceptions.hpp` names each such type, and
the build fails when an object that the linker made holds one without it, with its name
(`scripts/lib/windows-throws.ts`): add that name to the header.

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

A `graph-lite-v*` tag runs `tag` and `verify`, packages the library's sources and builds that
package as its users will (`scripts/release/graph-lite-archive.ts`), and goes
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

On Linux the linker asks for 1 MiB of stack a thread: musl by itself gives 128 KiB, and a walk over
nested code may take 256 KiB (`walk_limits.hpp`). No test on glibc sees that, so `package.ts` reads it
from the file that ships.

The oldest system each runs on is a promise ([stability.md](stability.md#platforms)). macOS's is
`CMAKE_OSX_DEPLOYMENT_TARGET` in the preset, so a newer runner cannot raise it unseen;
`scripts/release/platforms.test.ts` holds the page, the preset and `install.sh` together.

Build the Linux binary locally exactly as the release does:

```bash
docker build -f docker/release.Dockerfile -o out/amd64 .   # out/amd64/ulsp, ulsp.debug (arm64 on ARM)
mkdir -p out/root && mkdir -m 1777 out/root/cache          # where the image keeps its index
docker build -f docker/image.Dockerfile -t ulsp out && docker/smoke.sh ulsp
```

> **Verified:** every cell built and published for `v0.2.1` (2026-12-08); its
> release carries the linux, darwin and windows archives. A cell that fails on a
> tag fails loudly and nothing is published. Fix the build; do not drop the target.

### The profile

The compiler is told how `ulsp` runs: which branches are taken and which functions are hot. That is 15 to 20 %
less CPU for an index and a smaller binary ([measured](performance.md#measured-a-profile-for-the-compiler-2026-12-30)). The
counts are in `cmake/profiles/`, one file for each system ([why they are in the
tree](../architecture/decisions/0037-the-compilers-profile-is-in-the-tree.md)).

```bash
bin/dev profile-release          # half an hour; then: git add cmake/profiles
```

It pushes the checkout as it is, uncommitted changes too, and all of that is **public for good**, as with
`bin/dev remote`. A runner of each system builds a binary that counts (`-DULSP_PROFILE=generate`) and
gives it a day's work (`scripts/release/profile.ts`): seven projects of the corpus, this repository and our
samples of every language, each indexed, questioned, edited, synced, and served to an agent and to an
editor. It has to be the runners: a static function is known by the path of its file, and the compiler that
reads the counts has to be of the version that wrote them, or later. It writes over no profile that git
does not have as it is: `git add` yours first.

A system fails when a command of ulsp exits with an error or a tool answers with one, also when the counts
were written, when one does not end in five minutes, or all of them in fifteen. It then keeps the file it has, and `bin/dev
profile-release` is red. The run holds what was counted all the same, and the binary, which is most of the
time: `gh run download <id> -n unfinished-linux`, and on a machine of that system `bun run
scripts/release/profile.ts <the binary>` does the work again, in any checkout of that commit: what merges
the counts is the `llvm-profdata` of the compiler there, which has to be the version of the runner's. On
Linux and macOS `chmod +x` the binary first: an artifact keeps no modes.

**The whole profile, and not `llvm-profdata merge --sparse`.** That one is half as large and leaves out what
never ran, and the binary is then 5 % larger: only of a function with a count of zero does the compiler know
that it is cold. Those are compiled for size (`-mllvm -pgo-cold-func-opt=optsize`, an option of LLVM's own:
the configure stops where a compiler refuses it). Of a function that changed since, nothing is said
(`-mllvm -no-pgo-warn-mismatch`), and every other warning of LLVM's passes is an error as anywhere.

**When:** once for a release that changed hot code (parsing, extraction, resolving, the queries), and
when a build says that it fits badly. Not in each pull request: code that changed since is compiled as if
it had no profile, so an old one is less good and never wrong. What it costs: 4 MB of repository for good.

**Does it still fit?** Each release build compiles the 16 hottest files once more, to ask this compiler
for the hashes of their functions, and prints which share of the functions, and of all that was counted in
them, finds its counts (`scripts/release/profile-fit.ts`, about a minute). Under 90 % it warns, under 60 %
the build is red. Fifty commits after a profile was taken it was the same; another version of clang found
60 to 87 %; another path leaves less than half. The two CPUs of a system share a profile: on macOS it fits
99 % on arm64, where it is taken, and 87 % of the functions and 75 % of the counts on x64, which a new one
does not change. At a tag red means a version nobody gets, so rehearse.

**When it is red** it says what it compared, with the first name of each side where nothing is in common,
and for the hottest file how many functions got counts with the very options of the build. None there: the
fault is in what `cmake/ReleaseStatic.cmake` tells the compiler. Some: the profile is of other code or of
another path. The path is the one in `build.ninja`. On Windows `compile_commands.json` spells it another way.

| `-DULSP_PROFILE=`  | The binary                                                           |
| ------------------ | -------------------------------------------------------------------- |
| `use`, the default | has the profile of its system; without the file the configure is red |
| `generate`         | counts, and writes `LLVM_PROFILE_FILE` when it ends by itself        |
| `off`              | has none: gcc, or a system you try                                   |

A system whose compiler ships no profile runtime is taken out of `ULSP_PROFILED_SYSTEMS`
(`cmake/ReleaseStatic.cmake`) and of `profile.yml`, and is built without. All other presets have none.

## Release assets

| Asset                                                               | Content                                                                       |
| ------------------------------------------------------------------- | ----------------------------------------------------------------------------- |
| `ulsp-<target>.tar.gz`                                              | `ulsp-<target>/bin/ulsp`, `LICENSE`, `licenses/` (every shipped dependency's) |
| `ulsp-<target>-debug.tar.gz`                                        | the separate debug symbols for that exact binary                              |
| `ulsp.cdx.json`                                                     | CycloneDX 1.5 SBOM                                                            |
| `ulsp-windows-x64.zip`                                              | the same tree as the windows tarball, for Scoop, winget and `install.ps1`     |
| `ulsp_<ver>_{amd64,arm64}.deb`, `ulsp-<ver>-1.{x86_64,aarch64}.rpm` | `/usr/bin/ulsp`, built by nfpm from the release binary                        |
| `install.sh`, `install.ps1`                                         | the install scripts ([distribution.md](distribution.md))                      |
| `ulsp.rb`, `ulsp.json`, `DeveloperzAI.ulsp*.yaml`, `server.json`    | Homebrew, Scoop, winget and MCP registry manifests for this release           |
| `SHA256SUMS`                                                        | sha256 of every asset above                                                   |
| `SHA256SUMS.minisig`                                                | minisign signature by the key compiled into `ulsp` (`packaging/minisign.pub`) |
| `SHA256SUMS.sigstore.json`                                          | cosign bundle: signature, certificate, transparency-log entry                 |

The tarball layout is a contract (`scripts/release/package.ts` and its test):
`tar --strip-components=1` leaves `bin/ulsp`. `licenses/` comes from the build
tree that produced the binary (`--licenses <build>/licenses`, one notice per
`third_party/manifest.json` row, written at configure time from the fetched
archives): the packager refuses a tarball missing any row's notice.

## Install and verify

What users get is checked on all five systems at the end of each stable release of ulsp, and by hand with
`gh workflow run published.yml -f version=X.Y.Z`, or here with `bun run scripts/release/published.ts X.Y.Z`:
the install script, `ulsp update` out of 0.6.0, `npx` and `bunx`, and the image. All of them give the latest
release, so of an older one it says that and checks nothing. What it does by hand:

```bash
version=vX.Y.Z target=linux-x64        # or linux-arm64, darwin-arm64, darwin-x64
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
docker pull ghcr.io/developerz-ai/ulsp:vX.Y.Z
docker run --rm -i --network none -v "$PWD:/work:ro" -w /work ghcr.io/developerz-ai/ulsp:vX.Y.Z
```

`scratch` plus the static binary, for `linux/amd64` and `linux/arm64`. Without
arguments it is `ulsp serve --mcp --no-daemon`: MCP over stdio, the workspace is
the working directory, the process exits on stdin EOF. It needs no network, so
run it with `--network none`. It keeps its index in `/cache`, where any user may write, so it runs
under any `--user` who can read the repository, and with a root file system that is read-only:

```bash
docker run --rm -i --network none --user "$(id -u)" --cap-drop ALL --read-only --tmpfs /cache \
  -v "$PWD:/work:ro" -w /work ghcr.io/developerz-ai/ulsp:vX.Y.Z
```

Up to 1.4.0 another user than root got an error to each tool call, unless told
`-v <volume>:/cache -e XDG_CACHE_HOME=/cache` with a volume that is theirs.

There is no shell in the image; what stands after it
is a command line of ulsp's
([with a cache to keep](distribution.md#channels)). Up to 1.2.0 the whole of `serve` was the
entry point, and a command needs `--entrypoint /ulsp`, which works with every version:

```bash
docker run --rm ghcr.io/developerz-ai/ulsp:vX.Y.Z --version
docker run --rm --entrypoint /ulsp ghcr.io/developerz-ai/ulsp:vX.Y.Z --version
```

| Tag      | Means                     | Moves        |
| -------- | ------------------------- | ------------ |
| `vX.Y.Z` | a published release       | never        |
| `latest` | the newest stable release | at a release |

Pin `vX.Y.Z` or a digest. `latest` is a channel, not a version. Up to 1.2.0 an image also had the
tags `sha-<commit>` and `src-<hash>`; they stay where they are, and no new ones are made.

### How the image is made

- **Of the release's own binaries.** `docker/image.Dockerfile` copies `ulsp` out of the two Linux
  tarballs into `scratch`: nothing is compiled for it. Until 1.2.0 it was compiled a second time,
  16 to 30 minutes on two machines, to the same bytes.
- **By one script, `scripts/release/image.ts`.** It pushes the image under its digest alone, reads it
  back from the registry, compares the binary of each platform with the tarball's by SHA-256 and
  starts it (`docker/smoke.sh`, the network removed: `--version`, an MCP `initialize` and a `status`
  call, then `init` and `search` on a read-only checkout, also as a user it does not know). Only
  then does it get a name.
- **`vX.Y.Z` and `latest` follow the published release.** `release.yml`'s `image` job needs
  `publish`, so a release that stays a draft has neither. `latest` is the newest published stable
  release, never "this run's": run an old release's job again and it gets its version, and `latest`
  stays. A version that is there is compared and never made again. Of three `image` jobs at once
  GitHub cancels the one that waits: run it again (`gh run rerun <run> --failed`), or its release
  has no image.
- **Rehearsed on a pull request.** `release-build.yml` runs the script on both CPUs against a
  registry that lives as long as the job. The same on your machine, from any release:

  ```bash
  gh release download vX.Y.Z --dir tmp/dist --pattern 'ulsp-linux-*.tar.gz'
  docker run -d --rm --name registry -p 127.0.0.1:5000:5000 registry:3
  docker buildx create --name rehearsal --driver docker-container --driver-opt network=host
  BUILDX_BUILDER=rehearsal bun run scripts/release/image.ts --dist tmp/dist \
    --image localhost:5000/ulsp --version X.Y.Z --latest
  docker buildx rm rehearsal && docker rm -f registry
  ```

- **If it fails after the release is published**: `gh run rerun <id> --failed`. The release is out
  and complete without it.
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
- **The `npm-publish` environment**, admitting `v*` tags only:
  `bun run scripts/repo-settings.ts --create-npm-environment`. npm's Trusted
  Publisher names it, and the `npm` job is the only job that deploys to it.
- **The npm bootstrap, once** — [below](#npm-bootstrap).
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

It publishes the five platform packages, waits until the file of each can be had (minutes after npm
took it) and five minutes more, for the servers of npm in other parts of the world, and then the main
one, so nobody installs a `ulsp` without its program. Who still does by npx is not left with it: the
launcher takes such a copy out of the npx cache, and the next start gets a whole one.

1. `npm login` as a member of npm's `developerz.ai` organisation (a dot; GitHub's has a hyphen)
   with publish rights.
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
  "description": "ulsp: code intelligence for AI agents (MCP) and editors (LSP) in one static binary. Definitions, callers, call paths, and what a change breaks, in 53 languages. No language servers needed, no telemetry. Ships graph-lite, an embeddable graph library with a C ABI. Maintained by developerz.ai.",
  "homepage": "https://www.developerz.ai",
  "topics": [
    "ai-agents",
    "call-graph",
    "claude-code",
    "code-graph",
    "code-intelligence",
    "code-navigation",
    "code-search",
    "cpp",
    "developer-tools",
    "embedded-database",
    "graph-database",
    "impact-analysis",
    "language-server",
    "language-server-protocol",
    "lsp",
    "mcp",
    "mcp-server",
    "model-context-protocol",
    "static-analysis",
    "tree-sitter"
  ],
  "has_discussions": true,
  "allow_squash_merge": true,
  "squash_merge_commit_title": "PR_TITLE",
  "security": {
    "vulnerability_alerts": true,
    "automated_security_fixes": true,
    "private_vulnerability_reporting": true,
    "secret_scanning": true,
    "secret_scanning_push_protection": true,
    "code_scanning": ["actions", "javascript-typescript"]
  }
}
```

- `squash_merge_commit_title` is the one the release automation needs:
  `PR_TITLE` makes the checked PR title the commit subject. With GitHub's default
  (`COMMIT_OR_PR_TITLE`) a single-commit PR is merged under its commit's subject,
  which `pr-title.yml` never saw.
- `has_discussions`: questions and plugin show-and-tell belong there, not in
  issues; `.github/ISSUE_TEMPLATE/config.yml` links it.
- `security` is what GitHub does for a public repository for nothing. Alerts cover the packages of
  `bun.lock` and the bindings. **Two things they do not cover.** An action pinned by its hash, as
  each of ours is, brings no alert, only the weekly pull request of a newer version. And no database
  watches the C libraries of `third_party/manifest.json`: before a release, look at the advisories
  of those that read what others wrote, mbedTLS, zstd, tree-sitter and Lua.
- `code_scanning` is CodeQL's default setup. GitHub runs it on pull requests, on `main` and once a
  week, in no workflow of ours. It reads the workflows, which hold the signing key, and the scripts
  that run beside it. Not C++: sanitizers, fuzzing and clang-tidy read that, and each language is
  one more of the 20 jobs the organisation may run at once.

To apply:

```bash
gh repo edit developerz-ai/universal-lsp --description "<description>" --homepage "<homepage>" \
  --enable-discussions --enable-squash-merge --add-topic <topic>,<topic>
gh api -X PATCH repos/developerz-ai/universal-lsp -f squash_merge_commit_title=PR_TITLE
gh api -X PUT repos/developerz-ai/universal-lsp/vulnerability-alerts
gh api -X PUT repos/developerz-ai/universal-lsp/automated-security-fixes
gh api -X PATCH repos/developerz-ai/universal-lsp/code-scanning/default-setup \
  -f state=configured -f query_suite=default -f 'languages[]=actions' -f 'languages[]=javascript-typescript'
```

`--check` prints the command of each security setting that is off.

Labels the automation expects: `autorelease: pending` and `autorelease: tagged`
(created by release-please on its first run), and `type:perf` beside the existing
`type:feat`, `type:fix` and `type:docs` for `.github/release.yml`.
