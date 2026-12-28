---

description: Run work too large for one agent — one integration branch, a worktree per workstream, one pull request, a release
argument-hint: '[the goal, or the issues it settles]'
allowed-tools: Read, Write, Edit, Glob, Grep, Bash, Agent, Skill
---

# /large-work

You coordinate. The rules, and the brief to copy: [`docs/standards/large-work.md`](../../docs/standards/large-work.md).

Goal: $ARGUMENTS

1. **Read before cutting**: open issues, `git log`, the code. Check each claim of a plan against them.
2. **Cut into workstreams** by the directories they own, each with a result that can be proven alone.
3. `bin/dev worktree add <integration>`, then `bin/dev worktree add wip/<stream> --from <integration>` for each.
4. **Brief** with the template, all in one message so they run at once. Name the worktree, the scope in order, and
   what is not theirs. They write code; **you alone build and test**.
5. **Prove what they ask for**: put the `PROVE` messages in a file, `bin/dev prove <file>` in the background, and send
   each its result, a red one with the digest. Here, only what no runner can do, one thing at a time.
6. **Merge each when it is proven**: read the diff, not only the report. Unproven stays out, or goes back with what is
   missing.
7. `heavy bin/check --changed` in the integration worktree. Push once, open the one pull request.
8. `bin/pr wait <N>` → `bin/pr ci <N>` → `bin/pr threads <N>`, fix, push once. `bin/pr merge <N> --wait`.
9. `bin/dev doctor --fix`, close what the pull request settled. Where the work asks for a release: `/release`.

**Done** is merged with `main`'s CI green, and released and verified where a release was asked for; else the report
says that nothing was released. Report what is not proven.
