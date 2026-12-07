# analysis/

The translation layer. Turns tree-sitter output and a plugin's Tier 2/3 rules into
calls against graph-lite's generic API: a "symbol" becomes a node with a caller-
defined type tag, "calls" becomes a typed directed edge.

**This is the only place in the repository where both vocabularies may meet.**
Everything LSP-shaped stops here on the way down; everything graph-shaped stops
here on the way up. See
[`../architecture/graph-lite-boundary.md`](../architecture/graph-lite-boundary.md).

> Shipped: parsing and per-file extraction (FileFacts). The graph translation
> (resolution, materialization) is plan 101 slice 10.

## Dependencies

`ulsp_analysis` links `ulsp::engine` (the runtime core: errors, arena, hash,
cancellation) and the tree-sitter runtime + grammars. The direction is
engine → analysis → daemon/cli (`scripts/lib/affected.ts` `DEPENDENTS`); the
engine core never includes an analysis header. The engine core does not link
tree-sitter, so tree-sitter's owner aliases (`Handle<TSTree, ts_tree_delete>`, …)
live in `analysis/include/analysis/parse/ts_handles.hpp`, beside the library's
include, rather than in `engine/core/handles.hpp`.

## Layout

| Path                               | Job                                                                                                               |
| ---------------------------------- | ----------------------------------------------------------------------------------------------------------------- |
| `parse/parser_pool`                | One `TSParser` + `TSQueryCursor` per thread; the stop_token is checked in tree-sitter's progress callback         |
| `parse/language_registry`          | Language = grammar + `ExtractionRules`; detection (override → extension → shebang → modeline); lazy query compile |
| `parse/query_runner` · `locals`    | Predicates/directives tree-sitter leaves to the host; match limit ⇒ `partial`; `#is-not? local`                   |
| `parse/injections`                 | Embedded languages; guest trees parse the host text over included ranges, so offsets are host offsets             |
| `parse/interactive_tree`           | Open-document tree: incremental reparse, full reparse every 50 edits and on save, debug-build cross-check         |
| `extract/file_facts` · `collector` | `(bytes, language) → FileFacts`, struct-of-arrays, arena scratch                                                  |
| `extract/rules` · `builtin_rules*` | What a language adds to `tags.scm`; built-in today, built from Lua plugins later (same struct)                    |
| `extract/symbol_key`               | ADR 0009 key, no range; `#xxxxxx` handles                                                                         |
| `extract/facts_cache`              | `(content XXH3-128, extractor version)` → FileFacts, LRU                                                          |
| `extract/skip_policy`              | > 1 MiB, minified or binary ⇒ `unparsed` with a reason                                                            |

## Extraction rules

Extraction runs the grammar's `tags.scm`, then the language's `facts_query`, in
one capture vocabulary (documented in `extract/rules.hpp`): definitions,
references with a context (call, read, write, type, import, inherit,
instantiate, decorate), imports, test markers, plugin-declared string literals.
When both report the same definition, the rules' kind wins. Qualified names
come from the nesting of definition nodes, or an explicit `@qualifier` (Go
receivers, Rust `impl` types, C++ `Foo::`). Goldens:
`tests/analysis/fixtures/<language>/`, regenerated with `bin/dev golden`.

Known gaps, by design until the plugin layer: Go imports bind no name unless
aliased; doc comments are found only where `tags.scm` (or the rules) anchor them;
Vue/Svelte/ERB injections wait for their grammars.

## What it owns

| Concern            | Shape                                                                                        |
| ------------------ | -------------------------------------------------------------------------------------------- |
| Node type tags     | The vocabulary — `function`, `class`, `module`, `file` — defined here, opaque to the library |
| Edge type tags     | `calls`, `imports`, `defines`, `references`                                                  |
| Id mapping         | LSP identity (URI + range, or a stable symbol key) ↔ graph node id                           |
| Incremental update | A file changed → which nodes and edges are stale, and removing them without orphaning        |
| Query shaping      | Impact radius, call path, architecture overview — composed from traversals, exposed to MCP   |

## Rules

- **No LSP type crosses into a graph-lite call.** Translate at the seam; do not
  pass a struct through and let the library "just use the id field".
- **Id mapping is a one-way door.** Graph node ids persist; the scheme that
  produces them from source locations has to survive a file being renamed and a
  function moving down forty lines. Decide it deliberately, with an ADR.
- **Deletion must not orphan.** An edge pointing at a removed node is a corrupt
  answer, not a missing one.
