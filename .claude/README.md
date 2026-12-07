# .claude/

Agent configuration for this repo. Everything here is read by an agent, so every
file pays its token cost on activation — keep them short.

| Path                | Is                                                          | Triggered by                       |
| ------------------- | ----------------------------------------------------------- | ---------------------------------- |
| `settings.json`     | permissions (no hooks — formatting is `bin/fmt` + the gate) | the harness                        |
| `commands/*.md`     | canned workflows                                            | `/name` typed by the user          |
| `agents/*.md`       | subsystem specialists                                       | delegation from the main agent     |
| `skills/*/SKILL.md` | domain expertise packages                                   | the agent matching the description |

## Budgets

`SKILL.md` < 80 lines · agent < 50 · command < 30 (`/planx` and `/feature` are the
justified exceptions). Compress prose; never compress a command, path, or version.

## The roster

One subagent per subsystem, named after the directory it owns. Delegation is then
unambiguous — a path maps to exactly one owner — and the file sets are disjoint by
construction, which is what makes parallel work safe in one checkout.

| Agent            | Owns                                          |
| ---------------- | --------------------------------------------- |
| `architect`      | should this be built, and in what shape       |
| `graph-lite-dev` | `graph-lite/`, `tests/graph-lite/`            |
| `engine-dev`     | `engine/`, `daemon/`, `cli/`, `tests/engine/` |
| `analysis-dev`   | `analysis/`                                   |
| `plugins-dev`    | `plugins/`, `tests/plugins/`                  |
| `docs-dev`       | `docs/`, `README.md`                          |

## Rules every agent here inherits

- **Parallel work = one worktree per agent**, under `.claude/worktrees/` only, on its
  own branch; removed once merged (`bin/dev doctor --fix`). Never a sibling copy.
- **ccache is shared across worktrees** (`CCACHE_BASEDIR`), so a fresh worktree
  builds from cache in seconds — don't skip building to save time.
- **Scope gates to your change**: `bin/check --changed` in your worktree; full
  suites through `heavy`.
- **Agents commit on their branch; the coordinator pushes, opens and merges PRs.**
  Never `git stash` — one global stack, shared across worktrees.
