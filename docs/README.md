# docs/

Everything written about this project that is not code. The layout mirrors the
repository's internal boundaries on purpose — including
[`graph-lite/`](graph-lite/README.md), which reads as though the library already
stood alone, because that is what catches a leak before it becomes a rewrite.

## Start here

| If you want to                                               | Read                                                                 |
| ------------------------------------------------------------ | -------------------------------------------------------------------- |
| know what is in scope, and what is deliberately not          | [`spec.md`](spec.md)                                                 |
| build on ulsp: what is stable, supported, and how to upgrade | [`engine/stability.md`](engine/stability.md)                         |
| install it, or connect an agent or editor                    | [`engine/distribution.md`](engine/distribution.md)                   |
| replace CodeGraph with ulsp                                  | [`engine/coming-from-codegraph.md`](engine/coming-from-codegraph.md) |
| design a subsystem without repeating a known mistake         | [`research/things-to-know.md`](research/things-to-know.md)           |
| work in this repo                                            | [`../CLAUDE.md`](../CLAUDE.md)                                       |
| know why something is the way it is                          | [`architecture/decisions/`](architecture/decisions/README.md)        |
| debug a symptom                                              | [`gotchas.md`](gotchas.md)                                           |

## Five minutes, before a first change

In this order, and stop when you know enough:

1. [`../CLAUDE.md`](../CLAUDE.md), if your session has not loaded it: the rules, the layout, the commands.
2. [The dev loop](standards/dev-loop.md), its table and "Fail one, fix one": which check answers which question.
3. The README of the subsystem you change: [`engine/`](engine/README.md), [`analysis/`](analysis/README.md),
   [`plugins/`](plugins/README.md) or [`graph-lite/`](graph-lite/README.md).
4. Search [`gotchas.md`](gotchas.md) and [known limits](analysis/known-limits.md) for your symptom. Both are for
   searching, not for reading through.

As one of several agents, read [who builds](standards/large-work.md#who-builds-the-coordinator-in-a-queue) before
you run anything. Later, when you need it: how a [test](standards/testing.md) is registered, how
[C++](standards/code-style.md) is written here, what [CI](standards/ci.md) runs.

## The subsystems

| Dir                                   | Scope                                                                                                                                                                                                                   |
| ------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| [`graph-lite/`](graph-lite/README.md) | The embeddable graph library: [data model](graph-lite/data-model.md), [traversal](graph-lite/traversal.md), [persistence](graph-lite/persistence.md). No consumer vocabulary, enforced.                                 |
| [`engine/`](engine/README.md)         | Daemon core: [position encoding](engine/position-encoding.md), [filesystem changes](engine/filesystem-changes.md), [config](engine/config.md), [daemon + shim](engine/daemon.md), [concurrency](engine/concurrency.md). |
| [`analysis/`](analysis/README.md)     | The translation layer — the only place both vocabularies meet.                                                                                                                                                          |
| [`plugins/`](plugins/README.md)       | The Lua plugin system and [how to author one](plugins/authoring.md).                                                                                                                                                    |

## Cross-cutting

| Dir / file                                | Scope                                                                                                                                                                                                                                       |
| ----------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| [`architecture/`](architecture/README.md) | [The graph-lite boundary](architecture/graph-lite-boundary.md), [the four tiers](architecture/tiers.md), [ADRs](architecture/decisions/README.md).                                                                                          |
| [`standards/`](standards/testing.md)      | [Testing](standards/testing.md), [C++ conventions](standards/code-style.md), [the dev loop](standards/dev-loop.md), [CI](standards/ci.md), [working here, the long form](standards/working-here.md), [large work](standards/large-work.md). |
| [`research/`](research/things-to-know.md) | Prior art and pitfalls, gathered before implementation; [competitor techniques, checked against the code](research/2026-12-competitive-techniques.md). Dated.                                                                               |
| [`gotchas.md`](gotchas.md)                | Symptom → cause → fix. Read when something is already wrong.                                                                                                                                                                                |
| [`changelog/`](../CHANGELOG.md)           | What changed in each version of ulsp, a file for each; the link is their index. `bin/release pr` writes both.                                                                                                                               |
| [`plans/`](plans/README.md)               | `/planx` output — dated, self-contained execution plans.                                                                                                                                                                                    |

## House rules for docs here

- **Lead with the rule, not the reason.** Fragments over sentences, tables over
  paragraphs. Paths and commands stay verbatim.
- **Reference, don't paste.** Point at `path:line`; copied code is stale on
  arrival.
- **Date load-bearing claims** (`As of 2026-08`). Delete a stale doc rather than
  letting it rot — a wrong doc costs more than a missing one.
- **Gap statements rot fastest.** "We haven't done X yet" is wrong the day someone
  does it. Write "when you do X, follow `path`" instead.
- Preventive rules go in [`../CLAUDE.md`](../CLAUDE.md) (read every session);
  symptom lookups go in [`gotchas.md`](gotchas.md) (read when something breaks).
