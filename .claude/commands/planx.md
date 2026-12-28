---

description: Write a multi-file execution plan to docs/plans/<YYYY>/<MM>/<DD>/<1NN>-<slug>/ for another agent to execute
argument-hint: '[what you want done]'
allowed-tools: Write, Read, Glob, Grep, Agent, Bash
---

# /planx

Plan only. **No implementation, no builds, no edits outside the plan dir.** Shapes and rules, `status.yml` too:
[`docs/plans/README.md`](../../docs/plans/README.md).

Goal: $ARGUMENTS

1. **Resolve the path.** `date +%Y/%m/%d` under `docs/plans/`; next = the highest `1NN-*` there + 1, else `101`.
   Slug kebab-case, ≤ 5 words.
2. **Explore read-only** (`Agent`, subagent_type=Explore, "very thorough"): the files to touch with `file:line`,
   which subsystem owns them, the existing tests and how they are registered (`ulsp_add_test`), and what
   [`things-to-know.md`](../../docs/research/things-to-know.md), [`gotchas.md`](../../docs/gotchas.md) or an ADR
   already says of this ground.
3. **Write `overview.md` plus one `<NN>-<aspect>.md` per separable area of work.** Split by area, not by chapter: the
   slice boundary is the file-set boundary an executor locks on. Slices are not PRs: they become the workstreams of
   one, [`docs/standards/large-work.md`](../../docs/standards/large-work.md).
4. **Write `status.yml`**, the one tracker: `created_by` from `git config user.name`, `worked_by: ""`.

Compact English, fragments, tables. Reference `file:line` and `Class::method`, never paste. Assume `CLAUDE.md`. If a
slice touches `graph-lite/`, say which vocabulary the executor may **not** use: that guard fires late otherwise.
