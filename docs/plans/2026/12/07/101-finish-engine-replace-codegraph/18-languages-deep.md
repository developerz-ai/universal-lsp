# 18 — Deep languages: the spec's 11 (plus the dz must-haves) to Tier 2 + Tier 4

> Part of [overview.md](overview.md). Depends on: 09, 10, 17. Blocks: 20, 22, 26.
> Owner agent: `plugins-dev`. Area: `plugins/<lang>/`, `tests/plugins/<lang>/`.

## Order (simplest scoping first, per spec §12; dz usage drives priority)

| Wave | Languages                                                                                   | Why this order                                                                                      |
| ---- | ------------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------- |
| D1   | **Lua**, **C**, **TypeScript + TSX + JavaScript**                                           | Regular lexical scope (spec §12). TS dominates dz: 18k `.ts` + 1.8k `.tsx` (`developerz.ai` survey) |
| D2   | **Python**, **Ruby** (+ ERB injections, Zeitwerk/Rails conventions), **Rust**               | dz fleet repos: `wurk`, `db-mcp-gateway`, `spec-lang`                                               |
| D3   | **C++** (namespaces, templates degrade to unknown, `compile_commands.json` as data), **Go** | `railroads`, `ggrts`; Go is everywhere in agent corpora                                             |
| D4   | **Java**, **Kotlin**, **Swift**                                                             | Spec list                                                                                           |
| D5   | **Elixir**, **C#**, **PHP**                                                                 | dz `fintechstack` (Elixir); codegraph parity                                                        |

Go, Elixir, C# and PHP are beyond spec §12; ADR 0005 promotes them to "deep".

## Per-language deliverable (the same checklist for each; tracked in status.yml per language)

`plugins/<lang>/plugin.lua` + `queries/{tags,locals,highlights,folds,outline,injections}.scm`

- import-resolution rules + receiver rules (P1.5) + test markers + entrypoints +
  framework/route rules where common (Express/Next/Nest, Rails, Django/FastAPI/Flask,
  Spring, Axum, Gin, Phoenix, Laravel).

## Tests (`tests/plugins/<lang>/`, prefix `plugins_`)

- Golden: scope tree, outline, highlights (spot), FileFacts, resolved edges, all on small fixtures.
- **Real-repo smoke** (label `corpus`, before each release): a pinned real project per language from the corpus (23), asserting no crash, parse error rate below a threshold, coverage metrics recorded.
- **Accuracy vs SCIP ground truth** (10): precision/recall per language, regression-gated.

## Done when (per language)

- Goldens green; corpus smoke green; certain-edge precision ≥ 0.95; `status` reports the language as `T2+T4`.
