# 09 — Parsing + per-file extraction (FileFacts)

> Part of [overview.md](overview.md). Depends on: 06, 07, 08. Blocks: 10, 11, 13, 15, 17–19.
> Owner agent: `analysis-dev`. Area: `analysis/include/analysis/`, `analysis/src/parse/`, `analysis/src/extract/`, new `tests/analysis/`.

## Why

`analysis/` is an empty INTERFACE target (`analysis/CMakeLists.txt`). This is where
tree-sitter output becomes code facts — the only place both vocabularies meet.

## Files

| File                                | Job                                                                                                                                                                                                                                                                                                                                                                                                                                                         |
| ----------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `parse/parser_pool.{hpp,cpp}`       | One `TSParser` + one `TSQueryCursor` per worker thread (`thread_local`, RAII handles from 07). Language switched per file. `ts_parser_parse_with_options` progress callback = cancellation seam (checks job `stop_token`).                                                                                                                                                                                                                                  |
| `parse/language_registry.{hpp,cpp}` | Detect by extension → shebang → modeline → config override. Grammar + compiled `TSQuery` objects per language, compiled once, shared read-only.                                                                                                                                                                                                                                                                                                             |
| `parse/query_runner.{hpp,cpp}`      | Runs `tags.scm` / `locals.scm` / plugin queries; implements `#strip!`, `#select-adjacent!`, `#set-adjacent!`, `#match?`, `#eq?`, `#any-of?`; `ts_query_cursor_set_match_limit`; `did_exceed_match_limit` ⇒ file flagged `partial`.                                                                                                                                                                                                                          |
| `parse/injections.{hpp,cpp}`        | Embedded languages (`injections.scm`): Vue/Svelte `<script>`, ERB Ruby, Markdown code fences, SQL in strings (opt-in per plugin). Ranges mapped back to host file offsets.                                                                                                                                                                                                                                                                                  |
| `extract/file_facts.{hpp,cpp}`      | Pure function `(bytes, plugin, grammar) → FileFacts`: defs (kind, name, qualified name, range, name range, signature span, doc-comment span, visibility, modifiers), refs (name, range, context: call/read/write/type/import/inherit/instantiate/decorate), imports (raw spec + bound names), string literals worth linking (routes, env vars, SQL table names — plugin-declared), test markers, outline tree. Arena-allocated scratch, compact SoA output. |
| `extract/symbol_key.{hpp,cpp}`      | ADR 0009 key: `path-id ⟂ qualified-name ⟂ kind ⟂ sibling-ordinal`, no range. Golden test that moving a function 40 lines keeps the key.                                                                                                                                                                                                                                                                                                                     |
| `extract/facts_cache.{hpp,cpp}`     | Key `(content xxh3-128, extractor version = engine ver ⊕ plugin hash ⊕ grammar version)`; persisted by 12 so resolution re-runs without reparsing.                                                                                                                                                                                                                                                                                                          |
| `extract/skip_policy.cpp`           | > 1 MiB or minified ⇒ file node only, `unparsed` flag, reason recorded (status lists counts).                                                                                                                                                                                                                                                                                                                                                               |

Interactive trees: retained only for open documents (sticky worker, `ts_tree_copy`
across threads); `didChange` incremental reparse + full reparse every 50 edits or on
save, debug builds diff incremental vs fresh (preventive rule in CLAUDE.md).

## Tests (`tests/analysis/`, prefix `analysis_`; add `tests/analysis/CMakeLists.txt` and wire in `tests/CMakeLists.txt`)

- Golden FileFacts per language from tiny fixtures (`tests/analysis/fixtures/<lang>/`),
  dumped as stable text (`*.facts.txt`), updated only with `bin/dev test --update-golden`
  (add the flag) and reviewed in the PR diff.
- Incremental vs fresh parse equality over a random edit script (property test).
- Cancellation: a 10 MB synthetic file aborts within 5 ms of `request_stop`.
- Match-limit: pathological query input flags `partial`, never hangs.
- Fuzz target `fuzz_extract` (bytes × language id) under ASan — no crash, bounded time.

## Done when

- FileFacts goldens for the 4 `dev-lite` languages green; breadth languages added in 19.
- Extraction throughput ≥ 5 MB/s/core for tags-only languages (bench in 23).
