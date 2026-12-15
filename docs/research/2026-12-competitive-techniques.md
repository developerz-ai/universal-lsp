# Competitive techniques: what to take, what we already have, what does not fit

**As of 2026-12-14**, against the working tree on `main` at `a08983f` (with
uncommitted work in `engine/src/index/structural.cpp`, `engine/src/mcp/tools/`
and `engine/src/index/paths.cpp` — rows that touch those say so).

How comparable tools parse, extract, resolve and serve code intelligence, and
which of their tricks this engine should adopt. Complements the landscape table
in [plan 101 research](../plans/2026/12/07/101-finish-engine-replace-codegraph/research.md)
(one best idea per project); this file goes one level down, to mechanisms, and
checks each against the code.

**Reading the evidence columns.** "Fetched" means the source was read on
2026-12-14 and the claim is on that page. A dagger (†) marks a link given from
memory, not re-read this session — verify before relying on it. "Verified"
means a grep or a read of the named file in this checkout, not an assumption.
Gains marked _est._ are estimates; nothing here was built or benchmarked.

## 1. Headline

Most of what these tools are known for is **already in the tree**. Of 52
techniques checked, 30 are shipped, 10 do not fit, and 12 are open or deferred. The open ones
are small. The largest single finding is a negative one: **slice 10's P2
(stack-graphs partial paths) should not be built** — the problems partial paths
solve are already solved here by other means, and the library was archived by
its owner (§3).

## 2. Ranked: what to adopt

Ranked by gain over cost. Cost: S ≤ 1 PR of ~200 lines, M = one PR with design
review, L = a slice.

| #   | Trick                                                                                                                                                                                                        | From                                     | Target (paths verified)                                                                                                                                    | Gain                                                                                                                                                                                              | Cost | Doctrine                                                                                                           |
| --- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | ---------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---- | ------------------------------------------------------------------------------------------------------------------ |
| 1   | **Literal prefilter before parsing.** A pattern's non-metavariable leaf texts must all occur in a file's bytes for it to match; test with a byte search, parse only the survivors.                           | semgrep                                  | `engine/src/index/structural.{hpp,cpp}` (expose the literals), `engine/src/mcp/tools/structural_search.cpp`, `engine/src/cli/verbs_sg.cpp`                 | Skips the parse for most files on a selective pattern. Parse dominates the per-file cost, so _est._ 5–50× on `structural_search`, and fewer `partial` answers at the deadline.                    | S    | None. Sound: leaf text already "must match exactly" (`structural.hpp:9`).                                          |
| 2   | **One parse per file for a pattern and its rules.** Run the main query and every rule query over the same tree.                                                                                              | ast-grep (single traversal)              | `engine/src/index/structural.cpp` (`StructuralRules::find`, `StructuralPattern::find`)                                                                     | Up to 5 parses per file become 1 when all four rules are set.                                                                                                                                     | S    | None.                                                                                                              |
| 3   | **Close P2 partial paths as not built**, with a written trip condition.                                                                                                                                      | stack-graphs (negative result)           | ADR under `docs/architecture/decisions/`; `docs/plans/2026/12/07/101-finish-engine-replace-codegraph/10-resolution-graph.md`; `status.yml` slice 10 `open` | Removes an L-sized open item from the critical slice; no behaviour changes. See §3.                                                                                                               | S    | None. It is the "do nothing" outcome.                                                                              |
| 4   | **Grammar lookahead for completion and syntax errors.** `ts_lookahead_iterator_*` lists the tokens valid in a parse state: offer only keywords valid at the cursor, and say "expected one of …" on an error. | tree-sitter API                          | `engine/src/lsp/assist.cpp` (`grammar_keywords`), `engine/src/lsp/diagnostics.cpp`                                                                         | Completion stops offering every keyword everywhere; a syntax diagnostic names what would fix it, which is what an agent needs after a bad edit.                                                   | S–M  | None. Spike first: the state to ask from at an `ERROR` node is not obvious (§5).                                   |
| 5   | **Pair a declaration with its definition** so a call that names both is one certain target, not a candidate pair.                                                                                            | Kythe `completedby`                      | `analysis/src/resolve/cpp_lookup.cpp`, `analysis/src/graph/vocabulary.cpp`, `docs/analysis/README.md:174`                                                  | C/C++ only. Fewer candidate edges on every header-declared function; `impact` and `relations` stop hedging on ordinary calls. Likely moves fmt's raw certain-edge precision (0.934) — unmeasured. | M    | **One-way door** if it adds an edge kind: tags are persisted fixed numbers. Design review before code (§5).        |
| 6   | **Renamed / moved pairing in the symbol diff.** A removed and an added symbol with the same body hash are one rename or move.                                                                                | GumTree, difftastic (identical subtrees) | `engine/src/index/symbol_diff.cpp`, `engine/src/mcp/tools/changes.cpp`                                                                                     | `changes_since` says "renamed a → b" instead of two unrelated lines. Uses `body_xxh3`, which is already stored.                                                                                   | S    | Report only. Do **not** carry the node id across a rename — that would reopen ADR 0009.                            |
| 7   | **Scan files in parallel** in structural search.                                                                                                                                                             | ast-grep, ripgrep                        | `engine/src/mcp/tools/structural_search.cpp`, `engine/src/core/thread_pool.cpp`                                                                            | Up to ×cores. Only after 1 and 2, and only if the deadline is still hit.                                                                                                                          | M    | None. Output order must stay deterministic; FIFO pools mean a wide scan delays other sessions (accepted v1 trade). |
| 8   | **Strictness levels and metavariable constraints.** `relaxed` / `signature` matching; a regex or kind constraint on `$X`.                                                                                    | ast-grep, semgrep `metavariable-regex`   | `engine/include/engine/mcp/tool_args.hpp`, `engine/src/index/structural.cpp`                                                                               | Patterns that today need a second tool call to filter. Demand is unmeasured.                                                                                                                      | M    | **One-way door**: MCP tool arguments. Wait for evals to show the gap.                                              |
| 9   | **Inline assertion fixtures** for plugin authors: an expected fact written as a comment under the token it is about.                                                                                         | Kythe verifier, `tree-sitter test`       | `tests/plugins/golden_test.cpp`                                                                                                                            | A fixture that reads as its own spec. Goldens already catch regressions, so the gain is authoring ergonomics only.                                                                                | M    | Tension with "one path": a second fixture format beside goldens. Defer (§6).                                       |
| 10  | **Builtin stub payload** for Tier 3: the standard library's declarations as data in the plugin.                                                                                                              | Sorbet payload, pyright + typeshed       | `plugins/<language>/` (a new `stubs/`), `analysis/src/types/rules.cpp`                                                                                     | Receiver types through `len()`, `Array.map`, … — unmeasured.                                                                                                                                      | L    | None, but binary size is gated and stub sources carry their own licences. Defer (§6).                              |

Items 1 and 2 are one PR. Item 3 is an ADR and two doc edits. Those three are
the whole recommendation for this milestone; 4–6 are worth a PR each when the
slice owners have room; 7–10 wait on the trip conditions in §6.

## 3. Decision: P2 partial paths

Recorded as [ADR 0019](../architecture/decisions/0019-no-partial-scope-paths.md) (Proposed).

**Recover the problem first.** Slice 10 lists
`resolve/partial_paths.{hpp,cpp}` — "stack-graphs-style file-local partial scope
paths … stitched at resolve time" — and `status.yml` carries "P2 partial paths
not started" as open. What would break if it stayed not started? Nothing
measurable. The four things stack graphs were built to deliver:

| Stack graphs delivers                                                                                                       | Source                                                                                                                                                                                           | Here, today                                                                                                                                                                                                         |
| --------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| File-incremental analysis: "for each source file, we create an isolated subgraph without any knowledge of … any other file" | [paper](https://arxiv.org/abs/2211.01224) (fetched)                                                                                                                                              | FileFacts per file, cached by content hash; a resolution records every name it consulted and only files that consulted a changed name resolve again (`analysis/src/resolve/invalidation.cpp`, `reverse_names.cpp`). |
| Zero configuration, no build step                                                                                           | [GitHub blog](https://github.blog/open-source/introducing-stack-graphs/) (fetched)                                                                                                               | Build files read as data, never a compiler (`resolve/project_config.cpp`).                                                                                                                                          |
| Cheap queries: partial paths precomputed per file and concatenated at query time, looked up by symbol-stack key             | [`stack_graphs::partial`](https://docs.rs/stack-graphs/latest/stack_graphs/partial/index.html), [`::stitching`](https://docs.rs/stack-graphs/latest/stack_graphs/stitching/index.html) (fetched) | Edges are resolved at settle and materialized; a query is a graph read (relations p99 5.66 ms, `status.yml` slice 13). There is no path search at query time to speed up.                                           |
| Bounded search: cycle and similar-path detection                                                                            | same                                                                                                                                                                                             | 32 candidates per reference, `over_cap` beyond; re-export chains ≤ 8; alias chains ≤ 16 (`resolve/cpp_declarations.cpp`).                                                                                           |

What partial paths would add is expressiveness for one shape: a member lookup
through a value whose scope is exported by another file, with no type
information. The measured misses are not that shape. The open items on slice 10
are C++ macros, receiver-blind member calls (#135, closed) and namespace-blind
type references (#136, closed) — none of which a scope graph resolves, because
none is a name-binding problem a syntactic graph can encode.

**Decision.** Do not build P2. Record it as an ADR (it supersedes a line in an
accepted slice plan, and rejected designs without a written reason return).

**Rejected alternatives.**

- _Build it as planned (TS/JS and Python first)._ Rejected: those two are
  already at 0.997 certain-edge precision (`tests/corpus/scip/baseline.json`);
  the cost is a second resolution path beside `lookup.cpp`, which the repo's
  "one path, replaced completely" rule forbids unless it replaces the first.
- _Replace `lookup.cpp` with a scope-graph engine._ Rejected: the graph
  construction rules per language were the part of stack-graphs that did not
  scale to contributors (plan research: "DSL too hard; abandoned"), and the
  repository was "archived by the owner on Sep 9, 2025"
  ([repo](https://github.com/github/stack-graphs), fetched). It would also
  throw away the C++ lookup (`cpp_lookup.cpp`), which follows the standard's
  order and has no scope-graph equivalent for overloads or ADL.
- _Leave it "not started" in `status.yml`._ Rejected: an open item with no owner
  and no trip condition blocks "every slice complete" forever.

**Trip condition to reopen.** `bin/qa scip` gains a miss taxonomy (bucket each
missed reference in `scripts/qa/scip-edges.ts` by syntactic shape), and one
bucket of the form "member access through a re-exported or returned scope, no
receiver type available" holds ≥ 20% of a deep language's misses. Until the
taxonomy exists, nobody can say P2 would move a number.

## 4. What we already do (verified in code)

| Technique                                                                              | Known from                                                                                                                                                                                                                                                                                                                                           | Where it is here                                                                                                                                                           |
| -------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Per-file index computable from one file alone; merge into a global table               | IntelliJ stubs, Sorbet ([three architectures](https://rust-analyzer.github.io/blog/2020/07/20/three-architectures-for-responsive-ide.html), fetched)                                                                                                                                                                                                 | FileFacts (`analysis/src/extract/file_facts.cpp`), facts cache by content hash (`facts_cache.cpp`)                                                                         |
| Early cutoff: an edit that leaves a file's surface unchanged invalidates no other file | salsa ([durable incrementality](https://rust-analyzer.github.io/blog/2023/07/24/durable-incrementality.html), fetched); rust-analyzer ItemTree ("typing inside a function's body never invalidates global derived data", [architecture](https://github.com/rust-lang/rust-analyzer/blob/master/docs/book/src/contributing/architecture.md), fetched) | `FileSurface` compared before and after (`analysis/src/resolve/invalidation.hpp`); whitespace-only saves short-circuit (`shifted_facts.hpp`)                               |
| Dependency tracking: recompute only what read the changed input                        | salsa; gopls "fine-grained invalidation" ([blog](https://go.dev/blog/gopls-scalability), fetched)                                                                                                                                                                                                                                                    | Consulted names per resolution, `name → files` (`resolve/reverse_names.cpp`)                                                                                               |
| Position-independent ids                                                               | rust-analyzer; Glean symbol ids "survive definition moves" ([Meta](https://engineering.fb.com/2024/12/19/developer-tools/glean-open-source-code-indexing/), fetched)                                                                                                                                                                                 | Range-free symbol keys (ADR 0009, `extract/symbol_key.cpp`)                                                                                                                |
| Cancellation by revision                                                               | rust-analyzer (unwinding on a bumped revision)                                                                                                                                                                                                                                                                                                       | `FileGenerations::supersede` (`engine/src/core/cancel.cpp`); parse and query progress callbacks (`analysis/src/parse/parser_pool.cpp:75`, `query_runner.cpp:420`)          |
| Owner of derived facts; hide a unit and its facts go with it                           | Glean units and ownership ([incrementality](https://glean.software/docs/implementation/incrementality/), fetched)                                                                                                                                                                                                                                    | A file owns its out-edges; removal re-resolves owners in other files (`analysis/src/graph/materializer.cpp`)                                                               |
| Stacked immutable databases                                                            | Glean                                                                                                                                                                                                                                                                                                                                                | Worktree overlay over a base checkpoint, depth-capped (`engine/src/cache/overlay.cpp`)                                                                                     |
| Persistent per-unit cache so a restart is warm; memory not proportional to the repo    | gopls v0.12 ("average around 75%" less memory, fetched); clangd `*.idx` shards ([design](https://clangd.llvm.org/design/indexing), fetched)                                                                                                                                                                                                          | Checkpoints, zstd cold blocks, Merkle of hashes (`engine/src/cache/{checkpoint,cold_block,merkle}.cpp`)                                                                    |
| Layered index, freshest layer first                                                    | clangd `MergedIndex`                                                                                                                                                                                                                                                                                                                                 | Live index in memory, checkpoint and overlay base beneath (`engine/src/index/live_index.cpp`, `engine/src/cache/overlay.cpp`; the read order was not traced for this note) |
| Interned names; flat tables                                                            | Sorbet ([internals](https://github.com/sorbet/sorbet/blob/master/docs/internals.md), fetched)                                                                                                                                                                                                                                                        | `extract/interner.hpp`, SoA symbol table (`analysis/src/index/symbol_table.cpp`)                                                                                           |
| Type analysis only where asked                                                         | pyright: the checker runs "only on files that need full diagnostic output" ([internals](https://github.com/microsoft/pyright/blob/main/docs/internals.md), fetched)                                                                                                                                                                                  | Tier 3 inference per open view, on request (`engine/src/lsp/types.cpp`)                                                                                                    |
| Favour open files                                                                      | pyright; rust-analyzer                                                                                                                                                                                                                                                                                                                               | `set_interactive` supersedes background work (`engine/src/lsp/index_backend.cpp:156`)                                                                                      |
| Budgets that degrade to unknown                                                        | difftastic falls back to a line diff on parse errors ([tricky cases](https://difftastic.wilfred.me.uk/tricky_cases.html), fetched)                                                                                                                                                                                                                   | Solver budgets, Lua instruction caps, `over_cap` references, query match limits (`parser_pool.cpp:111`)                                                                    |
| Tags capture vocabulary, `@doc`, `#strip!`, `#select-adjacent!`                        | [tree-sitter code navigation](https://tree-sitter.github.io/tree-sitter/4-code-navigation.html) (fetched)                                                                                                                                                                                                                                            | `plugins/*/queries/tags.scm` (51 languages); both directives in `analysis/src/parse/query_runner.cpp:333-337`                                                              |
| `locals.scm`: `@local.scope` / `@local.definition`                                     | tree-sitter highlight, Helix, Neovim                                                                                                                                                                                                                                                                                                                 | `plugins/*/queries/locals.scm` (16 languages), `analysis/src/parse/locals.cpp`                                                                                             |
| Queries as the only language-specific layer; outline with context                      | Zed ([syntax-aware editing](https://zed.dev/blog/syntax-aware-editing), fetched)                                                                                                                                                                                                                                                                     | `outline.scm` in 52 plugins; semantic tokens from `highlights.scm` (`engine/src/lsp/highlight.cpp`)                                                                        |
| Injections, combined injections, included ranges                                       | Zed, Helix [tree-house](https://docs.rs/tree-house)†, ctags guest parsers ([optlib](https://docs.ctags.io/en/latest/optlib.html), fetched)                                                                                                                                                                                                           | `analysis/src/parse/injections.cpp` (`injection.combined` at line 31), 12 plugins                                                                                          |
| Query restricted to a byte range                                                       | Zed, Helix (viewport)                                                                                                                                                                                                                                                                                                                                | `ts_query_cursor_set_byte_range` for semantic-token ranges (`query_runner.cpp:421`, `engine/src/lsp/semantic_tokens.cpp`)                                                  |
| Periodic full reparse behind incremental parsing                                       | things-to-know §2                                                                                                                                                                                                                                                                                                                                    | `full_reparse_every` (`analysis/src/parse/interactive_tree.cpp`)                                                                                                           |
| Code-shaped patterns with metavariables, equal text for a repeated `$X`                | ast-grep ([core concepts](https://ast-grep.github.io/advanced/core-concepts.html), fetched), semgrep                                                                                                                                                                                                                                                 | Pattern → tree-sitter query, returned with the answer (`engine/src/index/structural.cpp`)                                                                                  |
| Relational rules: inside / has / not                                                   | ast-grep ([rule config](https://ast-grep.github.io/guide/rule-config.html), fetched)                                                                                                                                                                                                                                                                 | `StructuralRules` — **in the working tree, uncommitted**; `status.yml` slice 13 still says "without rules"                                                                 |
| Kind-indexed matching (`potential_kinds`, −40% in ast-grep)                            | [ast-grep optimisation post](https://ast-grep.github.io/blog/optimize-ast-grep.html) (fetched)                                                                                                                                                                                                                                                       | Implicit: the pattern is a tree-sitter query, whose matcher is already driven by node kind                                                                                 |
| Global symbol strings, role bits, `enclosing_range`                                    | [SCIP](https://github.com/sourcegraph/scip/blob/main/scip.proto) (fetched)                                                                                                                                                                                                                                                                           | Export and import (`engine/src/index/export.cpp:147-154`, `scip_import.cpp`); SCIP as ground truth in `bin/qa scip`                                                        |
| Cross-repository links by package identity                                             | Sourcegraph ([precise navigation](https://sourcegraph.com/docs/code-navigation/precise-code-navigation), fetched)                                                                                                                                                                                                                                    | Monikers across workspaces in one daemon (`engine/src/session/federation.cpp:129`)                                                                                         |
| Read / write / call as distinct reference kinds; scope on every tag                    | SCIP roles, Kythe `ref/call`, ctags roles and `{scope=}`                                                                                                                                                                                                                                                                                             | Edge kinds and `*_candidate` twins (`analysis/src/graph/vocabulary.cpp`)                                                                                                   |
| Trigram postings, fuzzy, ranking                                                       | zoekt, clangd dex                                                                                                                                                                                                                                                                                                                                    | `analysis/src/search/{trigram,fuzzy,bm25}.cpp`; front-coded prefix array (`prefix.cpp`)                                                                                    |
| Walk-with-restart ranking seeded from lexical hits                                     | aider repo map, codegraph                                                                                                                                                                                                                                                                                                                            | `engine/src/index/explore_rank.cpp:205`                                                                                                                                    |
| Signature hash and body hash per symbol                                                | Sorbet file hashes, TypeScript declaration signatures†                                                                                                                                                                                                                                                                                               | `sig_xxh3`, `body_xxh3` (`engine/src/index/symbol_diff.cpp:38`)                                                                                                            |
| Generated and minified files told apart                                                | SCIP `Generated` role, Kythe `generates`                                                                                                                                                                                                                                                                                                             | `looks_generated` (`engine/src/workspace/file_table.cpp:27`), `extract/skip_policy.cpp`                                                                                    |
| Honest provenance on every edge                                                        | graphify; Kythe `ref/call/direct` vs `implicit` ([schema](https://kythe.io/docs/schema/), fetched)                                                                                                                                                                                                                                                   | `resolved` / `name_unique` / `heuristic` / `synthesized` (ADR 0010)                                                                                                        |

## 5. Notes on the open items

**1 + 2, structural search.** Verified: `structural_search.cpp:47-72` walks
every indexed file of the language in one thread, reads it, and calls
`rules.find`; `StructuralPattern::find` parses the text itself
(`structural.cpp:234`), and `StructuralRules::find` calls `find` once per rule,
so each rule is another full parse of the same bytes. Semgrep's own account:
"a pattern calling `open` can only match files containing the string `open`"
and skipping the rest "significantly improves scan times"
([2022 post](https://semgrep.dev/blog/2022/static-analysis-speed), fetched; no
figure given). ast-grep measured 3.6 s → 0.98 s from walking the tree once for
all rules. Shape: `StructuralPattern` exposes the leaf texts it requires; the
callers test them with a byte search before parsing; `find` takes a parsed tree.
A pattern made only of metavariables has no literal and filters nothing — that
is correct, not a gap.

- _Rejected: prefilter from the index (files whose facts reference the name)._
  Zero I/O and tempting, but FileFacts hold captured references, not every
  identifier or string in the file. A file could match and be skipped: a wrong
  answer, not an unknown one.
- _Rejected for now: a per-file content trigram or Bloom signature_ (zoekt's
  idea applied to file bytes). It would skip the read as well as the parse, but
  costs cache bytes per file while Django sits at 0.451× source against its
  ceiling. Trip condition: structural search over the perf corpus still misses
  its deadline after 1, 2 and 7.

**4, lookahead.** Verified: `grammar_keywords` (`assist.cpp:316`) offers every
anonymous lower-case token of the grammar regardless of position, and
`diagnostics.cpp:46-54` reports `missing X` / `unexpected …` with no
expectation. The API exists in the pinned ABI (`ts_lookahead_iterator_new`,
`ts_language_next_state`; [api.h](https://github.com/tree-sitter/tree-sitter/blob/master/lib/include/tree_sitter/api.h),
fetched, ABI 15). Unknown until spiked: which state to query at an `ERROR` node
(things-to-know §2 already warns that error recovery is a black box). If the
spike cannot get a trustworthy state, ship completion only and leave the
diagnostic text alone — a wrong "expected" is worse than none.

**5, declaration and definition.** `docs/analysis/README.md:174`: "A header's
declaration and its source file's definition are two entries, so a call naming
them is a candidate pair." Kythe models this as one edge: a declaration is
`completedby` its definition, and nodes carry `complete: incomplete |
definition`. Two shapes, to be chosen in design review, not here:

- (a) a new edge kind between the two nodes, and resolution treats a set whose
  members are all linked that way as one certain target. A new persisted tag.
- (b) no new edge: the lookup collapses a declaration with a definition of the
  same qualified name and arity before counting candidates. No door, but the
  pairing is invisible to graph queries ("where is this declared").

Either way the pairing must be proved (same qualified name, same arity, one
definition) or stay a candidate pair. Not verified here: how much of fmt's
candidate volume this shape accounts for — measure before choosing.

**6, rename pairing.** `symbol_diff.cpp` keys rows by canonical key, so a
rename is one `removed` and one `added`. GumTree's first phase† and
difftastic's matching both start from identical subtrees; the equivalent here
is an equal `body_xxh3` between an unpaired removed and added symbol of the
same kind. Ambiguous pairs (two removed, same hash) stay unpaired.

## 6. Deferred, each with its trip condition

| Trick                                                                                                                | Why not now                                                                                                                                                          | Trip condition                                                                                              |
| -------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------- |
| 7 Parallel structural scan                                                                                           | 1 and 2 may be enough; a wide fan-out on a FIFO pool delays other sessions                                                                                           | `structural_search` returns `partial` on the perf corpus after 1 + 2                                        |
| 8 Strictness levels, metavariable constraints                                                                        | Tool arguments are a one-way door; no eval shows agents failing for lack of them; the rules surface is mid-flight in the working tree                                | Evals (`docs/engine/evals.md`) record a task where the agent needed a follow-up call only to filter matches |
| 9 Inline assertion fixtures                                                                                          | A second fixture format beside goldens; `bin/dev golden` already makes a change visible in the diff                                                                  | The first community plugin whose author cannot review a golden diff; then _replace_ goldens, not add beside |
| 10 Builtin stub payload                                                                                              | L cost, binary-size gate (`release.yml`), third-party licences; the receiver-precision gain against SCIP is not even recorded for TypeScript (`status.yml` slice 20) | Slice 20 records receiver precision and builtins are the largest miss bucket                                |
| Changed-range re-extraction (`ts_tree_get_changed_ranges`, as Zed re-runs injection queries only over edited ranges) | Verified unused. It helps only the `didChange` path; the primary client writes to disk and sends none. Hover p99 is 7.3 ms while indexing.                           | An editor replay shows re-extraction of an open file over its latency budget                                |
| Per-function summaries stitched across calls (semgrep taint)                                                         | A dataflow feature; nothing in spec §6 asks for it                                                                                                                   | A spec amendment that adds dataflow                                                                         |

## 7. Does not fit — and why

| Trick                                                                                          | Why it does not fit                                                                                                                                                                                                                                                           |
| ---------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **Partial paths / scope-graph engine** (stack-graphs)                                          | §3.                                                                                                                                                                                                                                                                           |
| **A general memoized query engine** (salsa red-green)                                          | rust-analyzer's own author calls it the choice for when the first two architectures are impossible, at the cost of "complexity, slower performance" (three architectures, fetched). Per-file facts plus consulted-name invalidation is the first architecture and works here. |
| **Durability levels** (salsa)                                                                  | Durability saves a _pull_ engine from re-validating the standard library's query subgraph on each edit (~300 ms in the post). Invalidation here is pushed from the changed name to its readers; nothing walks unchanged files, so there is nothing to skip.                   |
| **Ownership sets with `&&` / `\|\|`** (Glean)                                                  | Needed when a derived fact has several owners. Here every edge has one owner, its source file. Glean's page also records the unsolved case: derived facts in a base database keep stale ownership under a stacked one — a reason not to import the model.                     |
| **Regex-defined parsers** (ctags optlib, multi-table regex)                                    | A second parsing technology beside tree-sitter for languages that already have grammars (52 shipped against a target of 45). A language without a grammar degrades to no support, by design.                                                                                  |
| **Node-level structural diff by shortest path** (difftastic)                                   | Built for a human reading a diff; Dijkstra over pairs of tree positions is the tool's known cost (plan research: "slow"). Agents ask which symbols changed and how — the symbol diff answers that in hashes.                                                                  |
| **Answer from a nearby commit's index, positions translated** (Sourcegraph)                    | Solves an index that is expensive to rebuild. Here a save settles in ~21 ms p50 (Django); a stale file is refused rather than translated, which is the "unknown, never wrong" rule.                                                                                           |
| **Anchors as graph nodes** (Kythe: every reference site is a node with `loc/start`, `loc/end`) | Sites live in FileFacts and the symbol table, not in the graph. As nodes they would multiply graph size — the same cost that took Python parameters out of the symbol table (+40% live memory on Django, `docs/analysis/README.md`).                                          |
| **A fact schema and query language over the index** (Glean Angle, Kythe serving tables)        | "What NOT to build": no query language for graph-lite until usage says which queries matter. Exports (`ulsp index snapshot`, SCIP, SQLite, JSONL) cover ad hoc questions.                                                                                                     |
| **Remote / static prebuilt index** (clangd remote index, Sourcegraph auto-indexing)            | A network service at runtime. Doctrine.                                                                                                                                                                                                                                       |

None of the adopted or deferred items touches `graph-lite/`: every one lives in
`engine/` or `analysis/`. Item 5(a) adds a tag in the engine's own vocabulary
(`analysis/src/graph/vocabulary.cpp`), which graph-lite sees as an integer.

## 8. One-way doors named in this document

| Door                                            | Touched by | Note                                                                              |
| ----------------------------------------------- | ---------- | --------------------------------------------------------------------------------- |
| Persisted edge-kind tags                        | 5(a)       | Fixed numbers in the cache format. Choose (a) or (b) in review before any code.   |
| MCP tool arguments                              | 8          | `structural_search` gains fields; names cannot be taken back.                     |
| Node id scheme (ADR 0009)                       | 6          | Explicitly _not_ touched: a rename is paired in the report, the id still changes. |
| `graph-lite.h`, persistence format, LSP surface | none       | —                                                                                 |

## 9. Sources not reached

Stated so nobody assumes coverage that is not there.

- **Sorbet's fast path.** The mechanism (per-file definition hashes deciding
  fast vs slow path) is not on the pages fetched; Sorbet's own internals document says
  its LSP section is a placeholder. What was fetched:
  [making Sorbet more incremental](https://blog.jez.io/making-sorbet-more-incremental/)
  — delete a changed file's definitions and redefine them rather than diffing
  them, which took slow-path edits from 19% to 10%. The materializer here diffs
  by symbol key instead, to keep node ids; that is the better trade for a graph
  with stable ids and is not reopened.
- **Semgrep's rule prefilter internals.** Only the 2022 post's prose; no source
  read. The 2026 post on
  [file targeting](https://semgrep.dev/blog/2026/making-semgrep-rip-how-ripgrep-inspired-us-to-shave-hours-off-some-scans)
  appeared in search results and was not read.
- **difftastic's work limits** (`DFT_GRAPH_LIMIT`, `DFT_BYTE_LIMIT`). Not on the
  manual pages fetched; only the parse-error fallback is confirmed.
- **Helix tree-house internals, Zed's syntax map, clangd dex, salsa's
  cancellation chapter, GumTree.** Search results or memory only (†).
- **codegraph.** Not re-read; the plan research table (v1.6.7, 2026-12-07)
  stands, and its "output tricks worth keeping" row is implemented in slice 13.
- **universal-ctags** beyond optlib: nothing found that is not in the §4 or §7
  rows.
