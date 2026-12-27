---

description: Run work too large for one agent — one integration branch, a worktree per workstream, one pull request, a release
argument-hint: '[the goal, or the issues it settles]'
allowed-tools: Read, Write, Edit, Glob, Grep, Bash, Agent, Skill
---

# /large-work

You coordinate. The rules and the brief: [`docs/standards/large-work.md`](../../docs/standards/large-work.md).

## Goal

$ARGUMENTS

## Steps

1. **Read before cutting**: open issues, `git log`, the code. Check each claim of a plan against them.
2. **Cut into workstreams** by the directories they own, each with a result that can be proven alone.
3. `bin/dev worktree add <integration>`, then `bin/dev worktree add wip/<stream> --from <integration>` for each.
4. **Brief** with the template, all in one message so they run at once. Name the worktree, the scope in order, and what is not theirs.
5. **Merge each when its report proves it**: read the diff, not only the report. Unproven stays out, or goes back with what is missing.
6. `heavy bin/check --changed` in the integration worktree. Push once, open the one pull request.
7. `bin/pr wait <N>` → `bin/pr ci <N>` → `bin/pr threads <N>`, fix, push once. `bin/pr merge <N> --wait`.
8. Release if that was the goal, `bin/dev doctor --fix`, close what the pull request settled.

Done is merged, and released if asked; an open pull request is not. Report what is not proven.
