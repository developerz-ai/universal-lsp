# The four tiers

A language gets exactly the depth its plugin's rules describe. Never more, never
less, and **never as a function of what is installed on the machine** — that
independence is the product.

| Tier                | Capability                                                             | Engine machinery                                      | Plugin declares                                                                          |
| ------------------- | ---------------------------------------------------------------------- | ----------------------------------------------------- | ---------------------------------------------------------------------------------------- |
| 1 — `syntax`        | highlighting, folding, outline, bracket matching                       | tree-sitter                                           | grammar reference + query files                                                          |
| 2 — `structure`     | definition, references, rename, workspace symbols                      | native scope-resolution algorithm                     | which node types open scopes, bind names, are references (+ optional pure Lua callbacks) |
| 3 — `semantics`     | typed hover, arity and unknown-member diagnostics, semantic completion | native constraint generation + union-find unification | declarative type rules (+ callbacks for irregular constructs)                            |
| 4 — `relationships` | call graph, imports, impact radius, call paths                         | the `analysis` translation layer over graph-lite      | nothing extra — falls out of Tier 2/3 output                                             |

These four names are the only ones: the CLI, MCP, LSP and
[languages.md](../plugins/languages.md) use them, and 1.0 keeps them
([stability.md](../engine/stability.md)). `ulsp status` prints `syntax`, `structure` or
`semantics` per language; `relationships` is the graph, which every one of them feeds.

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

## Tier 3 today

The languages at tier `semantics` in [languages.md](../plugins/languages.md), each from its
plugin's `types` table (`plugins/<language>/plugin.lua`). The engine lives in
`analysis/src/types/` ([analysis README](../analysis/README.md#types-tier-3)):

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
- **A waiting constraint is retried when what it waits on changes** — a
  variable its terms reach, a class it searched and the member it looked for
  there, the end of the file — never on every solve. Each function solves
  once, so retrying them all made a file of N functions with reads that wait
  until the end cost N² steps; the wakeup keeps the old order, so the answers
  are the same (`TypesScaling`, `TypesWakeup` in `analysis_types_solver_test`).
- **Unknown absorbs.** A conflict (`x = 1; x = "s"`) makes the variables
  involved unknown, never one side; a value flowing into a declared slot never
  rewrites it (subtyping is a check, not an equation). Solving is
  order-independent for conflict-free constraint sets and never contradictory
  across orders otherwise (`analysis_types_solver_test`).
- **Output**: per-reference receiver types and per-definition types in
  FileFacts (`Refs::receiver_type`, `Defs::type`), which the resolver uses to
  upgrade `x.m()` from candidates to one certain edge; typed hover and inlay
  hints over LSP.

- **Generics**: a type parameter is a variable — a generic function's are
  generalized with it (`first([new Store()])` is `Store`), a generic class's
  are replaced by each use's type arguments (`Box<Store>.get()` is `Store`).
  A bounded parameter (`T extends Base`) is unknown: which subtype a use
  picks is not guessed. A member read through type arguments is decided last,
  when nothing else moves, so the member type it copies is complete.
- **Interfaces and object type aliases** are nominal types with members, like
  classes (`extends` lists every base); an alias of another type
  (`type AB = A | B`) is that type.
- **Members of types from other files** are a path the resolver follows:
  `repo.find().get()` with `Repo` imported types `get`'s receiver as
  `Repo find()`, and each hop is a certain lookup of the member and its
  `Defs::type` in the file declaring it — or the whole path is unknown. A
  name this file neither binds nor declares may be such a type:
  `Repo.create().find()` is the path `Repo create()`, unknown when the resolver
  finds no class `Repo`.
- **Library types** the plugin lists (`types.wrappers`) hand on an argument. The receiver in
  `maybe().unwrap().grade()` is the path `maybe() unwrap()`; `maybe` returns `Option<Row>`, and the
  resolver takes the `Row` out of that once it finds no `Option` in the workspace. What syntax
  takes out is a step too: `'?`, `'await`, `'for`, `'[]`, `'Some` for a pattern, `'|map` for the
  parameter of a function given to `map`, `'|map_or:2` where it is the second argument
  (`extract/type_hints.hpp`, `resolve/wrappers.cpp`).
- **Python with annotations**: parameters, returns, assignments, `list[T]`,
  `Optional[T]`, `A | None`; a class called is an instance, `self` is the
  instance; a decorated member is unknown (a decorator may make it anything),
  a name assigned two types is unknown.
- **Ruby, with nothing declared**: a method returns its last expression, and a
  local, an instance variable or a constant has a type when every value written
  to it agrees. A parameter, an attribute anyone may write, a redefined method
  and `self` in a module are unknown. `self` as a result is the object the
  method is called on, so `Child.build` is a `Child`. What is not looked for is
  in [authoring](../plugins/authoring.md): a subclass that overrides the method.
- **Diagnostics, only when certain**: a call passing a count the declaration
  cannot take (`strict_arity`: TypeScript, TSX, Python; not Lua, where a missing argument is nil),
  and a member a class and all its bases lack (`closed_classes`: TypeScript, TSX; a base from another
  file, an index signature or a decorated member silences it). None for a file
  with a syntax error. Published as warnings, `code` `type.arity` /
  `type.member`.

### Precision against SCIP ground truth

Resolution's certain edges are scored against scip-typescript's
reference → definition pairs (`scripts/fixtures/scip-truth.ts`), lifted to
edges (enclosing definition → definition), with and without the Tier 3 columns
(`tests/analysis/types/scip.hpp`; `analysis_types_precision <root> <list>
<truth.tsv>` for a checkout outside the repository).

| Corpus                                                      | Tier 2 precision   | Tier 3 precision   | Recall 2 → 3    | Edges Tier 3 added (SCIP-confirmed) |
| ----------------------------------------------------------- | ------------------ | ------------------ | --------------- | ----------------------------------- |
| `tests/analysis/types/projects/typescript` (gated in ctest) | 100% (22/22)       | 100% (32/32)       | 50% → 72.7%     | 10 (10)                             |
| `tests/analysis/types/projects/java` (gated in ctest)       | 100% (8/8)         | 100% (12/12)       | 47.1% → 70.6%   | 4 (4)                               |
| nestjs/nest v10.4.15 (`d0fb875e`), 1,778 files              | 93.64% (3884/4148) | 93.83% (4046/4312) | 28.55% → 29.74% | 164 (162)                           |

On nest, Tier 3 also turns 214 candidate edges and 20 unresolved references
into certain ones and 1,547 `heuristic` edges into `resolved`, losing no Tier 2
certain edge. The two added edges SCIP does not confirm are
`this.producer.connect()` / `.disconnect()` on `type Producer = Sender & {...}`:
correct, but scip-typescript emits no occurrence for a member of an
intersection type. The precision below 100% is Tier 2's (name-unique and
lexical guesses SCIP disagrees with), not the type engine's. Recall is low
because the graph has no edges for most of what SCIP indexes (locals,
parameters, external packages).
