# 25 — Dev experience: fast, low-resource, little ceremony; `.claude/` cleanup

> Part of [overview.md](overview.md). Depends on: 07 (presets). Start day 1, in parallel.
> Owner agent: `engine-dev` (scripts) + `docs-dev` (agent config). Area: `bin/`, `scripts/`, `.claude/`, `.devcontainer/`, `CLAUDE.md`, `docs/standards/dev-loop.md`.

## Principle

The user asked for fast and efficient dev with little linting. So: **budgets, not
rituals**. Every check must earn its seconds. Keep the few guards that protect a
one-way door (graph-lite vocabulary, boundary, exports, file size, no-subprocess,
vendored licenses); everything else is a compiler warning, clang-tidy or review.

## Speed budgets (measured by `bin/dev doctor --timings`; regressions are bugs)

| Loop                                      | Budget                     | How                                                                                                                         |
| ----------------------------------------- | -------------------------- | --------------------------------------------------------------------------------------------------------------------------- |
| Edit one `.cpp` → rebuild + run its suite | ≤ 5 s                      | ccache, `dev-lite` preset, per-suite targets, `bin/dev test <regex>` builds only that target                                |
| `bin/check --files`                       | ≤ 3 s                      | Unchanged (format + guards on those files)                                                                                  |
| `bin/check --changed`                     | ≤ 30 s                     | Scoped build + tests + scoped ASan                                                                                          |
| Full `bin/check`                          | ≤ 3 min local, ≤ 5 min CI  | TSan/fuzz/corpus move to nightly (24)                                                                                       |
| Cold `bin/setup` → green build            | ≤ 10 min on 4 cores / 8 GB | Grammars compiled once into a cached object library; `dev-lite` default on boxes < 16 GB RAM (auto-detected by `bin/setup`) |

Low-resource rules: build jobs = `min(cores, RAM_GB / 2)` (C++ template-heavy TUs
use about 1.5 GB each); `heavy` wrapper honoured for full gates (user-global rule);
unity builds for `third_party/`; `-gsplit-dwarf` + `mold`/`lld` linker when present
(probed, not required).

## Fixes and removals

| Item                                                                                                                                   | Action                                                                                                                                                                                 |
| -------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Format hook (failed on clang-format 22)                                                                                                | **Done this session**: `hooks` removed from `.claude/settings.json`. Formatting stays `bin/fmt` + the gate                                                                             |
| Root cause                                                                                                                             | `scripts/format.ts:27` defaults to `clang-format`; probe `clang-format-18` on PATH first, then `CLANG_FORMAT`, then `clang-format` with a version check. A test covers the probe order |
| `bin/stop` (scorecard)                                                                                                                 | Stops a dev daemon + clears runtime sockets                                                                                                                                            |
| `bin/dev profile`, `bin/dev fuzz <target> [secs]`, `bin/dev bench [filter]`, `bin/dev corpus fetch`, `bin/dev golden` (update goldens) | Thin shims over `scripts/`                                                                                                                                                             |
| `.devcontainer/`                                                                                                                       | Uses the `ulsp-ci` image (24): one-click identical toolchain                                                                                                                           |
| `.env.example`                                                                                                                         | Lists `${SENTRY_*}` used by `.mcp.json` (scorecard)                                                                                                                                    |
| `.mcp.json`                                                                                                                            | Switch `codegraph` → `ulsp serve --mcp` once M3 ships (dogfood, 22)                                                                                                                    |
| Doc drift                                                                                                                              | `docs/standards/dev-loop.md` updated with the budgets table                                                                                                                            |

**Not added** (deliberately): function-length/complexity guards, gate ratchet,
agent-surface scan, extra lint scripts. Revisit only if a real defect recurs (then
"ship the guard with the fix").

## `.claude/` cleanup

| Item                             | Action                                                                                                                                                                  |
| -------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `settings.json`                  | Keep permissions (allow-list + deny force-push/stash), no hooks. If the user wants the file gone entirely, delete it; the deny rules then move to review discipline     |
| `agents/*.md`                    | Add the slice ownership from this plan; `analysis-dev` also owns `tests/analysis/` (new). Each ≤ 50 lines (`.claude/README.md` budget)                                  |
| `commands/`                      | Keep `check`, `feature`, `fix-ci`, `planx`. Add `/bug-sweep` (scorecard) only when there is code to sweep                                                               |
| `skills/build-and-test/SKILL.md` | Add the new presets (`dev-lite`, `tsan`, `fuzz`, `bench`) and the budgets                                                                                               |
| `CLAUDE.md`                      | Status line refresh; stack table adds vendored deps; the "one PR per slice" wording at `CLAUDE.md:218` reconciled with `docs/standards/pr-cadence.md` (requested there) |

## Done when

- `bin/dev doctor --timings` shows every budget met on a 4-core/8 GB box; the hook-free `.claude/` is documented in `.claude/README.md`.
