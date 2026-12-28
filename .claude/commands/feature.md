---

description: Take one feature or fix from idea to merged and verified — explore, build, test, PR
argument-hint: '[what to build, or an issue number]'
allowed-tools: Read, Write, Edit, Glob, Grep, Bash, Agent, Skill
---

# /feature

One agent's work, one pull request. More than that is `/large-work`.
**Done means merged and verified**, not a green local check and not an open PR.

Goal: $ARGUMENTS

1. **Restate the goal in one line.** If two readings exist, take the one that serves the user best and say so.
2. **Distrust the paperwork.** Check a plan or a doc against the code and `git log` first. Say which claims you
   falsified and fix the doc in the same change.
3. **Explore** read-only, then write down the assertion that defines done.
4. **Test first.** Bug → reproducing test. Feature → that assertion. A new suite: the `build-and-test` skill.
5. **Build the smallest correct thing**, with its first real caller.
6. **Attack it** with CLAUDE.md's "See it before it happens". Search for siblings of every bug you meet.
7. **Verify by tier**: `/check`. Whether an agent is served by it: `/dogfood`.
8. **PR**: CLAUDE.md, "Pull requests". `bin/pr wait <N>` until CI and the review spoke, `bin/pr ci <N>` for what is
   red, `bin/pr threads <N>` for the review; fix it all, push once. `bin/pr merge <N> --wait`.

**Stop for** an irreversible action, a one-way door that has to change, or anything that would need a guard
disabled. Those are decisions, not steps.
