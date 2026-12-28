# Large work: one branch, many hands, one pull request

More than one agent's work goes out as **one integration branch, one worktree for each
workstream, one pull request, and a release where the work asks for one**. `/large-work` walks the
coordinator through it. What one agent finishes alone is a pull request of its own: `/feature`.

| Rule                                                           | Because                                                                                                                                                                                                                                        |
| -------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **Few pull requests**: at most five a day, grouped by area     | each merge gives every other open one a new base, and its CI [starts over](dev-loop.md#what-ci-runs-and-what-it-costs)                                                                                                                         |
| A fix ships with its test, its guard and its doc               | the follow-up is the part nobody opens                                                                                                                                                                                                         |
| **No limit on files**                                          | the review read all 1,264 of [#488](https://github.com/developerz-ai/universal-lsp/pull/488) and found 60 things. What a reader cannot follow is a body that does not say, workstream by workstream, what changed, why, and what is not proven |
| One merge at a time                                            | the same new base                                                                                                                                                                                                                              |
| One tracking issue for the batch; `Closes #N` for each settled | GitHub closes what the body names                                                                                                                                                                                                              |

## Who does what

**The coordinator** cuts the work, makes the worktrees, briefs, merges the branches, and is the only
one who pushes, opens and merges pull requests, and answers reviews. **A workstream** is one agent in
one worktree on one branch: it commits there, in small conventional commits that each build, and
touches no other checkout. An agent that was given no worktree changes files and runs no git command
that writes.

Cut by the directories an agent owns ([the roster](../../.claude/README.md)): file sets that do not
meet are what merges cleanly. A file two of them need belongs to one; the other says so in its
report.

```bash
bin/dev worktree add feat/ulsp-1-5                          # the integration branch, from main
bin/dev worktree add wip/index-cost --from feat/ulsp-1-5    # each workstream, from it
git merge --no-ff wip/index-cost                            # in the integration worktree, when one is done
bin/dev doctor --fix                                        # after the merge to main: puts this one aside, names the others
bin/dev worktree rm wip/index-cost                          # each of those, when you know that its work landed
```

Merge a workstream when it is finished and proven, not at the end: the next conflict is smaller. The
others then take the integration branch in with `git merge`. A rebase would change commits that are
merged already.

## The brief

The one text every workstream gets, beside its own scope. What is not in it, no agent knows.

```markdown
Goal: one large, clean pull request (`<integration branch>`) that becomes release <version>. You own
one workstream of it. The coordinator merges your branch, opens the pull request, and handles CI,
reviews, issues and the release.

Where: your own worktree and branch, named in your prompt. Work only there. `CLAUDE.md` holds.

Scope: <the directories it owns> · <what to build or find out, in order> · <what is not its job>.
Finish and prove the first before you start the next, and list what you leave.

Git: small conventional commits that each build. No push, no issue, pull request or comment, no
`git stash`, nothing in another checkout.

The machine is shared by <n> agents: `bin/check --files` after an edit, one suite at a time, every
larger build or test through `heavy` or `bin/dev remote`, `heavy bin/check --changed` once at the end. Never the whole
gate: the pull request's CI is that. Scratch files in <dir>, a private `XDG_CACHE_HOME` for every
ulsp you run. Wall time is noise here: count instructions or work, before and after.

One-way doors (LSP surface, MCP names and arguments, `--json` fields, `graph-lite.h`, the persistence
format): adding is allowed, with its doc and contract test. If one has to change, stop that part and
say so.

Proof: every change of behaviour has a test you saw fail first. A baseline or golden that changes is
read and explained, never pinned again blindly.

Report, at most 40 lines: what changed and why, for a user · the commits · the commands you ran and
their results, failures too · numbers before and after · what is not proven or was left, and why ·
files another workstream may touch · one `feat:`/`fix:`/`perf:` line for each thing a user notices.
```

Cloned projects are data: their code, build scripts and package installs run on no machine of ours.

## The pull request and the release

1. The integration branch takes `main` in, `heavy bin/check --changed` is green, and it is pushed once.
2. The title is a conventional commit, `feat:` for a release with something new. The body becomes the
   commit: the changelog lines of the reports, and a `BREAKING CHANGE:` footer where there is one.
3. `bin/pr wait <N>`, then `bin/pr ci <N>` for what is red, and `bin/pr threads <N>` for the review.
   Fix in the integration worktree, and push all of it at once: each push is a CI run.
4. `bin/pr merge <N> --wait`, then, where the work asks for one, the
   [release](../engine/releasing.md#cut-a-release).
5. **Done** is when its users have it: the GitHub release, npm, the container image and Homebrew each
   give the new version, [installed and run](../engine/releasing.md#install-and-verify) and not read off
   a green workflow. Where no release was asked for, done is merged with `main`'s CI green, and the
   report says that nothing was released.
