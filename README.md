<h1 align="center">Universal LSP</h1>

<p align="center"><strong>One static binary. Code intelligence for 52 languages. For editors over LSP, for agents over MCP.</strong></p>

<p align="center">
  <a href="docs/spec.md">spec</a> ·
  <a href="docs/README.md">docs</a> ·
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
  <a href="docs/plugins/languages.md"><img alt="52 languages" src="https://img.shields.io/badge/languages-52-blue"></a>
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

> **Status:** pre-1.0; released versions are in the badges above and the
> [changelog](CHANGELOG.md). As of 2026-12, Tier 3 (types) covers Lua, Python,
> TypeScript and TSX, and unresolved calls are reported as candidates, marked
> `(heuristic)`. `1.0.0` follows the cutover described in
> [releasing.md](docs/engine/releasing.md#the-path-to-100).

## Install

Each tagged release ships a static `ulsp` binary for `linux-x64`, `linux-arm64`,
`darwin-arm64`, `darwin-x64` and `windows-x64`, signed (minisign + cosign) with
checksums and an SBOM. Nothing else needs to be installed. Until the release
badge above shows a version, [build from source](#build-from-source).

```bash
# Linux / macOS: ~/.local/bin/ulsp, no sudo, sha256-checked
curl -fsSL https://github.com/developerz-ai/universal-lsp/releases/latest/download/install.sh | sh
# Windows (PowerShell)
irm https://github.com/developerz-ai/universal-lsp/releases/latest/download/install.ps1 | iex
# npm: nothing to install, ideal in an MCP client config
npx -y @developerz.ai/ulsp serve --mcp --no-daemon
# Homebrew
brew install developerz-ai/tap/ulsp
# Scoop
scoop install https://github.com/developerz-ai/universal-lsp/releases/latest/download/ulsp.json
# Debian/Ubuntu, Fedora/RHEL: the .deb / .rpm attached to each release
sudo apt install ./ulsp_X.Y.Z_amd64.deb     # or: sudo dnf install ./ulsp-X.Y.Z-1.x86_64.rpm
# A container, with your project as the workspace
docker run --rm -i --network none -v "$PWD:/work:ro" -w /work ghcr.io/developerz-ai/ulsp:vX.Y.Z
```

Then register it with your agent or editor, and keep it current:

```bash
ulsp install --client claude    # or codex, cursor, opencode, zed, vscode; --dry-run shows the diff
ulsp update                     # verified (minisign + sha256), atomic; --rollback undoes it
```

A binary from 0.2.1 or earlier spells that verb `ulsp self-update`: use the old
spelling once to get onto a newer release, and again after a `--rollback` that
lands on such a binary.

`ulsp serve` and the daemon never touch the network. Three things do, each only
because you asked: `ulsp update`; `ulsp plugin install` and `ulsp plugin update`,
which fetch plugin archives ([docs/engine/cli.md](docs/engine/cli.md)); and the
update notice, off until `ulsp update --notice on`, which then checks GitHub at
most once a day after an interactive command such as `ulsp --version`. Channels,
update policy, verification and rollback:
[docs/engine/distribution.md](docs/engine/distribution.md). How a
release is cut and signed: [docs/engine/releasing.md](docs/engine/releasing.md).

Something broke? `ulsp report` writes one file — the build, the crash and its stack,
counts; no source and no names of yours — and prints the address of the issue form,
filled in, and the `gh issue create` command that files it. It sends nothing ([what is in it](docs/engine/crash-reports.md)).

## What it answers

Real output, from this repository's own index:

```console
$ ulsp search debounce coalesce --limit 4
4 matches for "debounce coalesce"
  class      DebounceConfig               engine/include/engine/watch/debounce.hpp:27  #1f9d82
  class      Debouncer                    engine/include/engine/watch/debounce.hpp:53  #a85aea
  function   Config::debounce             engine/include/engine/workspace/config.hpp:65  #5d454a
  function   Debouncer::Debouncer         engine/include/engine/watch/debounce.hpp:58  #fc1fe4

$ ulsp impact graph_lite_save --depth 2 --limit 8
impact of 1 changed symbols (depth 2): 8 dependents in 7 files, 3 tests (truncated)
  changed  function   graph_lite_save              graph-lite/include/graph-lite/persist.h:45  #bac295
  1 calls_candidate        function   write_checkpoint             engine/src/cache/checkpoint.cpp:211  #b16980  (heuristic)
  1 calls_candidate        function   run                          graph-lite/bench/load_bench.cpp:95  #e399b0  (heuristic)
  1 calls_candidate        method     graph_lite::Graph::save      graph-lite/include/graph-lite.hpp:238  #cc1eeb  (heuristic)
  1 calls_candidate        function   main                         graph-lite/tests/standalone_smoke_test.cpp:58  #5a809b  (heuristic)
  1 calls_candidate        function   TEST                         tests/graph-lite/batch_test.cpp:202  #783bb5  (heuristic)
  1 calls_candidate        function   TEST                         tests/graph-lite/batch_test.cpp:386  #049108  (heuristic)
  1 calls_candidate        function   TEST                         tests/graph-lite/batch_test.cpp:427  #7775ce  (heuristic)
  1 calls_candidate        function   TEST                         tests/graph-lite/coordination_test.cpp:97  #b63889  (heuristic)
files:
  engine/src/cache/checkpoint.cpp
  graph-lite/bench/load_bench.cpp
  graph-lite/include/graph-lite.hpp
  graph-lite/include/graph-lite/persist.h
  graph-lite/tests/standalone_smoke_test.cpp
  tests/graph-lite/batch_test.cpp
  tests/graph-lite/coordination_test.cpp
tests:
  graph-lite/tests/standalone_smoke_test.cpp
  tests/graph-lite/batch_test.cpp
  tests/graph-lite/coordination_test.cpp
```

`#1f9d82` is a handle: pass it back instead of a name and the answer cannot land
on a different symbol of the same name. Every verb takes `--json`; `ulsp affected`
prints the test files a diff reaches, one per line, for CI. All verbs:
[docs/engine/cli.md](docs/engine/cli.md). The MCP tools give agents the same
answers: [docs/engine/mcp.md](docs/engine/mcp.md).

## Numbers

Measured on a 22.6k-file, 365k-symbol repository, on a loaded 16-core box (not
the 4-core reference box, so read them as a trend). Method, the full table and
the gaps: [docs/engine/performance.md](docs/engine/performance.md).

| Metric                             | Measured        | Target            |
| ---------------------------------- | --------------- | ----------------- |
| Cold index                         | 11.6 s          | 1M LOC in ≤ 8 s   |
| No-op `sync`                       | 100 ms          | ≤ 200 ms          |
| Warm CLI `search` / `impact`       | 180 ms / 190 ms | ≤ 250 ms          |
| One save → index settled, p50, p99 | 4.0 ms, 73 ms   | ≤ 20 ms, ≤ 100 ms |
| Daemon memory while integrating    | 1.9 GB          | ≤ 150 MB / 1M LOC |

Memory is the open one, and performance.md says why.

## How it compares

|                   | Universal LSP                                                   | [codegraph](https://github.com/colbymchenry/codegraph) | [Serena](https://github.com/oraios/serena)         | [Universal Ctags](https://github.com/universal-ctags/ctags) |
| ----------------- | --------------------------------------------------------------- | ------------------------------------------------------ | -------------------------------------------------- | ----------------------------------------------------------- |
| Ships as          | one static C++ binary                                           | TypeScript on a bundled Node, Rust parsing kernel      | an MCP server that drives language servers         | one C binary                                                |
| Needs at run time | nothing                                                         | `git` (it shells out to list files)                    | a language server per language                     | nothing                                                     |
| Answers           | definitions, references, call and import graph, impact, paths   | the same class: explore, callers, callees, impact      | symbol lookup, references, symbol-addressed edits  | definitions (a tags file)                                   |
| How it resolves   | declared per-language rules; the rest kept as marked candidates | name-matching heuristics                               | each language's own server: the most accurate here | no resolution: names only                                   |
| Languages         | 52: 16 with lexical scopes, 36 at tags level                    | about 31 grammars, plus Vue, Svelte, Astro, Liquid     | those with a language server it supports           | well over 100                                               |
| Storage           | graph-lite: CSR adjacency, mmap                                 | one SQLite file, FTS5                                  | the language servers' own                          | a flat text file                                            |
| Speaks            | LSP, MCP, CLI                                                   | MCP, CLI                                               | MCP                                                | CLI                                                         |
| Maturity          | pre-1.0, released                                               | released, in daily use                                 | released, in daily use                             | decades                                                     |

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

| Tier                  | Gives you                                                    | Driven by                                                     |
| --------------------- | ------------------------------------------------------------ | ------------------------------------------------------------- |
| **1 — Syntax**        | highlighting, folding, outline, bracket matching             | a tree-sitter grammar reference + query files                 |
| **2 — Structure**     | go-to-definition, find-references, rename, workspace symbols | declarative scope/binding rules + optional pure Lua callbacks |
| **3 — Semantics**     | type-aware hover, type diagnostics, semantic completion      | declarative type rules over a shared native unification core  |
| **4 — Relationships** | call graphs, import graphs, impact radius, call paths        | Tier 2/3 output materialised into graph-lite                  |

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

52 languages and formats are compiled into the binary. As of 2026-12, sixteen
are at T2 (lexical scopes on top of tags): C, C++, C#, Elixir, Go, Java,
JavaScript, Kotlin, Lua, PHP, Python, Ruby, Rust, Swift, TSX, TypeScript. The
other 36 give highlights, outline, and definitions and references from tags
queries.
The table, generated from the plugin registry:
[docs/plugins/languages.md](docs/plugins/languages.md).

Adding a language is a grammar pin, a `plugin.lua` and query files, no C++:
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
