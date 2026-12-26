# .claude/

Agent configuration for this repo. Everything here is read by an agent, so every
file pays its token cost on activation — keep them short. `CLAUDE.md` is loaded into every
session and subagent: nothing here repeats it.

| Path                | Is                                                          | Triggered by                       |
| ------------------- | ----------------------------------------------------------- | ---------------------------------- |
| `settings.json`     | permissions (no hooks — formatting is `bin/fmt` + the gate) | the harness                        |
| `commands/*.md`     | canned workflows                                            | `/name` typed by the user          |
| `agents/*.md`       | subsystem specialists                                       | delegation from the main agent     |
| `skills/*/SKILL.md` | domain expertise packages                                   | the agent matching the description |

| Command       | For                                                                      |
| ------------- | ------------------------------------------------------------------------ |
| `/feature`    | one agent's work, from idea to merged                                    |
| `/large-work` | more than that: one branch, a worktree per workstream, one PR, a release |
| `/planx`      | a plan another agent executes                                            |
| `/check`      | the right gate tier                                                      |
| `/fix-ci`     | a red job                                                                |

## Budgets

`SKILL.md` < 80 lines · agent < 50 · command < 30 (`/planx` and `/feature` < 50). Compress prose;
never compress a command, path, or version. `scripts/lint/agent-docs.ts` holds the budgets, and that
each frontmatter is YAML with what its reader needs.

## The roster

One subagent per subsystem, named after the directory it owns: a path maps to exactly one owner, and
the file sets are disjoint by construction, which is what makes parallel work merge.

| Agent            | Owns                                          |
| ---------------- | --------------------------------------------- |
| `architect`      | should this be built, and in what shape       |
| `graph-lite-dev` | `graph-lite/`, `tests/graph-lite/`            |
| `engine-dev`     | `engine/`, `daemon/`, `cli/`, `tests/engine/` |
| `analysis-dev`   | `analysis/`, `tests/analysis/`                |
| `plugins-dev`    | `plugins/`, `tests/plugins/`                  |
| `docs-dev`       | `docs/`, `README.md`                          |

`scripts/`, `bin/`, `.github/` and this directory are the main agent's. How several work at once, and
who may commit and push: [`docs/standards/large-work.md`](../docs/standards/large-work.md).
