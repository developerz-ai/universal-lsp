<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/logo-dark.svg">
    <img src="assets/logo.svg" alt="ulsp logo: the letter u, drawn as three connected graph nodes" width="112">
  </picture>
</p>

<h1 align="center">ulsp</h1>

<p align="center"><strong>Where is this defined, what uses it, what breaks if I change it: answered from an index of your code.</strong></p>

<p align="center">Maintained by <a href="https://www.developerz.ai">developerz.ai</a></p>

<p align="center">
  <a href="https://github.com/developerz-ai/universal-lsp/actions/workflows/ci.yml"><img alt="CI" src="https://github.com/developerz-ai/universal-lsp/actions/workflows/ci.yml/badge.svg?branch=main"></a>
  <a href="https://github.com/developerz-ai/universal-lsp/releases/latest"><img alt="ulsp release" src="https://img.shields.io/github/v/release/developerz-ai/universal-lsp?filter=v*&label=ulsp"></a>
  <a href="https://www.npmjs.com/package/@developerz.ai/ulsp"><img alt="npm version" src="https://img.shields.io/npm/v/%40developerz.ai%2Fulsp"></a>
  <a href="docs/plugins/languages.md"><img alt="53 languages" src="https://img.shields.io/badge/languages-53-blue"></a>
  <a href="LICENSE"><img alt="Engine license: Apache-2.0" src="https://img.shields.io/badge/engine-Apache--2.0-green"></a>
</p>

`ulsp` is a program that indexes a repository into a graph of its symbols and the calls, imports
and references between them, and keeps it current as files change. Coding agents ask it over MCP,
editors over LSP, people and CI on the command line. It is one file that reads 53 languages by
itself: no language server to install, and your code stays on your machine. **It is production
ready**: [what stands behind that](#tested-on-real-projects).

**`ulsp` is the program. Universal LSP (`universal-lsp`) is this repository, where it is made.**

Point your AI at this repository: it finds everything in
[llms.txt](https://raw.githubusercontent.com/developerz-ai/universal-lsp/main/llms.txt).

## For everyone who works on your repository

Put this into `.mcp.json` at the root of your repository and commit it. `ulsp install --project`
writes it for you.

```json
{
  "mcpServers": {
    "ulsp": {
      "type": "stdio",
      "command": "sh",
      "args": [
        "-c",
        "command -v ulsp >/dev/null && exec ulsp serve --mcp; exec $(command -v bunx >/dev/null && echo bunx || echo npx -y) @developerz.ai/ulsp@latest serve --mcp"
      ]
    }
  }
}
```

An agent that reads `.mcp.json`, as Claude Code does, then starts ulsp for whoever opens the
repository. What that takes on their machine:

| They have            | What happens                                                                               |
| -------------------- | ------------------------------------------------------------------------------------------ |
| ulsp                 | it starts in milliseconds, without a network                                               |
| Bun, or Node 18      | the newest release is fetched from npm and started: about 1 s with Bun, 3 to 5 s with Node |
| none of them         | it does not start (`npx: not found`): [install ulsp](#install), which needs neither        |
| Windows without `sh` | it does not start: [what to do](docs/engine/distribution.md#windows)                       |

The first question builds the index. The tool to start with is `explore`: a question or symbol
names in; definitions, callers, tests and source out.

## A first answer in under a minute

```bash
curl -fsSL https://github.com/developerz-ai/universal-lsp/releases/latest/download/install.sh | sh
cd your-project
ulsp init                                 # indexes it, into ~/.cache/ulsp
ulsp explore "a name, or a question"      # definitions, callers, tests and source in one answer
ulsp install --client claude              # your own agent asks it in every project; restart it
```

The script puts one checksum-verified file in `~/.local/bin`, without sudo, and says so if that
is not on your `PATH`. `--client` is `claude`, `codex`, `cursor`, `opencode`, `zed` or `vscode`;
`--dry-run` shows the diff, `ulsp uninstall --client claude` takes it out again. By hand, a client's
command is `ulsp serve --mcp`, an editor's `ulsp serve --lsp` ([setup per editor](docs/engine/lsp.md)).
Instructions to paste into `CLAUDE.md` or `AGENTS.md`: [packaging/agents](packaging/agents/README.md).

More: [docs](docs/README.md) · [what 1.x promises](docs/engine/stability.md) ·
[languages](docs/plugins/languages.md) · [write a plugin](docs/plugins/authoring.md) ·
[graph-lite](docs/graph-lite/README.md) · [spec](docs/spec.md) · [changelog](CHANGELOG.md)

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

<a href="https://github.com/developerz-ai/universal-lsp/pkgs/container/ulsp"><img alt="Container image on GHCR" src="https://img.shields.io/badge/ghcr.io-developerz--ai%2Fulsp-blue?logo=docker&logoColor=white"></a>

An install by script then keeps itself up to date: once a day a session looks for a release that is a
day old, verifies it and installs it for the next one. `ulsp update --auto off` turns that off,
`ulsp update` does it now, `ulsp update --rollback` undoes it. A package is updated by its manager.
Every channel, and how to verify a download by hand:
[distribution.md](docs/engine/distribution.md). What 1.x keeps stable, how to come from 0.x, how to
go back and how to remove everything: [stability.md](docs/engine/stability.md).

**`ulsp serve` and the daemon never touch the network**, and nothing sends your code anywhere. What
does connect: the daily update, a process of its own that asks GitHub for the list of releases;
`ulsp update`; `ulsp plugin install` and `ulsp plugin update`; and the update notice, off until
`ulsp update --notice on`. A guard in the build keeps it so ([SECURITY.md](SECURITY.md#the-network)).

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
impact of 1 changed symbol (depth 3): 2 dependents in 3 files; tests: 1 proven
  changed  function   open_store                   pkg/store.py:6  #698d88
  1 calls                  function   serve                        pkg/service.py:4  #8491ac
  2 calls                  function   test_serve                   tests/test_service.py:4  #3059fb
risk: low (fan-in 1, public API no, tests 1 proven)
files:
  pkg/service.py
  pkg/store.py
  tests/test_service.py
tests: 1 proven
  tests/test_service.py
  a wider list of tests to run: `ulsp affected`
unexplained: looked for in tests alone, for 1 changed name: `relations` lists the other uses no edge explains
$ ulsp path src/main.ts:main defaults
2 hops from src/main.ts:main to defaults
                         function   main                         src/main.ts:4  #3fd5ab
  calls                  function   parseConfig                  src/config.ts:2  #ca17fc
  calls                  function   defaults                     src/config.ts:6  #4db975
```

<!-- /answers -->

`#ca17fc` is a handle: pass it back instead of a name and the answer cannot land
on a different symbol of the same name. Every question takes `--json`; `ulsp affected`
prints the test files to run for a diff, one per line, for CI. All verbs:
[docs/engine/cli.md](docs/engine/cli.md). The MCP tools give agents the same
answers: [docs/engine/mcp.md](docs/engine/mcp.md).

## Numbers

<!-- numbers: made of bench/baselines/django.json by scripts/readme.test.ts -->

Django, 0.49 million lines, on a shared GitHub runner:

| Metric                                            | Measured | Ceiling  |
| ------------------------------------------------- | -------- | -------- |
| Index it from nothing                             | 4.1 s    |          |
| The same, per million lines                       | 8.4 s    | ≤ 12.0 s |
| `ulsp sync` with nothing changed                  | 54 ms    | ≤ 200 ms |
| `ulsp search`, a new process                      | 71 ms    | ≤ 250 ms |
| `ulsp impact`, a new process                      | 87 ms    | ≤ 250 ms |
| One save until the daemon answers with it, median | 29 ms    | ≤ 40 ms  |
| Daemon memory per million lines                   | 34 MB    | ≤ 150 MB |
| Index on disk, against the source                 | 0.47×    | ≤ 0.50×  |

<!-- /numbers -->

Source: [`bench/baselines/django.json`](bench/baselines/django.json), the pins each release is
measured against. Method, larger repositories and the gaps:
[docs/engine/performance.md](docs/engine/performance.md).

## What makes it fast

**It works on many cores, for many agents at once.**

- A first index parses and reads files on every core, or on as many as a container's limit or
  `ULSP_MAX_THREADS` allows, at a low priority, so that your other work goes first.
- One question that has to read thousands of files is split over several threads. The answer is the
  one that a single thread gives.
- One daemon serves every editor and agent on the machine. Each question reads an unchanging
  snapshot of the index, so questions are answered side by side, and while files are being indexed:
  an answer that lacks some says `partial`. A busy project does not hold up the answers of another.

**It is written for the processor.** Where a number stands, it was measured when the change went in:

| Technique                                                                                               | What for                                                                 | What it gave when it went in                                         |
| ------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------ | -------------------------------------------------------------------- |
| [Compressed sparse rows](docs/graph-lite/README.md#storage)                                             | an edge is 32 bytes for both directions, and neighbours lie side by side | graph walks 2.1× as fast as the store before it                      |
| [Software prefetch](graph-lite/src/prefetch.hpp)                                                        | scattered reads are asked for some 48 entries ahead                      | PageRank 1,700 → 1,100 ms                                            |
| [2 MiB memory pages](graph-lite/src/huge_pages.hpp)                                                     | fewer page faults and TLB misses on large arrays                         | PageRank 1,140 → 600 ms                                              |
| [Direction-optimizing search](graph-lite/src/algo_reach.cpp)                                            | a breadth-first walk turns round when most of the graph is reached       |                                                                      |
| [Rank bitmaps](graph-lite/src/id_rank.cpp)                                                              | from an id to its row with one `popcount` and no hash table              |                                                                      |
| [Eight bytes at a time](analysis/src/search/posting_bytes.hpp) in a 64-bit word                         | saved search lists are checked without decoding them                     | with three more changes, a search −44%                               |
| [Bit sets for each letter](analysis/src/search/fuzzy.cpp)                                               | fuzzy search looks only where the letter is                              | with its new lists, median 5.0 → 2.9 ms                              |
| [An own query matcher](docs/engine/performance.md#measured-what-reading-a-file-costs-2026-12-28)        | tree-sitter queries pass by the nodes that no pattern is about           | with two more changes, 5 to 20% fewer instructions to read a project |
| [An arena for each job](engine/src/core/arena.cpp), and mimalloc                                        | thousands of small allocations are freed at once                         |                                                                      |
| [Memory-mapped graph](docs/graph-lite/persistence.md)                                                   | it is read where it lies, without a copy of it                           |                                                                      |
| [Link-time optimization](cmake/ReleaseStatic.cmake) for x86-64-v2 and armv8                             | one static binary, optimized as a whole                                  |                                                                      |
| [A profile for the compiler](docs/engine/performance.md#measured-a-profile-for-the-compiler-2026-12-30) | it knows which branches are taken and which functions are hot            | 15 to 20% less CPU to index a project, and a binary 3% smaller       |

There is no hand-written AVX in it. That was measured too, and
[no loop it fits is a tenth of the work around it](docs/engine/performance.md#measured-the-hot-loops-of-a-warm-query-a-save-and-a-cold-index-2026-12-16).

## Tested on real projects

ulsp is production ready. What you build on stays as it is until 2.0
([what 1.x promises](docs/engine/stability.md)), more than 10,000 tests pass before a release, the
suites run on Linux, macOS and Windows, and every release is signed. graph-lite, the library under
it, has its own version and is still 0.x.

Before a release ulsp is run on 22 large public repositories, each at one commit: Rails, Django,
Kubernetes, VS Code, TypeScript, Bun, Spark, Flutter, Godot, Redis and twelve more. It indexes each
from nothing and is asked what an agent asks; the answers are held against the
projects' own source, and beside the last release's. What came out, right and wrong, and how to
repeat it on any version: [docs/engine/real-projects.md](docs/engine/real-projects.md).

In seven more a compiler's own index says what every edge has to be:
[how many ulsp gets right](docs/engine/real-projects.md#held-to-a-compiler).

## How it compares

- **With language servers:** each serves its own language. ulsp is one process for all of them,
  needs none installed, reads edits straight from disk with no editor open, and answers for the
  whole repository. Where a compiler-grade answer matters, theirs is the more precise.
- **With another code graph over MCP:** one static binary with no runtime and no telemetry. It says
  `partial` when an answer is, and marks what it only guessed. Measured below, with where the other
  is ahead; [coming from CodeGraph](docs/engine/coming-from-codegraph.md).

<!-- compared: made of docs/engine/compared-with-codegraph.md by scripts/readme.test.ts -->

ulsp 1.5.0 and [CodeGraph](https://github.com/colbymchenry/codegraph) 1.6.7, on six of the seven
repositories CodeGraph's own README measures itself on. Measured 2026-12-28 on one machine with 4 processors.
The better one of a row is bold, where the difference is more than a tenth. The last two rows are of ulsp 1.6.0 and
2026-12-29, on six projects of which two are the same.

| What                                                         | ulsp                 | CodeGraph         |
| ------------------------------------------------------------ | -------------------- | ----------------- |
| Memory with six projects open, already indexed               | **269 MB**           | 1,049 MB          |
| First answer from no index, smallest project to largest      | **0.37 s to 6.02 s** | 2.02 s to 29.66 s |
| Processor time until that answer, on Django                  | **16.6 s**           | 87.3 s            |
| Processor time until that answer, on Alamofire               | 10.4 s               | **7.7 s**         |
| Answers on Gin by the time of CodeGraph's first              | **986**              | 1                 |
| Search once everything is indexed                            | **0.4 ms**           | 1.3 ms            |
| Explore once everything is indexed                           | 9.0 ms               | **7.4 ms**        |
| Who calls this? once everything is indexed                   | 2.0 ms               | **0.9 ms**        |
| Six agents at once, 348 questions                            | 0.55 s               | 0.57 s            |
| Files that call a function, found, all six projects together | 89.6 %               | 84.6 %            |
| Files named that do not use it                               | **2.3 %**            | 5.7 %             |

**Where CodeGraph is ahead:** once everything is indexed, it lists callers and explores faster for one agent. For
six that ask at once the two are level. On Alamofire it needs less processor time for its index, which has a
quarter of the files. It also lists its uses without being asked, where ulsp leaves out the ones it only guessed
(`--allow-heuristic` lists those, and was on here, but for the last two rows). On three of the six projects it finds more
of the calling files, and on questions that had not come up while ulsp was built the two are level.

<!-- /compared -->

How it was measured, and what it does not show:
[compared with CodeGraph](docs/engine/compared-with-codegraph.md).

It never spawns, proxies to or depends on another server: each language is a set of declarative Lua
rules over a tree-sitter grammar, compiled into the binary. A language with thin rules gives fewer
answers, never a "not installed" error.

|                   | ulsp                                                            | [codegraph](https://github.com/colbymchenry/codegraph) | [Serena](https://github.com/oraios/serena)         | [Universal Ctags](https://github.com/universal-ctags/ctags) |
| ----------------- | --------------------------------------------------------------- | ------------------------------------------------------ | -------------------------------------------------- | ----------------------------------------------------------- |
| Ships as          | one static C++ binary                                           | TypeScript on a bundled Node, Rust parsing kernel      | an MCP server that drives language servers         | one C binary                                                |
| Needs at run time | nothing                                                         | `git` (it shells out to list files)                    | a language server per language                     | nothing                                                     |
| Answers           | definitions, references, call and import graph, impact, paths   | the same class: explore, callers, callees, impact      | symbol lookup, references, symbol-addressed edits  | definitions (a tags file)                                   |
| How it resolves   | declared per-language rules; the rest kept as marked candidates | name-matching heuristics                               | each language's own server: the most accurate here | no resolution: names only                                   |
| Languages         | [the table below](#languages)                                   | 35 in its own table, some with no plugin here          | those with a language server it supports           | well over 100                                               |
| Storage           | graph-lite: CSR adjacency, mmap                                 | one SQLite file, FTS5                                  | the language servers' own                          | a flat text file                                            |
| Speaks            | LSP, MCP, CLI                                                   | MCP, CLI                                               | MCP                                                | CLI                                                         |
| Maturity          | production ready; [a 1.x contract](docs/engine/stability.md)    | released, in daily use                                 | released, in daily use                             | decades                                                     |

Where the others are ahead: Serena's answers come from real compilers' front
ends, so where a language server exists they are more precise than rule-based
resolution; ctags covers more languages; codegraph and Serena are shipped
products with users. What this project adds is the combination in the first
column. codegraph's language count is its README's at 1.6.7. Sources and measurements for the rest
of the codegraph, Serena and ctags rows:
[research notes](docs/plans/2026/12/07/101-finish-engine-replace-codegraph/research.md).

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
breaks if I change this_ — answered from a graph that is already there, not by opening
one file after another.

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
how to install it. On mise-managed fleet boxes, see the
[fleet setup instructions](CONTRIBUTING.md#fleet-setup-with-mise) for selecting Bun
in your shell before running `bin/check`.

## graph-lite, on its own

<a href="https://github.com/developerz-ai/universal-lsp/releases?q=graph-lite"><img alt="graph-lite release" src="https://img.shields.io/github/v/release/developerz-ai/universal-lsp?filter=graph-lite-v*&label=graph-lite"></a>
<a href="graph-lite/LICENSE"><img alt="graph-lite license: MIT" src="https://img.shields.io/badge/graph--lite-MIT-green"></a>

The graph lives in **graph-lite**, an embeddable property-graph library with a C ABI
(`graph-lite.h`, header-only C++ over it in `graph-lite.hpp`, any FFI from Ruby, JS, Python,
Rust or Go). It has its own version and MIT license, knows nothing about code
([guards keep it that way](docs/architecture/graph-lite-boundary.md)) and builds alone:

```bash
cmake -S graph-lite -B build/graph-lite -G Ninja
cmake --build build/graph-lite
```

API and data model: [`docs/graph-lite/README.md`](docs/graph-lite/README.md) ·
why C: [ADR 0004](docs/architecture/decisions/0004-graph-lite-c-abi.md).

## Languages

<!-- languages: made of docs/plugins/languages.md by scripts/readme.test.ts -->

53 languages and formats are compiled into the binary:

| Tier        | Adds                                                              | Count | Languages                                                                                                                                                                                                                                             |
| ----------- | ----------------------------------------------------------------- | ----- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `semantics` | types: `x.m()` through what `x` is                                | 14    | c, csharp, go, java, javascript, kotlin, lua, php, python, ruby, rust, swift, tsx, typescript                                                                                                                                                         |
| `structure` | lexical scopes and imports                                        | 3     | cpp, elixir, scala                                                                                                                                                                                                                                    |
| `syntax`    | symbols, outline, highlighting; references by name, as candidates | 36    | astro, bash, clojure, cmake, css, dart, dockerfile, elm, erb, erlang, gdscript, graphql, haskell, hcl, heex, html, json, julia, luau, make, markdown, nix, objc, ocaml, perl, powershell, proto, r, scss, solidity, sql, svelte, toml, vue, yaml, zig |

Diagnostics, each only where it is certain: syntax errors in every language; a call with the wrong
number of arguments in python, tsx, typescript; a member the class does not have in tsx, typescript.
ulsp is not a type checker.

<!-- /languages -->

Files, imports and queries of each one: [docs/plugins/languages.md](docs/plugins/languages.md).

An uncertain reference is kept as a candidate and marked `(heuristic)`, never passed off as
certain. Adding a language is a grammar pin, a `plugin.lua` and query files, no C++:
[docs/plugins/authoring.md](docs/plugins/authoring.md).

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

## Maintainer

Universal LSP and graph-lite are built and maintained by
[developerz.ai](https://www.developerz.ai). Bugs and ideas:
[issues](https://github.com/developerz-ai/universal-lsp/issues) and
[discussions](https://github.com/developerz-ai/universal-lsp/discussions); vulnerabilities:
[SECURITY.md](SECURITY.md).
