# 0005 — Languages ship at two declared depths: deep (T2+T4) and breadth (T1+tags)

**Status:** Accepted
**Date:** 2026-12-07

> **Amended 2026-12-22** ([0024](0024-what-one-point-zero-promises.md)): the depth of a language is
> the tier its plugin reaches, spelled `syntax`, `structure` or `semantics` in every answer.
> `T1+tags` is `syntax`, `T2+T4` is `structure`, and a plugin with type rules is `semantics`. No
> depth is declared by hand. Below, the names as they were.

## Context

- Spec §12 names eleven launch languages and asks for Tier 1/2 breadth across all
  of them before Tier 3 depth (`docs/spec.md:161-165`).
- The agent fleet this engine replaces codegraph for uses more than eleven: TS/TSX
  dominant, plus Ruby+ERB, Rust, C/C++, Elixir, GDScript, Python, JS, SQL, Lua
  ([research](../../plans/2026/12/07/101-finish-engine-replace-codegraph/research.md)).
- codegraph ships ~31 grammars "full"; the closest rival claims 164 at shallow
  depth. Agents ask for Bash, GDScript, Elixir, Zig, Haskell, SQL, Protobuf.
- A deep language costs import rules, receiver rules, framework rules, goldens and
  SCIP-measured accuracy. A `tags.scm`-driven language costs one manifest row, a
  few queries and one golden fixture — no C++.
- Without a declared level, "supported" means nothing: an agent cannot tell
  "no edge exists" from "this language cannot produce the edge".

## Decision

Two declared depths, reported per language by `status`:

| Level       | Means                                                                                                                                                                                                                                                | Languages                                                                                                                                              |
| ----------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------ |
| **T2+T4**   | Tier 1 + Tier 2 scope/binding rules + P1/P1.5 resolution + Tier 4 edges. Certain-edge precision ≥ 0.95 vs SCIP ground truth. Tier 3 added incrementally per spec §12.                                                                                | Spec §12's eleven, plus Go, Elixir, C#, PHP (waves D1–D5, [slice 18](../../plans/2026/12/07/101-finish-engine-replace-codegraph/18-languages-deep.md)) |
| **T1+tags** | Highlights, folds, outline; defs/refs from `tags.scm`; P1 import resolution where the language has a file-path import form, name-unique resolution otherwise; uncertain edges are candidates ([0010](0010-uncertain-resolution-candidate-edges.md)). | ≥ 45 languages/formats, matrix in [slice 19](../../plans/2026/12/07/101-finish-engine-replace-codegraph/19-languages-breadth.md)                       |

- A language's level is data in the grammar registry, surfaced by MCP/CLI `status`
  and the generated `docs/plugins/languages.md`. Never claimed in prose alone.
- Promotion T1+tags → T2+T4 is a plugin change plus the slice-18 checklist; no
  engine change.

## Consequences

- Breadth is cheap and parallel (≤ 10 languages per PR); depth stays bounded to
  fifteen languages with measured accuracy.
- Agents can weigh an empty answer: `status` says whether the language could have
  produced the edge.
- Binary size grows per grammar; capped by the binary-size guard from
  [0011](0011-vendored-dependency-set.md) (start 100 MB, ratchet down).
- Spec §12's eleven remain the T3 priority list; the four additions are T2+T4 only
  until real usage asks for T3.

## Alternatives rejected

- **Only the spec's eleven.** Leaves Elixir, GDScript and SQL repos the engine must
  serve with no structure at all — a regression from codegraph.
- **Every grammar at T2+T4.** Per-language resolution rules are where codegraph's
  40k-line heuristic file came from; depth without measured accuracy produces wrong
  edges at scale.
- **Undeclared, best-effort depth.** An agent cannot distinguish "no callers" from
  "this language cannot find callers"; that ambiguity is the defect.
