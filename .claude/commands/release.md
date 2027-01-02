---

description: Release ulsp or graph-lite and prove that its users have it
argument-hint: '[ulsp | graph-lite]'
allowed-tools: Bash, Read, Grep
---

# /release

Everything here in detail, and what to do when a step fails: [`docs/engine/releasing.md`](../../docs/engine/releasing.md).
Nobody bumps a version, pushes a tag or edits the release PR: a wrong line in it is a PR title to fix.

1. **On `main`, before the PR is merged**, side by side, `gh workflow run <it> --ref main`: `deep.yml` (an hour; the
   release waits for a green one), `rust-truth.yml`, `release-build.yml`.
2. **After a change to extraction or resolving**: `bin/qa big --against <the last release>`, then `bin/qa sweep` with
   the same flag: each rename that only one of the two can do, and each line that only one wrote. Read each
   `lost.txt` and the `init` column; the published binary is built otherwise, so confirm a slower one with both built
   alike. Compare the certain edges of a large project by name and file: every suite was green on a change that made
   998 right ones of VS Code guesses.
3. **`bin/release pr`** opens the release PR as your own account; run it again after every other merge. Read its
   diff: version files, manifest, changelog, nothing else. `bin/pr merge <N> --wait`.
4. **`git pull`, then `bin/release tag`**: the tag, the draft and its runs. After a failure run it again: it goes on
   from there. Both take `--dry-run`. Then follow `release.yml` at the tag to its end, `gh run list --workflow
   release.yml -L 3`: a draft that stays one is a failed run, and nothing is public yet.
5. **Verify as its users do.** ulsp, each installed into an empty directory and run: the install script, npm
   (`npx -y @developerz.ai/ulsp@<version> --version`; some minutes behind its job), the container image, Homebrew.
   Then `ulsp update` from the version before, and one question to the new one. graph-lite is its source archive and
   nothing else: download it, `sha256sum -c SHA256SUMS`, build it where nothing of this repository is.

**Done** is the new version printed by each. A bad release can be [pulled](../../docs/engine/releasing.md#a-bad-release)
for 24 hours, before anybody's automatic update takes it.
