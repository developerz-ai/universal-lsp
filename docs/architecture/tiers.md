# The four tiers

A language gets exactly the depth its plugin's rules describe. Never more, never
less, and **never as a function of what is installed on the machine** — that
independence is the product.

| Tier              | Capability                                         | Engine machinery                                      | Plugin declares                                                                          |
| ----------------- | -------------------------------------------------- | ----------------------------------------------------- | ---------------------------------------------------------------------------------------- |
| 1 — Syntax        | highlighting, folding, outline, bracket matching   | tree-sitter                                           | grammar reference + query files                                                          |
| 2 — Structure     | definition, references, rename, workspace symbols  | native scope-resolution algorithm                     | which node types open scopes, bind names, are references (+ optional pure Lua callbacks) |
| 3 — Semantics     | typed hover, type diagnostics, semantic completion | native constraint generation + union-find unification | declarative type rules (+ callbacks for irregular constructs)                            |
| 4 — Relationships | call graph, imports, impact radius, call paths     | the `analysis` translation layer over graph-lite      | nothing extra — falls out of Tier 2/3 output                                             |

## Rules that apply across tiers

- **Degrade to unknown, never to wrong.** A Tier 3 construct the rules do not
  cover yields "unknown type". A confidently wrong type is worse than no type: an
  agent will act on it.
- **Tier 1 is nearly free** for any language with an existing tree-sitter grammar.
  Tiers 1–2 across all eleven launch languages come before Tier 3 depth in any of
  them — navigation and structure are most of the value for both editors and
  agents.
- **Tier 4 is the reason agents care.** "What calls this, transitively" and "what
  breaks if I change this" are answered from a pre-computed graph rather than
  re-derived by a hundred file reads.
- **tree-sitter is not a diagnostic engine.** Its error recovery is effectively a
  black box, and `MISSING` nodes are hard to introspect. Use its error nodes for
  "something is wrong in this range" and nothing more; Tier 2/3 generate their own
  precise messages.

## Tier 3 is the risky one

It is the most novel subsystem in the project. Validate it end to end on one
simple, regular language before expanding — and design the constraint
representation to retain _why_ a constraint was generated, not just the final
substitution. That traceability is what turns "type mismatch" into "this call
requires X because of the earlier argument at line N", and retrofitting it later
is expensive.

## Tier 3 today (plan 101 slice 20)

TypeScript (built-in rules) and Lua (`plugins/lua/plugin.lua` `types`). The
engine lives in `analysis/src/types/` ([analysis README](../analysis/README.md#types-tier-3)):

- **Terms** are hash-consed in a per-file arena; type variables are union-find
  nodes with levels, so a `local function id(x) return x end` is generalized
  and `id(1)`, `id("s")` type independently.
- **Constraints** carry provenance (source span + rule), and a variable keeps
  the constraint that linked or bound it: a hover answers
  `number — because: binding at 3:7 ← literal at 3:11`.
- **The occurs check is mandatory**: `T = List<T>` is an `infinite` error, and
  every variable on the cycle becomes unknown. The solver walks explicit stacks,
  never the term's recursion.
- **A per-file step budget** (`kDefaultBudget`): exhausted means every type in
  the file is unknown, never a partial answer.
- **Unknown absorbs.** A conflict (`x = 1; x = "s"`) makes the variables
  involved unknown, never one side; a value flowing into a declared slot never
  rewrites it (subtyping is a check, not an equation). Solving is
  order-independent for conflict-free constraint sets and never contradictory
  across orders otherwise (`analysis_types_solver_test`).
- **Output**: per-reference receiver types and per-definition types in
  FileFacts (`Refs::receiver_type`, `Defs::type`), which the resolver uses to
  upgrade `x.m()` from candidates to one certain edge; typed hover and inlay
  hints over LSP.

Not yet: generics (unknown), interfaces' members, members of a type declared
in another file (a chain through an imported factory's method stays a
candidate set), type diagnostics.
