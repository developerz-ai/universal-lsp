# LSP front-end

The editor surface, and the protocol LSP-native agents (Claude Code's LSP tool,
OpenCode, Helix) speak. Code: `engine/src/lsp/`. Run it:
`ulsp serve --lsp` (through the shared daemon; `--no-daemon` for one process per session,
[ADR 0013](../architecture/decisions/0013-process-modes-daemon-and-runner.md)).
Plan: [slice 15](../plans/2026/12/07/101-finish-engine-replace-codegraph/15-lsp-surface.md).

## Shape

| Layer                 | Lives in                               | Does                                                                                                     |
| --------------------- | -------------------------------------- | -------------------------------------------------------------------------------------------------------- |
| `LspServer`           | `ulsp_engine` (`lsp/server.cpp`)       | lifecycle, `positionEncoding` negotiation, workspace folders, the text store (didOpen/Change/Save/Close) |
| `Backend` (interface) | `engine/include/engine/lsp/server.hpp` | every method past text sync; handed in by the binary, as the MCP server is handed its tools              |
| `make_index_backend`  | `ulsp_index` (`lsp/*.cpp`)             | the implementation over tree-sitter, the open-document overlay and each folder's `IndexSnapshot`         |

The split exists because `ulsp_index` links `analysis/` and the engine cannot.
Without a backend the server is lifecycle plus text sync (the fuzz target uses that).

## Lifecycle and transport

`Content-Length` framing over stdio (`transport/framing`). `initialize` negotiates
`positionEncoding` (utf-8, then utf-32, else utf-16), captures `workspaceFolders`
(or the deprecated `rootUri`) and answers the capabilities below. `shutdown` then
`exit` is exit code 0; `exit` without `shutdown` is 1. `$/cancelRequest` fires the
request's stop token: a running handler stops at its next check and answers
`RequestCancelled` (-32800); a queued one never starts.

## Positions

Every inbound `Position` is converted to a UTF-8 byte the moment a handler reads
it, and every outbound byte back to the negotiated encoding, in
`engine/src/lsp/wire.{hpp,cpp}` — nowhere else
([position-encoding.md](position-encoding.md)). A column inside a character (half
a surrogate pair) is `InvalidParams`; a column past a line clamps before its line
ending; a line past the end clamps to end of file. Disk text that changed since
the index read it can put an indexed offset inside a character: outbound, it backs
off to the character's start rather than emit a position no client can use.

## The overlay: open buffers win

Each open document keeps an incremental tree on its lane (one worker per document
URI, so its edits and its requests run in order) and publishes an immutable
`DocView` after every change. Every 50th edit and every `didSave` reparse in full:
an incremental tree-sitter parse is not guaranteed to equal a fresh one, and
`engine_lsp_incremental_test` holds the two equal.

For an open file the buffer is the truth. An indexed definition in it is re-found
in the buffer's facts by identity (qualified name, kind, ordinal —
[ADR 0009](../architecture/decisions/0009-symbol-key-and-wire-identity.md)), and references in
open files are re-read from their buffers. The index itself follows the disk
through its watcher; editors and agents that write files see changes without any
`didChange` ([filesystem-changes.md](filesystem-changes.md)).
`workspace/didChangeWatchedFiles` is a hint that asks each index to integrate now.

## Workspace folders

Every folder is a workspace leased from the connection's session
([ADR 0015](../architecture/decisions/0015-lazy-workspaces-and-cross-process-sharing.md)):
the same `session::WorkspaceHost` an agent's MCP session on that root uses, so an
editor and an agent share one index per process. Adding a folder starts its load,
from the engine cache or, when nobody ran `ulsp init`, indexed in the background. A
request never waits for that first load: until it is complete, a method answers from the
open documents and what is integrated so far, and `ulsp/status` says `loading`. A
workspace unloaded later (unused for an hour, or over the memory budget) reads `evicted`
there, and the next request waits for its reload
([daemon.md](daemon.md#idle-offload)).
`workspace/didChangeWorkspaceFolders` adds and removes folders.

## Methods

| Wave | Method                                                      | Answer                                                                                                                        |
| ---- | ----------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------- |
| L2   | `textDocument/documentSymbol`                               | definitions, nested by parent (flat `SymbolInformation` when the client lacks hierarchical support)                           |
| L2   | `textDocument/foldingRange`                                 | multi-line definitions and blocks, comment runs (`comment`), import runs (`imports`)                                          |
| L2   | `textDocument/selectionRange`                               | named syntax nodes from the cursor out to the file                                                                            |
| L2   | `textDocument/semanticTokens/full`, `/full/delta`, `/range` | from the plugin's `highlights.scm`; standard token types; never overlapping, split per line                                   |
| L2   | `textDocument/publishDiagnostics` (push)                    | ERROR / MISSING nodes, plus certain Tier 3 type errors, published 150 ms after a document's last change, for that version     |
| L3   | `definition`, `declaration`                                 | proven index edges first, then a same-name definition visible in the file, then same-name definitions anywhere (uncertain)    |
| L3   | `typeDefinition`                                            | the type a lexical binding names (`x: Foo`, `new Foo()`); null when the type is not known                                     |
| L3   | `implementation`                                            | `implements` / `extends` / `overrides` edges into the symbol                                                                  |
| L3   | `references`                                                | the index's reference sites (with open buffers re-read), `includeDeclaration` honoured                                        |
| L3   | `documentHighlight`                                         | same-name occurrences in the document; definitions and writes `Write`, uses `Read`                                            |
| L3   | `prepareRename`, `rename`                                   | refuses (`RequestFailed`, sites listed) unless every site is proven; see below                                                |
| L3   | `workspace/symbol`                                          | the index's ranked search (trigram, BM25, prefix) across every folder                                                         |
| L3   | `callHierarchy/*`, `typeHierarchy/*`                        | `calls` / `instantiates` and `extends` / `implements` edges; items carry `data` to re-find them in a newer snapshot           |
| L4   | `hover`                                                     | the definition's signature and doc comment; a type only when a Tier 3 rule knows it — never a guess                           |
| L4   | `signatureHelp`                                             | the callee's signature span, parameters split at top-level commas, active parameter by comma count                            |
| L4   | `completion`                                                | file definitions, bindings, imported names, workspace symbols by prefix, plugin keywords and snippets (grammar keywords else) |
| L5   | `documentLink`                                              | each import whose target file the index resolved                                                                              |
| L5   | `codeLens`                                                  | `N references` on functions, methods, classes, interfaces and types                                                           |

A C or C++ function declared in a header and defined once is one symbol
([ADR 0020](../architecture/decisions/0020-one-cpp-function-several-declarations.md)):
`definition` gives both places, `references`, `callHierarchy` and `codeLens` answer
the same from either, and `rename` edits both.

Rename never guesses: a target reached only through a candidate edge, a target
with several equally proven definitions, a reference the resolver did not prove,
or a site whose text is no longer the old name makes it refuse with the sites
listed and nothing changed. The MCP `rename` tool shares the same reference sites
(`engine/index/reference_sites`) and adds `include_candidates`; the LSP has no such
switch.

### Extensions

The same engine calls as the MCP tools ([mcp.md](mcp.md)), for agents that speak
LSP only. Listed under `capabilities.experimental.ulsp.methods`.

| Method         | Params                                                                                                                   | Result                                                                                                                                                                                                             |
| -------------- | ------------------------------------------------------------------------------------------------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `ulsp/settle`  | `{timeoutMs?}` (8000)                                                                                                    | `{settled, folders:[{uri, finished, changed, epoch, problem?}]}`                                                                                                                                                   |
| `ulsp/impact`  | `{textDocument, position}` \| `{symbol}` \| `{diff}`, `depth?` (3), `limit?` (200), `allowHeuristic?` (false), `folder?` | `{seeds, items:[{name, kind, uri, line, depth, via, heuristic}], files, tests, truncated, uncertain}`                                                                                                              |
| `ulsp/explore` | `{query, maxFiles?, budgetChars?, folder?}`                                                                              | `{status, text}` — the `explore` answer text (ADR 0012)                                                                                                                                                            |
| `ulsp/status`  | `{}`                                                                                                                     | `{positionEncoding, folders:[{uri, root, state, problem?, epoch, files, symbols, pending}], documents:[{uri, version, language, tier}], text}`; `text` is the MCP `status` view of the process and every workspace |

`ulsp/impact` lines are 0-based and encoding-free (no columns). A request that
needs an index while none is ready answers `ContentModified` with the fix.

## Capabilities per language tier

A language claims only what its tier answers ([ADR 0005](../architecture/decisions/0005-language-tiers-deep-and-breadth.md),
spec §6.1). The table is published under `capabilities.experimental.ulsp.languages`;
a method on a document whose language is below its tier answers `null`.

| Tier        | Methods                                                                                          | A language is at it when (`engine/src/lsp/service.cpp`, `Service::tier`)   |
| ----------- | ------------------------------------------------------------------------------------------------ | -------------------------------------------------------------------------- |
| `syntax`    | documentSymbol, foldingRange, selectionRange, semanticTokens, diagnostics, completion, inlayHint | its grammar has no tags query                                              |
| `structure` | all of `syntax`, plus every L3, L4 and L5 method above                                           | its grammar has a tags query                                               |
| `semantics` | `structure` plus typed hover, inlay hints and type diagnostics                                   | its plugin has `types` rules: lua, python, typescript, tsx (as of 2026-12) |

`inlayHint` and type diagnostics answer only where Tier 3 rules know a type
(`engine/src/lsp/types.cpp`, `engine/src/lsp/diagnostics.cpp`). Not served:
`codeAction`, `formatting` (not advertised).

## Editor setup

Every client spawns the same command: `ulsp serve --lsp`. Editors and agents on one
machine share one daemon, and one index per workspace root; add `--no-daemon` in CI
or a sandbox.

### Neovim (0.11+)

```lua
vim.lsp.config('ulsp', {
  cmd = { 'ulsp', 'serve', '--lsp' },
  filetypes = { 'c', 'cpp', 'go', 'java', 'javascript', 'lua', 'python', 'ruby', 'rust',
                'typescript', 'typescriptreact', 'json', 'sh', 'markdown' },
  root_markers = { '.git' },
})
vim.lsp.enable('ulsp')
```

Neovim 0.10: `vim.lsp.start({ name = 'ulsp', cmd = { ... }, root_dir = vim.fs.root(0, '.git') })`
from a `FileType` autocmd. It offers utf-8 first, so no position conversion runs.

### VS Code

No marketplace extension yet; a minimal local one with `vscode-languageclient`:

```ts
// extension.ts
import { LanguageClient } from 'vscode-languageclient/node';
export function activate() {
  const client = new LanguageClient(
    'ulsp',
    'ulsp',
    { command: 'ulsp', args: ['serve', '--lsp'] },
    { documentSelector: [{ scheme: 'file' }] },
  );
  client.start();
}
```

with `"activationEvents": ["onStartupFinished"]` and `"main": "./out/extension.js"`
in its `package.json`. VS Code offers utf-16 only; the server converts.

### Helix

```toml
# ~/.config/helix/languages.toml
[language-server.ulsp]
command = "ulsp"
args = ["serve", "--lsp"]

[[language]]
name = "python"
language-servers = ["ulsp"]   # repeat per language; add "pylsp" etc. after it to combine
```

### Zed

Zed registers language servers through extensions. A dev extension
(`zed: install dev extension`) with:

```toml
# extension.toml
id = "ulsp"
name = "ulsp"
version = "0.0.1"
schema_version = 1

[language_servers.ulsp]
name = "ulsp"
languages = ["Python", "TypeScript", "TSX", "JavaScript", "Rust", "Go", "C", "C++", "Ruby", "Lua", "Java"]
```

and a `language_server_command` returning `ulsp` with
`["serve", "--lsp"]`. Then in `settings.json`:
`"languages": { "Python": { "language_servers": ["ulsp", "..."] } }`.

## Tests

`tests/engine/lsp/`: `engine_lsp_positions_test` (the position table through real
requests, all three encodings), `engine_lsp_replay_test` (recorded VS Code, Neovim
and Helix sessions in `sessions/*.jsonl`), `engine_lsp_incremental_test` (random
edit streams vs a fresh open), `engine_lsp_cancel_test`, `engine_lsp_multiroot_test`,
`engine_lsp_navigation_test`, `engine_lsp_syntax_test`, and `engine_lsp_latency_test`
(label `integration`: hover p99 while this repository indexes on every core).
