---

description: Take one feature or fix from idea to merged and verified — explore, build, test, PR
argument-hint: '[what to build, or an issue number]'
allowed-tools: Read, Write, Edit, Glob, Grep, Bash, Agent, Skill
---

# /feature

One agent's work, one pull request. More than that is `/large-work`.
**Done means merged and verified**, not a green local check and not an open PR.

## Goal

$ARGUMENTS

## Steps

1. **Restate the goal in one line.** If two readings exist, take the one that serves
   the user best and say so; do not wait for an answer.
2. **Distrust the paperwork.** Check a plan or a doc against the code and `git log`
   first. State which claims you falsified and fix the doc in the same change.
3. **Explore** read-only, then write down the assertion that defines done.
4. **Test first.** Bug → reproducing test. Feature → that assertion. A new suite:
   the `build-and-test` skill.
5. **Build the smallest correct thing.** One primitive with its first real caller;
   no abstraction before a second consumer exists.
6. **Attack it** with the list in CLAUDE.md, "See it before it happens". Search for
   siblings of every bug you meet and fix the class.
7. **Verify by tier**: `/check`. Fail one, fix one.
8. **PR**: CLAUDE.md, "Pull requests". Then `bin/pr wait <N>`, `bin/pr ci <N>`,
   `bin/pr threads <N>`; fix and push once. `bin/pr merge <N> --wait`.

## Stop for

An irreversible action, a one-way door (CLAUDE.md, "One path, replaced completely"), or
anything that would need a guard disabled. Those are decisions, not steps.
