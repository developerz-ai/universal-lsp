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

## Amendment, 2026-12-25

Does a guess with one candidate belong among the callers by default? In one Ruby repository all 11
of 5 methods were right, and `impact` had only counted them. Measured on rack (`bin/qa scip rack`,
against scip-ruby), of the guessed edges that SCIP can judge:

| guessed edges to                                             | judged | right | precision |
| ------------------------------------------------------------ | ------ | ----- | --------- |
| any definition                                               | 815    | 62    | 7.6%      |
| the only definition here that has the name                   | 191    | 35    | 18.3%     |
| that, and Ruby's core has a method of the name too           | 109    | 6     | 5.5%      |
| that, and Ruby's core has none                               | 82     | 29    | 35.4%     |
| the same, with those SCIP says nothing of read in the source | 82     | 77    | 94%       |

**No.** That a name has one definition in the repository says nothing of the libraries: `x.size` is
the `size` of a String far more often than that of the one class here which defines it. So guesses
stay a count beside a proven caller, whatever their number of candidates.

What tells them apart is the name. "Ruby's core" is every method `ObjectSpace` of Ruby 4.0 shows,
and the 5 wrong ones of the last row are `port`, `level=` and `rfc2822`, of its standard library.
39 of those 82 edges are three methods of one class (`get_header`); without them 38 of 43 are right.
A rule "one candidate, and no method of the language's own library has the name" could list them as
likely callers, still marked as guesses. It needs the names of that library from the plugin, which is
a key of the schema and a decision of its own, and a second repository to measure it on.

## Amendment, 2026-12-25: closed sets

`impact` of a C++ method with a `const` twin, of an overloaded TypeScript function and of an Elixir
one with two clauses said "0 dependents, +4 uncertain": each call has a candidate edge to every one
of them. Asked about them all it is no guess.

That holds only where the candidates are all that the reference can mean, and a candidate set is not
that by itself: a bare `Client` of a gem has two candidates when the repository opens
`Banks::Client` in two files. So the resolver says it (`Outcome::closed`), at the lookups that proved
the scope and could not choose: the names of one scope in a language whose nearest scope decides, the
members of a type whose bases are all known, the functions of one module, the parts of one path. Any
doubt after that opens the set again. The default is open.

- A candidate edge of a closed set is stored with the provenance `resolved` in place of
  `heuristic` (`graph::means_one_of`): the edge and the cache keep their layout. Every answer still
  prints `heuristic` for a candidate (`graph::told_provenance`).
- A question about a set of nodes, or a walk, takes such a use as certain once it has all of its
  candidates (`engine/index/whole_sets.hpp`), and says so: `(any of its N)`,
  `"proven_by": "every_candidate"`. Asked about one of them alone it stays a candidate.

Rejected: to count a set as proven whenever the question has every candidate. The measurement above
says why, and the gem's `Client` is the test (`ClosedSets`, `WholeSets`).

## Amendment, 2026-12-25: a place in the program is proof

`impact` of a central Rails model answered "0 proven, 101 uncertain": `Bank` was a guess as soon as
some module had an `Admin::Bank`, though no bare `Bank` outside of `Admin` is that one. A constant
in the one file where the autoloader looks for it is now `resolved`: the path is a declared rule, as
a `require` is. It takes that rule: one definition of the name and no such path stays what it was.
What Rails reads out of a name or a string (`has_many :bars`, `class_name:`) is an edge of its own
kind, `type_of`, and proven in a model alone. `synthesized` would have said that it is a convention,
and hidden it from every answer that counts what is proven; the convention is Rails' own code, and
the kind says that no constant is written there.
