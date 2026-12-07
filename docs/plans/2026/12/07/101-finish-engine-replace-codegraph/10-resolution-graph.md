# 10 — Cross-file resolution + graph materialization (Tier 4)

> Part of [overview.md](overview.md). Depends on: 04, 09, 01 (ADRs 0009, 0010). Blocks: 11, 13, 15, 21.
> Owner agent: `analysis-dev`. Area: `analysis/src/resolve/`, `analysis/src/graph/`, `docs/analysis/`, `tests/analysis/`.

## Why

codegraph's weak spot: 40k lines of per-language name heuristics, wrong edges on
same-named symbols, quadratic blow-ups, and line-numbered ids that churn on every
edit (research.md §codegraph). We beat it with stable keys, declared rules, honest
confidence, and file-incremental updates.

## Files

| File                                | Job                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         |
| ----------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `graph/vocabulary.{hpp,cpp}`        | The code vocabulary → graph-lite tags: node kinds (file, module, namespace, class, struct, interface, trait, enum, enum_member, function, method, field, property, constant, variable, type_alias, route, test, doc_section) and edge kinds (contains, calls, calls_candidate, references, reads, writes, imports, exports, extends, implements, overrides, instantiates, type_of, returns, decorates, tests, mentions, co_changes). Interned once per graph. Provenance as a node/edge property: `resolved` / `name_unique` / `heuristic` / `synthesized`. |
| `graph/materializer.{hpp,cpp}`      | Diff old vs new FileFacts by symbol key; kept keys keep node id; build one graph-lite **batch** per file (04); file owns its out-edges; submitted to the workspace Strand.                                                                                                                                                                                                                                                                                                                                                                                  |
| `resolve/imports.{hpp,cpp}`         | P1 import resolution driven by plugin rule tables compiled to native structs: relative paths, `tsconfig` paths/baseUrl/project refs, `package.json` exports, Go `go.mod`, Python package roots + `__init__`, Rust `mod` tree + `use`, Java/Kotlin package dirs, Ruby Zeitwerk + `require`, C/C++ include paths from `compile_commands.json` **read as data** (never invoking a compiler).                                                                                                                                                                   |
| `resolve/qualified_names.{hpp,cpp}` | Workspace qualified-name table + per-module export tables.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  |
| `resolve/lookup.{hpp,cpp}`          | Order: local scope → imported names → same module → globally unique name. >1 candidate ⇒ `calls_candidate` edges (ADR 0010) with candidate count; capped at 32 candidates per ref (no O(K²)).                                                                                                                                                                                                                                                                                                                                                               |
| `resolve/reverse_names.{hpp,cpp}`   | `name_sid → files that reference it`; on add/remove of a definition, only those files re-resolve. Parked unresolved refs retried when a matching name appears.                                                                                                                                                                                                                                                                                                                                                                                              |
| `resolve/receivers.{hpp,cpp}`       | P1.5 cheap receiver typing: `self`/`this` methods, `x = new Foo()` / `Foo()` constructors, annotated params and fields — resolves `x.foo()` without Tier 3.                                                                                                                                                                                                                                                                                                                                                                                                 |
| `resolve/synthesize.{hpp,cpp}`      | Dynamic-dispatch edges, provenance `synthesized`: route string → handler (framework rules in plugins), event emit/listen by string literal, test → subject (naming + imports). Rule: half a bridged flow is worse than none — synthesize only full pairs.                                                                                                                                                                                                                                                                                                   |
| `resolve/partial_paths.{hpp,cpp}`   | P2 (later milestone): stack-graphs-style file-local partial scope paths from Tier 2 rules, stitched at resolve time; TS/JS and Python first.                                                                                                                                                                                                                                                                                                                                                                                                                |

## Tests

- Per-language resolution goldens (`tests/analysis/fixtures/<lang>/resolve/`): small
  multi-file projects + expected edge list with provenance.
- Edit stability: move a function, rename a sibling, add a file ⇒ unchanged node ids
  for untouched symbols; only dependents re-resolved (counter assertion).
- Same-name adversarial fixture (100 classes each with `run()`) ⇒ candidates capped,
  time linear.
- **Ground-truth accuracy** (the unclaimed benchmark from research.md): compare our
  def/ref edges against SCIP indexes produced offline (scip-typescript, scip-python,
  rust-analyzer scip) for pinned corpus repos; checked-in expected precision/recall
  per language; regression gate ±1 pt. SCIP files are test data only — never runtime.

## Done when

- P1 + P1.5 for the 11 deep languages; precision ≥ 0.95 on certain edges, recall
  reported per language in `docs/analysis/accuracy.md`.
- Single-file edit re-resolution touches only dependents (metric in `status`).
