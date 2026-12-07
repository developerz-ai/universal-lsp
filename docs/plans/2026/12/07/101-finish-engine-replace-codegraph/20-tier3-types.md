# 20 — Tier 3: native type engine (first pass)

> Part of [overview.md](overview.md). Depends on: 10, 17, 18 (D1). Blocks: 15 L4.
> Owner agent: `analysis-dev`. Area: `analysis/src/types/`, `tests/analysis/types/`, `docs/architecture/tiers.md`.
> Read first: `docs/research/things-to-know.md` (occurs check, step budgets), `docs/architecture/tiers.md` (constraint provenance).

## Design

| Part           | Decision                                                                                                                                                                                                                                  |
| -------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Representation | Hash-consed type terms in a per-file arena; type variables are union-find nodes (path compression plus union by rank) with **levels** for let-generalization.                                                                             |
| Constraints    | Generated from plugin type rules (literals, calls, assignments, annotations, returns) plus Lua callbacks for irregular forms. Each constraint carries **provenance** (source range plus rule id) for explainable hovers and diagnostics.  |
| Solver         | Worklist unification with a **mandatory occurs check** (CLAUDE.md preventive rule) and a **step budget** per file (fail to unknown, never hang). Structural records/objects for TS/Lua; nominal classes with subtyping as bounded checks. |
| Scope          | First pass: Lua (tables as records) and TypeScript (annotations, inference for locals/returns, generics as unknown when bounded). Python with annotations next. Everything else stays at T2.                                              |
| Output         | Receiver types feed 10 (`x.foo()` resolution upgraded from candidate to certain), hover/inlay types (15 L4), and arity/unknown-member diagnostics **only when certain**.                                                                  |

## Tests

- Unit: occurs-check loop (`T = List<T>`) returns an error and does not hang; budget exhaustion gives unknown.
- Golden type dumps for fixtures; provenance chains printed.
- Property: solving is order-independent (shuffle constraints, same result).
- Fuzz `fuzz_types` (random constraint sets) under ASan with a time bound.

## Done when

- Lua and TS hovers show types on fixtures; the TS receiver-resolution precision gain is measured against SCIP ground truth (10) and recorded.
