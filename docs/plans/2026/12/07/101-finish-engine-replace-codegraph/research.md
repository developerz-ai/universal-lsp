# Research notes behind this plan (2026-12-07)

Reference material for slice executors, not a slice. Sources were read live on
2026-12-07 unless marked "memory". Vendor numbers are self-reported.

## codegraph (colbymchenry/codegraph v1.6.7): what we replace

| Aspect                      | Fact                                                                                                                                                                                          | Our answer                                                                   |
| --------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------- |
| Stack                       | TS on bundled Node + Rust napi kernel for parsing; ~229k LOC TS                                                                                                                               | Single static C++ binary                                                     |
| Storage                     | One SQLite file, FTS5; traversal = SQL over `edges`; ~3.8 KB/node measured (157 MB at 2.2k files); 1.3 GB index seen                                                                          | graph-lite CSR + mmap (02, 03)                                               |
| Ids                         | `kind:sha256(path:kind:name:line)`, so a line shift re-ids the symbol and churns edges                                                                                                        | Range-free symbol keys (ADR 0009)                                            |
| Resolution                  | 39.7k-line `name-matcher.ts` heuristics + synthesizers; 103k unresolved vs 103k resolved refs on one index; many wrong-edge issues; repeated O(K²) fixes                                      | Declared rules, candidate edges, capped fan-out, SCIP-measured accuracy (10) |
| Scope discovery             | Shells out to `git ls-files`                                                                                                                                                                  | Native walker + gitignore (08)                                               |
| Process                     | Detached per-project daemon, pid files, watchdog, proxies; OOM at 4 GB; 64 GiB WAL                                                                                                            | One daemon, or runner mode with no daemon (16)                               |
| Tools                       | Default `codegraph_explore` only; also node/search/callers/callees/impact/files/status. `context` and `trace` were removed (fuzzy input gave wrong answers; agents rarely picked trace)       | 13                                                                           |
| Output tricks worth keeping | Read-shaped `<n>\t<line>` source; budget tiers 13k/18k/24k chars; ~25k ceiling; RWR ranking seeded from lexical hits; per-file staleness refusal; "Not shown" continuation; `alwaysLoad` meta | 13                                                                           |
| Languages                   | ~31 grammars "full", plus Vue/Svelte/Astro/Liquid; requested but missing: Bash, GDScript, Elixir, Zig, Haskell, SQL, Protobuf…                                                                | 18, 19                                                                       |
| Agent adoption              | Issues: "Claude never calls codegraph" (#1279, #1918, #914)                                                                                                                                   | Hooks + evals (21, 22)                                                       |

## dz integration facts (`../developerz.ai`)

- Production code calls only `codegraph_explore {query}`; dz parses the text
  (`packages/review/src/related-context.ts:373-460`). Full contract: [26](26-dz-cutover.md).
- Pain on record: `init` 598 s / 1.2 GB on 19k files; no-op `sync` 4.8 s; mount 6.1 s;
  first explore 7.9 s; review `codegraph_ms` p50 ~26 s; daemon 288 MB + 50 MB
  watchdog per root; ~60 GB of indexes across 27 boxes; hidden telemetry egress;
  worktrees unsupported; a missing index looks like success; 281 MB install.
- Languages in the fleet: TS/TSX dominant; Ruby+ERB, Rust, C/C++, Elixir, GDScript,
  Python, JS, SQL, Lua.

## Landscape: best idea per project

| Project                                                                                                                           | Best idea                                                    | Weakness                                                   | We take it in               |
| --------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------ | ---------------------------------------------------------- | --------------------------- |
| [codebase-memory-mcp](https://github.com/DeusData/codebase-memory-mcp): **closest rival** (native C, SQLite, 164 langs, 17 tools) | Fail-open hooks into Grep/Read; tiered tool surfaces         | SQLite graph; sprawl; headline numbers use a weak baseline | 21 hooks                    |
| [GitNexus](https://github.com/abhigyanpatwari/GitNexus)                                                                           | 6 task-named tools; rename refuses unprovable cases          | Non-commercial licence; Node                               | 13 tool set, rename         |
| [code-review-graph](https://github.com/tirth8205/code-review-graph)                                                               | Honest grep-agent baseline; impact F1; PR action             | Python, version skew                                       | 21 F1, 22 evals             |
| [graphify](https://github.com/Graphify-Labs/graphify)                                                                             | `EXTRACTED` vs `INFERRED` on every edge                      | Breadth over precision                                     | 10 provenance               |
| [codanna](https://github.com/bartolli/codanna)                                                                                    | Reusable `symbol_id` handles; one-call bundle                | Model download                                             | 13 handles                  |
| [Serena](https://github.com/oraios/serena)                                                                                        | Symbol-addressed edits                                       | Spawns language servers                                    | 13 `edit_symbol`            |
| [aider repo-map](https://aider.chat/docs/repomap.html)                                                                            | Personalized PageRank under a token budget                   | Names only, recomputed per turn                            | 21 F2                       |
| [Probe](https://github.com/probelabs/probe)                                                                                       | Whole AST blocks, token cap, session dedup                   | No graph                                                   | 13 dedup                    |
| [stack-graphs](https://github.com/github/stack-graphs) (archived)                                                                 | File-incremental resolution                                  | DSL too hard; abandoned                                    | 10 P2                       |
| [SCIP](https://github.com/scip-code/scip)                                                                                         | Human-readable global symbol strings                         | Needs compiler indexers                                    | 10 ground truth, 21 F9/F11  |
| [zoekt](https://github.com/sourcegraph/zoekt) / clangd dex                                                                        | Trigram postings; layered indexes                            | Index ~3× source                                           | 11                          |
| [Glean](https://github.com/facebookincubator/Glean)                                                                               | Stacked incremental DBs (overlay over base)                  | Heavy                                                      | 12 overlay                  |
| [ast-grep](https://github.com/ast-grep/ast-grep) / semgrep                                                                        | Code-shaped patterns with metavariables                      | Silent pattern failures                                    | 21 F4                       |
| [Difftastic](https://github.com/Wilfred/difftastic)                                                                               | Structural diff                                              | Slow                                                       | 21 F5                       |
| Cursor indexing                                                                                                                   | Merkle tree of hashes                                        | Cloud                                                      | 12 merkle                   |
| Zed / Helix                                                                                                                       | Standard query captures (`outline.scm`, `textobjects.scm`)   | Editors                                                    | 17 schema                   |
| [Universal Ctags](https://github.com/universal-ctags/ctags) (memory)                                                              | One C binary, 100+ languages, a tags file every editor reads | Definitions only: no reference or call edges, no server    | 19 tags floor               |
| Kuzu (archived 2025) → LadybugDB/RyuGraph                                                                                         | Columnar CSR per rel table                                   | Abandonment burned every consumer                          | Validates owning graph-lite |
| DuckPGQ                                                                                                                           | Multi-source batched BFS                                     | —                                                          | 13 `impact`                 |

## Agent-UX lessons (they constrain 13)

Few task-named tools · return verbatim source so no follow-up Read is needed ·
flat ~3–6k-token answers, paging beyond that · text with `path:line` over JSON ·
handles stop name-collision loops · state uncertainty and freshness · never block on
indexing · CLI parity because subagents may not inherit MCP · one binary owns the
index (version skew corrupts) · accept natural-language queries and tokenize
server-side · lexical + graph first, embeddings at most as a recall fallback (skip
unless evals show a gap).

## Benchmarks we will publish (unclaimed ground in bold)

Cold index files/s and symbols/s · incremental latency · index size vs source ·
RSS · query p50/p99 · tokens per task vs a **grep+read agent baseline** · tool
calls per task · impact F1 · **resolution precision/recall vs SCIP ground truth** ·
**end-to-end agent task success with vs without**. Method: pinned SHAs, fixed
seeds, reproduction doc, and the baseline stated next to every number.
