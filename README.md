<h1 align="center">Universal LSP</h1>

<p align="center"><strong>One static binary. Code intelligence for 53 languages. For editors over LSP, for agents over MCP.</strong></p>

<p align="center">
  <a href="docs/spec.md">spec</a> ·
  <a href="docs/README.md">docs</a> ·
  <a href="docs/engine/stability.md">what 1.x promises</a> ·
  <a href="docs/plugins/languages.md">languages</a> ·
  <a href="docs/graph-lite/README.md">graph-lite</a> ·
  <a href="docs/plugins/authoring.md">write a plugin</a> ·
  <a href="CHANGELOG.md">changelog</a> ·
  <a href="CONTRIBUTING.md">contributing</a>
</p>

<p align="center">
  <a href="https://github.com/developerz-ai/universal-lsp/actions/workflows/ci.yml"><img alt="CI" src="https://github.com/developerz-ai/universal-lsp/actions/workflows/ci.yml/badge.svg?branch=main"></a>
  <a href="https://github.com/developerz-ai/universal-lsp/releases/latest"><img alt="ulsp release" src="https://img.shields.io/github/v/release/developerz-ai/universal-lsp?filter=v*&label=ulsp"></a>
  <a href="https://github.com/developerz-ai/universal-lsp/releases?q=graph-lite"><img alt="graph-lite release" src="https://img.shields.io/github/v/release/developerz-ai/universal-lsp?filter=graph-lite-v*&label=graph-lite"></a>
  <a href="https://github.com/developerz-ai/universal-lsp/pkgs/container/ulsp"><img alt="Container image on GHCR" src="https://img.shields.io/badge/ghcr.io-developerz--ai%2Fulsp-blue?logo=docker&logoColor=white"></a>
  <a href="docs/plugins/languages.md"><img alt="53 languages" src="https://img.shields.io/badge/languages-53-blue"></a>
  <a href="LICENSE"><img alt="Engine license: Apache-2.0" src="https://img.shields.io/badge/engine-Apache--2.0-green"></a>
  <a href="graph-lite/LICENSE"><img alt="graph-lite license: MIT" src="https://img.shields.io/badge/graph--lite-MIT-green"></a>
</p>

---

`ulsp` indexes a repository into a graph of its symbols and the calls, imports
and references between them, keeps that graph current as files change on disk,
and answers from it: where is this defined, what uses it, what breaks if I change
it. Editors ask over **LSP**, agents over **MCP**, CI over a **batch CLI**.

It is one process and one file. Each language is a set of declarative Lua rules
over a tree-sitter grammar, compiled into the binary; it never spawns, proxies to
or depends on rust-analyzer, pyright, clangd or any other server. A language with
thin rules gives fewer answers, never a "not installed" error.

The graph lives in **graph-lite**, an embeddable property-graph library with a C
ABI that ships from this repository under its own version and its own MIT
license. It knows nothing about code, and
[guards keep it that way](docs/architecture/graph-lite-boundary.md).

## A first answer in under a minute

```bash
curl -fsSL https://github.com/developerz-ai/universal-lsp/releases/latest/download/install.sh | sh
cd your-project
ulsp init                                 # indexes it, into ~/.cache/ulsp
ulsp explore "a name, or a question"      # definitions, callers, tests and source in one answer
ulsp install --client claude              # and your agent asks it from now on; restart the agent
```

The script puts one checksum-verified file in `~/.local/bin`, without sudo, and says so if that
is not on your `PATH`. `--client` is `claude`, `codex`, `cursor`, `opencode`, `zed` or `vscode`;
`--dry-run` shows the diff, `ulsp uninstall` takes it out byte for byte.

**You are an agent, or configure one by hand?** This is the whole MCP entry, with nothing
installed first but Node 18:

```json
{
  "mcpServers": {
    "ulsp": { "command": "npx", "args": ["-y", "@developerz.ai/ulsp", "serve", "--mcp"] }
  }
}
```

Call `explore` with a question or symbol names. It indexes the workspace on first use, answers
from what is ready, and says what is still pending. The instructions to paste into `CLAUDE.md`
or `AGENTS.md`: [packaging/agents](packaging/agents/README.md). Your editor speaks LSP: its
command is `ulsp serve --lsp` ([setup per editor](docs/engine/lsp.md)).

## Install

Each release ships one static binary for Linux (x64, arm64; any distribution, no glibc
needed), macOS 15 or later (arm64, x64) and Windows 10 or later (x64), signed (minisign and
cosign), with checksums and an SBOM. Nothing else is needed at run time.

| With                         | Command                                                                                                      |
| ---------------------------- | ------------------------------------------------------------------------------------------------------------ |
| Linux, macOS                 | `curl -fsSL https://github.com/developerz-ai/universal-lsp/releases/latest/download/install.sh \| sh`        |
| Windows (PowerShell)         | `irm https://github.com/developerz-ai/universal-lsp/releases/latest/download/install.ps1 \| iex`             |
| npm                          | `npm i -g @developerz.ai/ulsp`                                                                               |
| Scoop                        | `scoop install https://github.com/developerz-ai/universal-lsp/releases/latest/download/ulsp.json`            |
| Debian, Ubuntu, Fedora, RHEL | the `.deb` or `.rpm` of the [latest release](https://github.com/developerz-ai/universal-lsp/releases/latest) |
| a container                  | `docker run --rm -i --network none -v "$PWD:/work:ro" -w /work ghcr.io/developerz-ai/ulsp`                   |

`ulsp update` then keeps an install by script current: verified, atomic, and undone by
`ulsp update --rollback`. For a package it prints the command that updates it.
Every channel, and how to verify a download by hand:
[distribution.md](docs/engine/distribution.md). What 1.x keeps stable, how to come from 0.x, how to
go back and how to remove everything: [stability.md](docs/engine/stability.md).

**`ulsp serve` and the daemon never touch the network.** Three things do, each only because you
asked: `ulsp update`; `ulsp plugin install` and `ulsp plugin update`; and the update notice, off
until `ulsp update --notice on`. A guard in the build keeps it so
([SECURITY.md](SECURITY.md#the-network)).

Something broke? `ulsp report` writes one file (the build, the crash and its stack, counts; no
source and no names of yours) and prints the command that files it. It sends nothing itself
([what is in it](docs/engine/crash-reports.md)).

## What it answers

<!-- answers: made of tests/engine/cli/golden by scripts/readme.test.ts -->

Real output, for the small project the CLI's own tests run on
([`tests/engine/fixtures/polyglot`](tests/engine/fixtures/polyglot)):

```console
$ ulsp search parse config
2 matches for "parse config"
  function   parseConfig                  src/config.ts:2  #ca17fc
  interface  Config                       src/config.ts:10  #6439e3
$ ulsp impact open_store
impact of 1 changed symbol (depth 3): 2 dependents in 3 files, 1 test
  changed  function   open_store                   pkg/store.py:6  #698d88
  1 calls                  function   serve                        pkg/service.py:4  #8491ac
  2 calls                  function   test_serve                   tests/test_service.py:4  #3059fb
risk: low (fan-in 1, public API no, tests 1)
files:
  pkg/service.py
  pkg/store.py
  tests/test_service.py
tests:
  tests/test_service.py
unexplained: not looked for, for 1 changed name: `relations` lists the uses no edge explains
$ ulsp path src/main.ts:main defaults
2 hops from src/main.ts:main to defaults
                         function   main                         src/main.ts:4  #3fd5ab
  calls                  function   parseConfig                  src/config.ts:2  #ca17fc
  calls                  function   defaults                     src/config.ts:6  #4db975
```

<!-- /answers -->

`#ca17fc` is a handle: pass it back instead of a name and the answer cannot land
on a different symbol of the same name. Every question takes `--json`; `ulsp affected`
prints the test files a diff reaches, one per line, for CI. All verbs:
[docs/engine/cli.md](docs/engine/cli.md). The MCP tools give agents the same
answers: [docs/engine/mcp.md](docs/engine/mcp.md).

## Numbers

<!-- numbers: made of bench/baselines/django.json by scripts/readme.test.ts -->

Django, 0.49 million lines, on a shared GitHub runner:

| Metric                                            | Measured | Ceiling  |
| ------------------------------------------------- | -------- | -------- |
| Index it from nothing                             | 3.0 s    |          |
| The same, per million lines                       | 6.1 s    | ≤ 10.0 s |
| `ulsp sync` with nothing changed                  | 85 ms    | ≤ 200 ms |
| `ulsp search`, a new process                      | 107 ms   | ≤ 250 ms |
| `ulsp impact`, a new process                      | 107 ms   | ≤ 250 ms |
| One save until the daemon answers with it, median | 21 ms    | ≤ 30 ms  |
| Daemon memory per million lines                   | 146 MB   | ≤ 150 MB |
| Index on disk, against the source                 | 0.45×    | ≤ 0.50×  |

<!-- /numbers -->

Each release is measured against these pins. Method, larger repositories and the gaps:
[docs/engine/performance.md](docs/engine/performance.md).

## How it compares

|                   | Universal LSP                                                   | [codegraph](https://github.com/colbymchenry/codegraph) | [Serena](https://github.com/oraios/serena)         | [Universal Ctags](https://github.com/universal-ctags/ctags) |
| ----------------- | --------------------------------------------------------------- | ------------------------------------------------------ | -------------------------------------------------- | ----------------------------------------------------------- |
| Ships as          | one static C++ binary                                           | TypeScript on a bundled Node, Rust parsing kernel      | an MCP server that drives language servers         | one C binary                                                |
| Needs at run time | nothing                                                         | `git` (it shells out to list files)                    | a language server per language                     | nothing                                                     |
| Answers           | definitions, references, call and import graph, impact, paths   | the same class: explore, callers, callees, impact      | symbol lookup, references, symbol-addressed edits  | definitions (a tags file)                                   |
| How it resolves   | declared per-language rules; the rest kept as marked candidates | name-matching heuristics                               | each language's own server: the most accurate here | no resolution: names only                                   |
| Languages         | [the table below](#languages)                                   | about 31 grammars, plus Vue, Svelte, Astro, Liquid     | those with a language server it supports           | well over 100                                               |
| Storage           | graph-lite: CSR adjacency, mmap                                 | one SQLite file, FTS5                                  | the language servers' own                          | a flat text file                                            |
| Speaks            | LSP, MCP, CLI                                                   | MCP, CLI                                               | MCP                                                | CLI                                                         |
| Maturity          | released; [a 1.x contract](docs/engine/stability.md)            | released, in daily use                                 | released, in daily use                             | decades                                                     |

Where the others are ahead: Serena's answers come from real compilers' front
ends, so where a language server exists they are more precise than rule-based
resolution; ctags covers more languages; codegraph and Serena are shipped
products with users. What this project adds is the combination in the first
column. Sources and measurements for the codegraph, Serena and ctags rows:
[research notes](docs/plans/2026/12/07/101-finish-engine-replace-codegraph/research.md).

## Why

Today every language brings its own server, its own process, its own memory
footprint and its own idea of what "go to definition" costs. Open four projects in
four languages and you are running a dozen processes that share nothing — no cache,
no index, no relationship graph. And none of them were designed for the client that
now does most of the reading and editing: an AI agent working in a terminal, with no
editor attached, making bursts of changes directly on disk.

Universal LSP is one process for all of it. Adding a language means writing
declarative Lua rules, not a new server.

## The tiers

A language gets exactly the depth its plugin's rules describe — never more, never
less, and never dependent on what is installed on the box.

| Tier                   | Gives you                                                    | Driven by                                                    |
| ---------------------- | ------------------------------------------------------------ | ------------------------------------------------------------ |
| **1. `syntax`**        | highlighting, folding, outline, symbols                      | a tree-sitter grammar + query files                          |
| **2. `structure`**     | go-to-definition, find-references, rename, workspace symbols | scope and import rules + optional pure Lua callbacks         |
| **3. `semantics`**     | typed hover, calls resolved through types, typed completion  | declarative type rules over a shared native unification core |
| **4. `relationships`** | call graphs, import graphs, impact radius, call paths        | what the tiers above found, materialised into graph-lite     |

Tier 4 is what an agent actually wants: _what calls this, transitively_ and _what
breaks if I change this_ — answered from a pre-computed graph instead of a hundred
file reads.

## Architecture

```
      editor  ──stdio LSP──┐
      agent   ──MCP────────┤
      CI      ──batch CLI──┘
                           │
                    ┌──────▼──────┐
                    │  shim/cli   │  thin entrypoints, no logic
                    └──────┬──────┘
                           │ unix socket
                  ┌────────▼─────────┐
                  │     daemon       │  one per user, many sessions,
                  │  engine/         │  warm caches, per-workspace state
                  └────┬────────┬────┘
              tree-sitter        │
              + Lua rules        │
                   │             │
              ┌────▼─────┐  ┌────▼─────┐
              │ analysis │──▶ graph-lite│  generic nodes + typed edges
              └──────────┘  └──────────┘  (knows nothing about code)
```

Dependencies flow one way and only one way: `analysis → graph-lite`, never back.
Two lint guards and a standalone-build CI job keep it that way, because the
alternative — noticing at extraction time — is a rewrite.

## Build from source

```bash
git clone https://github.com/developerz-ai/universal-lsp.git
cd universal-lsp
bin/setup          # prerequisites → configure build/dev (clangd reads it via .clangd)
bin/check          # the full gate: format, guards, build, tests, sanitizers
bin/dev doctor     # one row per thing that can drift
```

Requires CMake ≥ 3.24, Ninja, a C++20 compiler, clang-format, and
[Bun](https://bun.sh) for the repo tooling. `bin/setup` names anything missing and
how to install it.

## Embedding graph-lite alone

graph-lite builds with no knowledge of this repository — that is asserted on every
PR, so that extracting it later stays a `git mv` rather than a rewrite:

```bash
cmake -S graph-lite -B build/graph-lite -G Ninja
cmake --build build/graph-lite
```

```c
#include "graph-lite.h"     /* the contract: C linkage, opaque handles, status codes */
```

```cpp
#include "graph-lite.hpp"   // C++ ergonomics over the same entry points, header-only
```

```ruby
require "ffi"               # and the same from Ruby, JS, Python, Rust, Go
module GraphLite
  extend FFI::Library
  ffi_lib "graph-lite"
  attach_function :graph_lite_version_string, [], :string
end
```

A C translation unit in the test suite is compiled **as C** and linked, so a header
that stops being C-compatible fails our build instead of your integration.

API and data model: [`docs/graph-lite/README.md`](docs/graph-lite/README.md) ·
why C: [ADR 0004](docs/architecture/decisions/0004-graph-lite-c-abi.md).

## Languages

<!-- languages: made of docs/plugins/languages.md by scripts/readme.test.ts -->

53 languages and formats are compiled into the binary:

| Tier        | Adds                                                              | Count | Languages                                                                                                                                                                                                                                                    |
| ----------- | ----------------------------------------------------------------- | ----- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `semantics` | types: `x.m()` through what `x` is                                | 14    | c, csharp, go, java, javascript, kotlin, lua, php, python, ruby, rust, swift, tsx, typescript                                                                                                                                                                |
| `structure` | lexical scopes and imports                                        | 2     | cpp, elixir                                                                                                                                                                                                                                                  |
| `syntax`    | symbols, outline, highlighting; references by name, as candidates | 37    | astro, bash, clojure, cmake, css, dart, dockerfile, elm, erb, erlang, gdscript, graphql, haskell, hcl, heex, html, json, julia, luau, make, markdown, nix, objc, ocaml, perl, powershell, proto, r, scala, scss, solidity, sql, svelte, toml, vue, yaml, zig |

Diagnostics, each only where it is certain: syntax errors in every language; a call with the wrong
number of arguments in python, tsx, typescript; a member the class does not have in tsx, typescript.
ulsp is not a type checker.

<!-- /languages -->

Files, imports and queries of each one: [docs/plugins/languages.md](docs/plugins/languages.md).

An uncertain reference is kept as a candidate and marked `(heuristic)`, never passed off as
certain. Adding a language is a grammar pin, a `plugin.lua` and query files, no C++:
[docs/plugins/authoring.md](docs/plugins/authoring.md).

## Documentation

| Read                                                                 | For                                                           |
| -------------------------------------------------------------------- | ------------------------------------------------------------- |
| [`docs/spec.md`](docs/spec.md)                                       | the full scope contract — goals, non-goals, build phases      |
| [`docs/research/things-to-know.md`](docs/research/things-to-know.md) | the pitfalls already paid for by other people's shipped bugs  |
| [`docs/graph-lite/`](docs/graph-lite/README.md)                      | the library, written as if it already stood alone             |
| [`docs/engine/`](docs/engine/README.md)                              | position encoding, filesystem-change handling, daemon design  |
| [`docs/plugins/authoring.md`](docs/plugins/authoring.md)             | teaching it a new language                                    |
| [`CLAUDE.md`](CLAUDE.md)                                             | how this repo is worked on — read it before your first change |

## Contributing

Read [`CONTRIBUTING.md`](CONTRIBUTING.md), then [`CLAUDE.md`](CLAUDE.md). PR titles
are conventional commits (`feat: …`, `fix: …`): they become the changelog. Plugins
for languages outside the official set need no approval and no place in this
repo; a complete one to copy, with its test:
[docs/plugins/authoring.md](docs/plugins/authoring.md#a-community-plugin-end-to-end).

## License

The engine is [Apache-2.0](LICENSE). **graph-lite is [MIT](graph-lite/LICENSE)** and
versioned independently, deliberately: embedding a single header should never
require thinking about the license of the thing that happened to grow it.
