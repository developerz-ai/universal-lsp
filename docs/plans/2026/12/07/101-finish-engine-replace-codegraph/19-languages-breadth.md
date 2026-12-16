# 19 — Breadth languages: "Tier 1 + tags" for 40+ languages and formats

> Part of [overview.md](overview.md). Depends on: 06, 09, 17, 01 (ADR 0005). Parallel with 18.
> Owner agent: `plugins-dev`. Area: `plugins/<lang>/`, `third_party/grammars/`, `tests/plugins/<lang>/`.

## Level definition (ADR 0005)

**T1+tags** means: highlights, folds, outline, defs and refs from `tags.scm`, P1
import resolution where the language has a file-path import form, and name-unique
resolution otherwise. Uncertain edges become candidates. `status` reports the level
honestly. Cost per language is a manifest row plus queries plus a golden fixture,
with **no C++**.

## Matrix

| Group         | Languages / formats                                                                                       | Grammar source (pin in `third_party/manifest.json`) |
| ------------- | --------------------------------------------------------------------------------------------------------- | --------------------------------------------------- |
| Systems       | Zig, Objective-C/ObjC++, CUDA/Metal (C++ grammar), Odin, Nim                                              | tree-sitter-grammars / community                    |
| JVM / .NET    | Scala, Groovy/Gradle, F#, VB.NET                                                                          | tree-sitter / ionide / community                    |
| Functional    | Haskell, OCaml, Elm, Clojure, Erlang, Gleam, F#                                                           | tree-sitter / official orgs                         |
| Scripting     | Bash/sh, PowerShell, Perl, R, Julia, Dart, **GDScript** (dz `clankerzwar.com` has 1.7k `.gd`), Luau       | tree-sitter / community                             |
| Web           | Vue, Svelte, Astro, HTML, CSS/SCSS/Less, GraphQL                                                          | tree-sitter-grammars                                |
| Data / config | SQL (dz: 598 `.sql`), JSON, YAML, TOML, HCL/Terraform, Nix, Dockerfile, Makefile, CMake, Protobuf, Thrift | community + official                                |
| Contracts     | Solidity, Move (later)                                                                                    | community                                           |
| Docs          | Markdown (headings as `doc_section` nodes; code spans linked to symbols by name: research idea #37)       | tree-sitter-grammars                                |
| Templates     | ERB, Liquid, Jinja/Twig, Blade, Razor (injections into the host language)                                 | community                                           |

Target: ≥ 45 languages/formats at T1+tags at launch (codegraph has ~31 grammars,
codebase-memory-mcp claims 164 with shallow depth). Every row needs a vendoring
license pass (06 guard) and a grammar size within budget.

## Not shipped: EJS, OCaml `.mli` (checked 2026-12-14)

Neither is a plugin-only change; each needs a grammar row first.

| Language   | Grammar on disk                                                                                        | Blocker                                                                                                                                                                                                                                                                   | When you add it                                                                                                                                                                     |
| ---------- | ------------------------------------------------------------------------------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| EJS        | `grammar-erb` (tree-sitter-embedded-template), compiled once as id `erb`                               | An official plugin's language id must equal its grammar id (`analysis/src/grammars/language_table_main.cpp`), and one manifest row per symbol: a second `ejs` row with `tree_sitter_embedded_template` would compile the same parser twice (`cmake/Grammars.cmake`).      | give one compiled grammar two ids in `analysis/src/grammars/`, then `plugins/ejs/` with injections into `javascript` (the ERB plugin's `queries/injections.scm` is the shape)       |
| OCaml .mli | `grammar-ocaml`'s archive holds `grammars/interface/src` (`tree_sitter_ocaml_interface`), not compiled | `third_party/manifest.json` row `grammar-ocaml` lists only the `ocaml` language                                                                                                                                                                                           | add an `ocaml_interface` language to that row (its `tags` from the archive's queries), then `plugins/ocaml_interface/`, a sample under `tests/plugins/`, and the id in `kLanguages` |

## Cross-language "mentions" (research idea #31, scoped)

String literals declared by plugins (HTTP routes, env var names, SQL table names,
queue/topic names, CSS classes in templates) become `mentions` edges across
languages. They answer "who uses table `orders`" or "which client hits
`/api/users`", with provenance `synthesized` and only when both ends exist.

## Tests

- One golden fixture per language (outline + tags + highlights spot-check).
- The nightly corpus has one pinned real file set per group.
- A grammar registry test (06) covers every row.

## Done when

- ≥ 45 rows green at T1+tags. `ulsp status` lists the level per language, and
  `docs/plugins/languages.md` is generated from the registry (a `--check` test keeps it in sync).
