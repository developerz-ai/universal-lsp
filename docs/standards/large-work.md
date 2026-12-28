# Large work: one branch, many hands, one pull request

More than one agent's work goes out as **one integration branch, one worktree for each
workstream, one pull request, and a release where the work asks for one**. `/large-work` walks the
coordinator through it. What one agent finishes alone is a pull request of its own: `/feature`.

- **Few pull requests**: at most five a day, grouped by area. Each merge gives every other open one a new
  base, and its CI [starts over](ci.md). One merge at a time, for the same reason.
- **A fix ships with its test, its guard and its doc**: the follow-up is the part nobody opens.
- **No limit on files.** The review read all 1,264 of
  [#488](https://github.com/developerz-ai/universal-lsp/pull/488) and found 60 things. What a reader cannot
  follow is a body that does not say, workstream by workstream, what changed, why, and what is not proven.
- One tracking issue for the batch; `Closes #N` for each settled, which GitHub reads from the body.

## Who does what

**The coordinator** cuts the work, makes the worktrees, briefs, merges the branches, and is the only
one who builds, runs suites, pushes, opens and merges pull requests, and answers reviews. **A workstream**
is one agent in one worktree on one branch: it reads and writes code and commits it there, in small
conventional commits that each build, and touches no other checkout. An agent that was given no worktree
changes files and runs no git command that writes.

Cut by the directories an agent owns ([the roster](../../.claude/README.md)): file sets that do not
meet are what merges cleanly. A file two of them need belongs to one; the other says so in its
report.

```bash
bin/dev worktree add feat/ulsp-1-5                          # the integration branch, from main
bin/dev worktree add wip/index-cost --from feat/ulsp-1-5    # each workstream, from it
git merge --no-ff wip/index-cost     # in the integration worktree, when one is done
bin/dev doctor --fix                 # after the merge to main: puts this one aside, names the others
bin/dev worktree rm wip/index-cost   # each of those, when you know that its work landed
```

Merge a workstream when it is finished and proven, not at the end: the next conflict is smaller. The
others then take the integration branch in with `git merge`. A rebase would change commits that are
merged already.

## Who builds: the coordinator, in a queue

Ten agents that each build and test take the machine from all of them: on 2026-12-28 ten first builds at
once cost 64% of the CPU, no time measured meant anything, and every agent waited for its own. So a
workstream asks, and goes on writing.

1. It commits the failing test, then the change, so that both can be proven, and reads its own diff as a
   compiler would: a typo costs everybody a round.
2. It sends the coordinator a message, first line `PROVE <branch> <full sha>`, then the command or a short
   script, the preset, what it expects, and for a fix the sha of the commit with the test alone, which has
   to fail. Several things in one message. A measurement (instructions, SCIP, edges before and after) is
   asked for in the same way.
3. It does not wait: the next item. The result comes back as a message, a red one with its digest.

In a regex of suites (`bin/dev test '^(engine_mcp|engine_index)'`) each branch has to match a test. One that
matches none stops the run and is named: that is no broken tool, but a suite that nobody would have run.

The coordinator puts the requests in a file and runs `bin/dev prove <file>`
([how](dev-loop.md#sharing-a-machine-and-a-checkout)): each on a GitHub runner of its own, from its commit and
not from a checkout that is being written. What has to run here runs one at a time: builds and suites take
turns over all worktrees by themselves, and whoever waits says for whom.

## The brief

The one text every workstream gets, beside its own scope. What is not in it, no agent knows.

```markdown
Goal: one large, clean pull request (`<integration branch>`) that becomes release <version>. You own
one workstream of it. The coordinator merges your branch, opens the pull request, and handles CI,
reviews, issues and the release.

Where: your own worktree and branch, named in your prompt. Work only there. `CLAUDE.md` holds.

Scope: <the directories it owns> · <what to build or find out, in order> · <what is not its job>.
Finish the first before you start the next, and list what you leave. Decide yourself: nobody answers
questions, so take the best option and say why in the report.

Git: small conventional commits that each build. No push, no issue, pull request or comment, no
`git stash`, nothing in another checkout.

You read and write code; the coordinator builds and tests, one queue for all <n> streams.
Yours: reading, `bin/fmt` and `bin/check --files <paths>`, one script test (`bun test <file>`), small runs of
an installed ulsp. Not yours, not for one target either: `bin/dev build|test|asan|remote|profile`,
`bin/check --changed`, `bin/qa`, the whole `bun test scripts/`, docker.
To have something proven, commit it and send "<coordinator>" a message: `PROVE <branch> <full sha>`, then
the command, the preset, what you expect, and for a fix the sha of the commit with the test alone, which
has to fail. Go on without waiting; the result comes as a message.

Scratch files in <dir>, a private `XDG_CACHE_HOME` for every ulsp you run. Wall time is noise here: count
instructions or work, before and after.

One-way doors (LSP surface, MCP names and arguments, `--json` fields, `graph-lite.h`, the persistence
format): adding is allowed, with its doc and contract test. If one has to change, stop that part and
say so.

Proof: every change of behaviour has a test that was red without it. A baseline or golden that changes is
read and explained, never pinned again blindly.

Report, at most 40 lines: what changed and why, for a user · the commits · what was proven, how, and what
was red · numbers before and after · what is not proven or was left, and why · files another workstream may
touch · one `feat:`/`fix:`/`perf:` line for each thing a user notices.
```

Cloned projects are data: their code, build scripts and package installs run on no machine of ours.

## The pull request and the release

1. The integration branch takes `main` in, `heavy bin/check --changed` is green, and it is pushed once.
2. The title is a conventional commit, `feat:` for a release with something new. The body becomes the
   commit: the changelog lines of the reports, and a `BREAKING CHANGE:` footer where there is one.
3. `bin/pr wait <N>`, then `bin/pr ci <N>` for what is red, and `bin/pr threads <N>` for the review.
   Fix in the integration worktree, and push all of it at once: each push is a CI run.
4. `bin/pr merge <N> --wait`, then, where the work asks for one, `/release`.
5. **Done** is when its users have it: the GitHub release, npm, the container image and Homebrew each
   give the new version, [installed and run](../engine/releasing.md#install-and-verify) and not read off
   a green workflow. Where no release was asked for, done is merged with `main`'s CI green, and the
   report says that nothing was released.
