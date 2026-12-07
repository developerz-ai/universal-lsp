# 15 — LSP surface (editors + LSP-native agents)

> Part of [overview.md](overview.md). Depends on: 07, 09, 10, 11. Blocks: 16, 22.
> Owner agent: `engine-dev`. Area: `engine/src/lsp/`, `engine/src/transport/`, `tests/engine/lsp/`, `docs/engine/lsp.md`.
> Read first: `docs/engine/position-encoding.md`, spec §11.

## Transport

`transport/framing.{hpp,cpp}`: `Content-Length` framing over Asio stdio (and the
daemon socket in 16). Robust to partial reads, header case, extra headers, and
oversize frames (cap plus a `ProtocolError` naming the cap). The I/O thread only
decodes and encodes (spec §6.4).

## Methods (in milestone order)

| Wave             | Methods                                                                                                                                                                                                                                                                                                                                   |
| ---------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| L1 lifecycle     | `initialize` (negotiates `positionEncoding`, preferring utf-8 then utf-32 then utf-16; `workspaceFolders` multi-root from day one), `initialized`, `shutdown`, `exit`, `$/cancelRequest`, `$/progress`, `workspace/didChangeWorkspaceFolders`, `workspace/didChangeWatchedFiles` (fed into the 08 pipeline as hints only — disk is truth) |
| L2 sync + syntax | `didOpen` / `didChange` (incremental) / `didSave` / `didClose`, `textDocument/documentSymbol`, `foldingRange`, `selectionRange`, `semanticTokens/full` + `/delta` + `/range`, syntax `publishDiagnostics` (ERROR / MISSING nodes)                                                                                                         |
| L3 structure     | `definition`, `declaration`, `typeDefinition` (best effort), `implementation`, `references` (with `includeDeclaration`), `documentHighlight` (read/write kinds), `rename` + `prepareRename` (refuses on candidates), `workspace/symbol` (11's ranking), `callHierarchy/*`, `typeHierarchy/*`                                              |
| L4 semantics     | `hover` (signature + doc + type when Tier 3 knows it), `signatureHelp`, `completion` (scope-aware names + keywords + plugin snippets), `inlayHint` (Tier 3 types), semantic diagnostics (unresolved import, arity mismatch when certain)                                                                                                  |
| L5 actions       | `codeAction` (organize imports where a plugin declares it), `formatting` (only if the plugin declares rules — otherwise not advertised), `documentLink`, `codeLens` (reference counts)                                                                                                                                                    |
| Extensions       | `$/ulsp/settle` (spec §6.5), `ulsp/impact`, `ulsp/path`, `ulsp/explore`. These are the same engine calls as MCP, so LSP-native agents (Claude Code's LSP tool, OpenCode, Helix) get them                                                                                                                                                  |

Capabilities are advertised **per language tier**: a language at T1+tags does not
claim `hover` types. Unknown types degrade to "unknown", never to a guess (spec §6.1).

## Tests

- Position table from `docs/engine/position-encoding.md` driven through real
  requests in all three encodings.
- Replay tests: recorded sessions in `tests/engine/lsp/sessions/*.jsonl`
  (request/response pairs) for VS Code, Neovim and Helix init shapes.
- Incremental `didChange` fuzz: a random edit stream vs a fresh-open document, giving
  identical symbols and diagnostics after a forced full reparse.
- Cancellation: a cancelled request returns `RequestCancelled` and its worker job stops.
- Interactive latency under background indexing: hover p99 ≤ 30 ms while a 1M-LOC
  index runs (23, `integration` label).

## Done when

- L1–L3 are green for the 11 deep languages, L4 for the Tier-3 languages in 20.
  Neovim and VS Code smoke configs are in `docs/engine/lsp.md`; the replay tests pass.
