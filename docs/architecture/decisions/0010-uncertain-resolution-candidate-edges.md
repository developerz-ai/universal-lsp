# 0010 — An uncertain resolution is a `*_candidate` edge, never a certain one

**Status:** Accepted
**Date:** 2026-12-07

## Context

- codegraph resolves by name heuristics: a 39.7k-line `name-matcher.ts`, ~103k
  unresolved vs ~103k resolved references on one index, repeated wrong-edge reports
  on same-named symbols, repeated O(K²) fixes
  ([research](../../plans/2026/12/07/101-finish-engine-replace-codegraph/research.md)).
- A wrong certain edge is worse than a missing one: an agent trusts "3 callers" and
  edits accordingly. graphify's `EXTRACTED` vs `INFERRED` tagging shows the
  distinction is cheap to carry.
- Resolution order is local scope → imported names → same module → globally unique
  name ([slice 10](../../plans/2026/12/07/101-finish-engine-replace-codegraph/10-resolution-graph.md)).
  Anything past "globally unique" is a guess.

## Decision

- More than one candidate target ⇒ one `<kind>_candidate` edge per candidate
  (`calls_candidate`, …), carrying the candidate count. Never a certain `calls` edge.
- Candidates are capped at **32 per reference**; past the cap the reference is
  recorded unresolved with its count. No O(K²) fan-out.
- Every node/edge carries provenance: `resolved` · `name_unique` · `heuristic` ·
  `synthesized`.
- Queries (MCP, CLI, LSP) **default to certain edges** and report the uncertain
  count alongside (`+K candidates`). Candidates are followed only on request, and listed
  without one where nothing is certain ([amendment](#amendment-2026-12-24)).
- Write tools refuse on candidates: `rename` with candidates > 0 refuses unless
  `allow_heuristic` is set, or `keep` lists them
  ([0028](0028-a-zero-is-checked-against-the-text.md)).
- Synthesized edges (route → handler, emit → listen) are created only as full
  pairs; half a bridged flow is not emitted.

## Consequences

- Certain-edge precision is measurable and gated: ≥ 0.95 vs SCIP ground truth per
  deep language ([0005](0005-language-tiers-deep-and-breadth.md)).
- Recall on certain edges is lower than a heuristic resolver's; the candidate count
  tells the agent where the gap is.
- Edge-kind vocabulary doubles for resolvable kinds; the cost is one interned tag
  per kind.

## Alternatives rejected

- **Best-guess certain edge (codegraph).** Produces confident wrong answers; the
  failure is invisible to the agent.
- **Drop ambiguous references.** Hides real dependents; impact analysis under-reports.
- **Confidence score (0–1) on one edge kind.** Callers must pick a threshold, every
  query differs, and goldens cannot pin a float. A separate kind is a clean filter.
- **Uncapped candidates.** 100 classes each with `run()` give 10⁴ edges per call
  site; that is the quadratic blow-up being replaced.

## Amendment, 2026-12-24

"0 callers, +3 uncertain (--allow-heuristic lists them)" was read as "nobody calls it": 5 of the
11 imperfect answers when ulsp was compared with codegraph. A symbol that no certain edge
reaches has its candidates listed under the zero, each marked with what it is short of proven
by, twenty in an answer (`indexer::guessed_uses`, `render::open_lines`). In every answer that
reports such a zero: `relations`, `impact`, `symbol`, `trace`. The zero stays a zero: the counts,
`callers`, the walk and the exit code are of certain edges, `allow_heuristic` still decides
whether a guess is followed, and beside one proven caller the guesses are a count.
