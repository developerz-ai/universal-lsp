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

Ten first builds at once took 64% of the CPU from all of them (2026-12-28), and no time measured meant
anything. So a workstream asks:

1. It commits the failing test, then the change, so that both can be proven, runs `bin/dev parse`, and reads its
   own diff as a compiler would: a typo costs everybody a round.
2. It ends its turn with its report, and in it a line for each thing to prove, with what it expects below:
   `PROVE <branch> <full sha> [--preset <p>] <command>`. For a fix a second one, `PROVE ! <branch> …`, of the commit
   with the test alone, which has to fail. A measurement (instructions, SCIP, edges before and after) is asked for in
   the same way.
3. The result comes back to it as a message, a red one with its digest, and it goes on from there.

In a regex of suites (`bin/dev test '^(engine_mcp|engine_index)'`) each branch has to match a test. One that
matches none stops the run and is named: that is no broken tool, but a suite that nobody would have run.

The coordinator puts those lines in a file as they are and runs `bin/dev prove <file>`
([how](dev-loop.md#sharing-a-machine-and-a-checkout)): each on a GitHub runner of its own, from its commit and
not from a checkout that is being written. What has to run here takes turns over all worktrees by itself.

A workstream that hangs is said to be running like any other: one stood two hours in one call. Look when it wrote
last, its commits or the file of its output. Stopped and sent a message, it goes on with all it knows.

**One checkout keeps a configured tree until the end**, best the integration worktree
(`cmake --preset dev && cmake --build build/dev --target ulsp_generated`): `bin/dev parse` and
`bin/dev tidy --files` in all the others take their flags from it.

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

An item whose cause you cannot show from the code is reported, not guessed at. One that is not true any more is a
result too: say what shows it.

Git: small conventional commits that each build. No push, no issue, pull request or comment, no
`git stash`, nothing in another checkout.

You read and write code; the coordinator builds and tests, one queue for all <n> streams.
Yours: reading, `bin/fmt`, `bin/check --files <paths>`, `bin/dev parse`, `bin/dev tidy --files <paths>`, one script
test (`bun test <file>`), small runs of an installed ulsp. Not yours, not for one target either:
`bin/dev build|test|asan|remote|profile`, `bin/check --changed`, `bin/qa`, the whole `bun test scripts/`, docker, cmake.
Commit the failing test first, then the change. When you are done, end your turn with the report, and in it for each
thing to be proven a line `PROVE <branch> <full sha> [--preset <p>] <command>` with what you expect below it; for a
fix also `PROVE ! <branch> <sha of the test alone> …`, which has to fail. The result comes back as a message.

Scratch files in <dir>; a private `XDG_CACHE_HOME`, `XDG_STATE_HOME` and `XDG_RUNTIME_DIR` (mode 700) for every ulsp you
run, and `timeout 60` in front of it: a call that hangs is one that nobody sees. Wall time is noise here: count
instructions or work, before and after.

One-way doors (LSP surface, MCP names and arguments, `--json` fields, `graph-lite.h`, the persistence
format): adding is allowed, with its doc and contract test. If one has to change, stop that part and
say so.

Proof: every change of behaviour has a test that was red without it. A baseline or golden that changes is
read and explained, never pinned again blindly.

Report, at most 40 lines: what changed and why, for a user · the commits · the PROVE lines · numbers before
and after · what is not proven or was left, and why · files another workstream may touch · one `feat:`/`fix:`/`perf:` line for each thing
a user notices.
```

Cloned projects are data: their code, build scripts and package installs run on no machine of ours.

## The pull request and the release

1. The integration branch takes `main` in, `heavy bin/check --changed` is green, and it is pushed once.
2. The title is a conventional commit, `feat:` for a release with something new. The body becomes the
   commit: the changelog lines of the reports, and a `BREAKING CHANGE:` footer where there is one.
3. `bin/pr wait <N>` ends with what is red and why, the open threads, and what the review said beside them.
   Fix in the integration worktree, and push all of it at once: each push is a CI run. The third finding in the
   same few lines says that their shape is wrong: write that part anew.
4. `gh workflow run ci.yml --ref <branch>` at the head that is approved, and wait for it: gcc and the whole
   suite on Windows, which else `main` alone runs. 1.6 was merged without, `main` was red, and its release
   waited for a second pull request.
5. `bin/pr merge <N> --wait`, then, where the work asks for one, `/release`.
6. **Done** is when its users have it: the GitHub release, npm, the container image and Homebrew each
   give the new version, [installed and run](../engine/releasing.md#install-and-verify) and not read off
   a green workflow. Where no release was asked for, done is merged with `main`'s CI green, and the
   report says that nothing was released.
