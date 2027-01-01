# analysis/

The translation layer. Turns tree-sitter output and a plugin's Tier 2/3 rules into
calls against graph-lite's generic API: a "symbol" becomes a node with a caller-
defined type tag, "calls" becomes a typed directed edge.

**This is the only place in the repository where both vocabularies may meet.**
Everything LSP-shaped stops here on the way down; everything graph-shaped stops
here on the way up. See
[`../architecture/graph-lite-boundary.md`](../architecture/graph-lite-boundary.md).

> Shipped: parsing and per-file extraction (FileFacts), cross-file resolution
> and graph materialization (plan 101 slice 10), the symbol index, search and
> ranking (slice 11), Tier 3 types for TypeScript and Lua (slice 20).

## Dependencies

`ulsp_analysis` links `ulsp::engine` (the runtime core: errors, arena, hash,
cancellation), the tree-sitter runtime + grammars, `ankerl::unordered_dense`
(every flat map, hashed with XXH3 through `support/strings.hpp`) and yyjson
(build files read as data). The direction is
engine → analysis → daemon/cli (`scripts/lib/affected.ts` `DEPENDENTS`); the
engine core never includes an analysis header. The engine core does not link
tree-sitter, so tree-sitter's owner aliases (`Handle<TSTree, ts_tree_delete>`, …)
live in `analysis/include/analysis/parse/ts_handles.hpp`, beside the library's
include, rather than in `engine/core/handles.hpp`.

## Layout

| Path                                  | Job                                                                                                                                                                                                               |
| ------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `parse/parser_pool`                   | One `TSParser` + `TSQueryCursor` per thread; the stop_token is checked in tree-sitter's progress callback                                                                                                         |
| `parse/language_registry`             | Language = grammar + `ExtractionRules`; detection (override → extension → shebang → modeline; a file none of them tells, `#include "x.def"` of a C or C++ file does: `resolve/included_text`); lazy query compile |
| `official_languages`                  | What the build reads from the plugins (detection, query files, tier, rules part of the version); each plugin loads on use                                                                                         |
| `parse/analyzed_queries`              | tree-sitter's analysis of every official query, made by the build: a process compiles one without it, a hundred times faster                                                                                      |
| `parse/extraction_text`               | The query texts of a language's extraction, composed of its tags.scm, facts query and the extractor's own patterns                                                                                                |
| `parse/extractor_version`             | What a file's cached facts are keyed by beside its bytes: queries, rules, grammar, engine version                                                                                                                 |
| `parse/query_runner` · `locals`       | Predicates/directives tree-sitter leaves to the host; match limit ⇒ `partial`; `#is-not? local`                                                                                                                   |
| `parse/injections`                    | Embedded languages; guest trees parse the host text over included ranges, so offsets are host offsets                                                                                                             |
| `parse/interactive_tree`              | Open-document tree: incremental reparse of error-free text, full reparse of a tree with an error, every 50 edits and on save                                                                                      |
| `parse/rooted_patterns`               | Query patterns that start at the tree's root, divided off to run with the cursor kept at the root's depth                                                                                                         |
| `parse/route_patterns`                | The patterns of routes, divided off into a query run only on files whose text can hold one                                                                                                                        |
| `parse/parent_cache`                  | A node's parent off a cursor that stays where the last question left it, not a walk from the root                                                                                                                 |
| `parse/tree_walk`                     | Every node of a tree, once; who needs something of each (prose, C++'s scopes, Rust's macro calls) joins a walk that is there                                                                                      |
| `extract/file_facts` · `collector`    | `(bytes, language) → FileFacts`, struct-of-arrays, arena scratch                                                                                                                                                  |
| `extract/rules` · `rules_from_plugin` | What a language adds to `tags.scm`, compiled from its plugin (`plugins/<lang>/`); no per-language C++ data                                                                                                        |
| `extract/symbol_key`                  | ADR 0009 key, no range; `#xxxxxx` handles                                                                                                                                                                         |
| `extract/facts_cache`                 | `(content XXH3-128, extractor version)` → FileFacts, LRU                                                                                                                                                          |
| `extract/skip_policy`                 | > 4 MiB, minified or binary ⇒ `unparsed` with a reason                                                                                                                                                            |
| `extract/lexical_hints`               | Receivers (`x` in `x.m()`) and type bindings (`x = new Foo()`, `x: Foo`, `Foo x`) read off the bytes                                                                                                              |
| `graph/vocabulary`                    | Node/edge kinds → fixed graph-lite tags; provenance values                                                                                                                                                        |
| `graph/graph_sink`                    | The only graph-lite caller: RAII handle, one write bracket per file                                                                                                                                               |
| `graph/materializer`                  | FileFacts ⇒ nodes diffed by symbol key; resolved edges ⇒ edges diffed per owning file                                                                                                                             |
| `graph/code_graph`                    | resolver + materializer + sink, driven by upsert / remove / settle                                                                                                                                                |
| `resolve/*`                           | P1 imports, qualified names, lookup, P1.5 receivers, reverse names, synthesized test edges                                                                                                                        |
| `index/symbol_table` · `interval`     | SoA columns per definition; `file:line` → innermost enclosing definition                                                                                                                                          |
| `search/*` · `rank/*`                 | Query parsing, trigram + prefix + fuzzy + BM25 candidates, one scoring formula, PageRank                                                                                                                          |
| `types/*`                             | Tier 3: rule tables, constraint generation, the solver, hover/inlay answers, FileFacts annotation                                                                                                                 |

## Extraction rules

Extraction runs the plugin's `tags.scm` (the grammar's when the plugin has
none), then its `facts.scm`, in one capture vocabulary (documented in `extract/rules.hpp`): definitions,
references with a context (call, read, write, type, import, inherit,
instantiate, decorate), imports, test markers, plugin-declared string literals.
When both report the same definition, the rules' kind wins; within one query the kind
that says more does (`def_kind_rank`). What each construct is, in every language:
[kinds.md](../plugins/kinds.md). Qualified names
come from the nesting of definition nodes, or an explicit `@qualifier` (Go
receivers, Rust `impl` types, C++ `Foo::`). Goldens:
`tests/analysis/fixtures/<language>/`, regenerated with `bin/dev golden`.

Known gaps: Go imports bind no name unless
aliased; doc comments are found only where `tags.scm` (or the rules) anchor them;
Vue/Svelte/ERB injections wait for their grammars.

A document's snippets are extracted into its own facts, and `FileFacts::snippets` keeps
the language of each: a name in one resolves only to one of the same language, and never
for certain to another document's.

## What a file costs, and the nets under it

Measured by `tests/analysis/extract_bench.cpp` (`build/perf/tests/analysis/analysis_extract_bench
[megabytes] [language ...]`): each language's golden fixture repeated to 0.9 MiB, CPU time of
one thread, best of 5, MB/s per core. `--only=parse|tags|rules` runs one column, for
callgrind.

| Language   | parse | tags-only | with rules |
| ---------- | ----: | --------: | ---------: |
| typescript |  2.51 |      1.07 |       0.71 |
| tsx        |  2.55 |      1.13 |       0.67 |
| javascript |  2.45 |      1.33 |       0.71 |
| python     |  2.67 |      1.13 |       0.91 |
| go         |  2.60 |      1.20 |       1.00 |
| rust       |  2.81 |      1.31 |       1.09 |
| c          |  1.77 |      1.16 |       0.89 |
| cpp        |  1.47 |      0.92 |       0.82 |
| java       |  3.39 |      1.48 |       1.30 |
| ruby       |  1.77 |      0.79 |       0.57 |
| csharp     |  1.42 |      0.92 |       0.37 |
| php        |  2.44 |      1.28 |       1.24 |
| kotlin     |  0.49 |      0.40 |       0.40 |
| swift      |  0.69 |      0.50 |       0.50 |
| elixir     |  1.48 |      0.96 |       0.77 |

2026-12-14, `perf` preset (Release), an 8-core dev box shared with other builds — the
absolute numbers are low for it; the ratios between columns are what to read. `tags-only`
is the plugin's `tags.scm` without its facts query, and still runs Tier 3 where the
language has type rules. Lua is left out: its fixture repeated is not Lua (a second
`return` at top level), and tree-sitter's recovery from that is what the row would time
(0.05 MB/s).

Instruction counts are the stable comparison (callgrind, TypeScript, 0.15 MiB, one
extraction, parse included):

|                                   | before | after |
| --------------------------------- | -----: | ----: |
| the parse                         |  230 M | 230 M |
| with rules                        | 1004 M | 849 M |
| — tree-sitter's cursor, all walks |  596 M | 445 M |
| — the locals walk among them      |  175 M | 175 M |
| — Tier 3 (`types::infer`)         |   88 M |  91 M |
| — `Collector::finalize`           |   57 M |  55 M |

**The 5 MB/s/core target (plan 101 slice 09) is not met, and extraction cannot meet it
alone**: tree-sitter's parse is under 5 MB/s for every grammar here before a single query
runs, and each query is one more walk of the tree by tree-sitter's cursor, which costs
about what the parse does. With rules, a TypeScript file is walked three times after it is
parsed (locals, tags + facts, Tier 3). What this layer controls is how many walks there
are and what they drag along:

- **One walk per query, and rooted patterns apart.** `tags.scm` and `facts.scm` compile into
  one query, so they share a walk. Patterns that start at the root —
  `(program (lexical_declaration ...))`, a top-level constant — are compiled into a second
  query and run with `max_start_depth = 0` (`parse/rooted_patterns`): tree-sitter keeps a
  state per alternative of such a pattern alive for the whole file and steps over every one
  at every node, which was a third of a TypeScript extraction. Write what is only at the top so,
  and not as a pattern that starts at the declaration and asks `#has-parent?`: it is tried at
  every declaration ([measured](../engine/performance.md#measured-what-17-asks-of-a-file-2026-12-30)).
  The first query carries one
  sentinel pattern, `(<root type>) @_root`; a match that is not the root (error recovery put
  the type deeper) lifts the depth limit for that file. `rooted_patterns_test` holds the two
  runs to the matches of the undivided query, in every language that has such patterns.
  The type parameter lists (`class Box<T>`) come out of the same walk, through patterns
  added after the sentinel (`parse/extraction_query.cpp`); `type_parameter_lists_test` holds
  them to a plain walk of the tree.
- **Routes apart.** The patterns of routes start at every call, and cost 10.6% of an
  extraction in repositories with no route (2026-12, callgrind, 206 files of TypeScript,
  Ruby, Python and Rust). They are a third query, compiled when a file first needs it
  and run only where the text a pattern names occurs
  (`parse/route_patterns`): 0.05% on 615 such files, and the compile, once per language.
- **Parents off a cursor.** `ts_node_parent` walks from the root, so asking for the parent of
  every definition was quadratic in a file's depth or width: 20 000 unclosed `function f() {`
  took minutes in C++. `parse::parent_of` answers from a cursor left on the last node asked
  about (`parent_cache_test`: the same parent, in any order of asking), and remembers it: the
  next reader of the definitions starts at the first again.
- **Fields by id.** `parse::field(node, "value")` is for code that has a name: tree-sitter
  compares it with each name of the grammar, and a thread asks that once (`node_steps_test`).
- **References sorted on integers.** The order is computed once per reference instead of six
  calls into the tree per comparison.
- **Bounded names.** A receiver chain longer than 768 bytes is `?`, and a definition whose
  qualified name would pass 1 KiB is not emitted: every level of `a.a.a…` or of nested
  definitions repeats all the levels above it, and 8 KB of `a.` made 31 MB of facts.
- **Type rules indexed once per plugin.** Tier 3 reads every node's rows by grammar symbol
  and its fields by id. That index (`types::RuleIndex`) depends on the plugin's rules and the
  grammar alone, so it is built when the plugin loads and shared, read-only, by every file
  and thread. Built per file it was a fifth to a quarter of `types::infer` on a small file
  (callgrind, perf preset: TypeScript 336 K → 235 K instructions per file).
  `rule_index_test` counts the constructions.
- Per thread: one `TSParser`, one `TSQueryCursor`, a job arena for the scratch; names are
  interned into the facts' string table as views of the source.

### Incremental reparse

An incremental reparse is not guaranteed to equal a fresh parse of the same text.
`incremental_facts_test` reproduces it: over random edit scripts on the golden fixtures,
38 of 38 400 edits (13 of 16 languages) left a tree that a fresh parse does not give, and
half of those extracted different facts. Every one had an error in both trees — the two
parses recovered from the error differently — and equal trees never extracted different
facts. So `InteractiveTree`:

1. takes a tree from the incremental path only when it holds no error; text that does not
   parse is parsed again from the text alone (`ReparseKind::full`) — a broken file costs a
   whole parse per edit, and what the index stores for a text never depends on the edits
   that led to it (`engine/index/recent_trees` extracts from these trees);
2. reparses in full every 50 edits and on save, whatever the tree looked like;
3. in debug builds, compares every error-free incremental tree with a fresh parse and counts
   a divergence (the suites assert zero).

The test pins both halves: the raw path must still diverge (zero would mean the pinned
tree-sitter no longer does, and rule 1 could be relaxed), and a divergence with an
error-free tree fails it (rule 1 would no longer be enough).

### Hostile input

`hostile_text_test` runs every compiled-in language over empty and one-byte files, bytes that
are not UTF-8, astral-plane characters anywhere, CRLF and CR, a 64 KB word in the middle of
code, truncations and seeded byte mutations of the fixtures. `robustness_test` runs them over
what nests or repeats without end, on a stack of 320 KiB (448 under ASan): brackets 3 000 deep,
definitions 500 deep, member chains, unterminated tokens, 50 KB lines. Each case has to end, in
the processor time a file may take (`parse::kMaxFileTime`, 10 s), with well-formed facts: every
range inside the text, every string inside the table and valid UTF-8 when the text is, every row
index backwards or absent, facts no larger than a multiple of the file.

So a case is as small as every grammar gets to the end of. tree-sitter's error recovery is
superlinear on some inputs (20 000 unclosed `def f():` blocks, 200 KB, run for more than a
minute in C++, JavaScript, TypeScript, Go, Rust, Java, C#, Bash and Lua in a debug build), and
where a parse was cut short nothing is known of the facts. What matters about the size is kept
by other means: a small stack for depth, long names for facts that grow with the square of the
nesting. That a parse nothing can finish stops when it is asked to is a test of its own, and how
soon it does is counted in `stop_steps_test`. `fuzz_extract` is the open-ended version
(`bin/check --deep`, ASan + UBSan).

### Gaps

- **Throughput**: 5 MB/s/core needs fewer walks than one per query, or a cheaper cursor;
  neither is in this layer's reach today. The locals query is a walk of its own (a fifth of
  a TypeScript extraction) and Tier 3 another. `csharp` with rules is 2.5 times its
  tags-only cost, the widest gap in the table; not looked into.
- **`Collector::finalize` is not cancellable.** It is linear now (the suite bounds it), but a
  stop requested during it is noticed only after.
- What name resolution still gets wrong, or less certain than it could: [known-limits.md](known-limits.md).

## Resolution (slice 10)

`graph::CodeGraph` takes FileFacts per file (`upsert`, `remove`) and build
files as data (`set_config`: tsconfig.json, package.json, go.mod, go.work, Cargo.toml, composer.json,
compile_commands.json, .csproj and Directory.Build.props/.targets — never a compiler
or MSBuild), then `settle()` resolves the dirty files and rewrites only their edges.
A build file that is saved makes every file resolve again, or none: what is read of it is kept
as a value and compared (`ProjectConfig::set`), so a version that goes up is no news. C#'s always
count as changed.

- **C# projects** (`resolve/csharp_projects.hpp`): a `global using` (a source file's,
  a `<Using>` item, the SDK's `<ImplicitUsings>`) holds in the files its own project
  compiles: SDK default globbing (every `.cs` under the project's directory but its own
  `bin/`, `obj/`; a nested project's files are the outer one's too, as in MSBuild),
  then `<Compile Include/Exclude/Remove>` in order, then what targets do; the nearest
  Directory.Build.props before the project's body and .targets after (an SDK project's
  only, as its import switches say). An extension in scope only through one is
  certain when every project that may compile the call's file compiles it and has
  the using. Any C# extension is certain only where the call's compilation sees its
  assembly: its own project, or one it names in a `<ProjectReference>` (public only).
  A type a global using shows (`new Sink()` in a test project) is asked the same way, after
  the names nearer to it.
  A condition, a `$(property)`, an `<Import>`, a target, alias or static `<Using>`
  metadata, an SDK whose implicit usings are not listed, a file in no project, or a
  reference not modelled (a package, a transitive one): a candidate.
  How near two projects are (`resolve/csharp_kin.cpp`) needs less than that proof: a reference is
  followed whatever `$(Property)` its path starts with, by the name of a package or an assembly,
  and through other projects. Where several projects have that name, or a `Compile` item is
  `$(Shared)test/**/*.cs`, the path says not which is meant: a candidate. Of the types a name may be in one scope the nearest project's are
  meant. Where no reference leads, nothing of the other project is: none of its members, its
  extensions, nor a type of its global namespace, which else would have its name everywhere. A
  project file that imports another may reference any: a candidate. With no project
  file at all, every file sees every other's, and a global using is a candidate. A changed project file re-resolves
  every file; an unreadable one is kept as a project of unknown content.

- **Vocabulary** (`graph/vocabulary.hpp`): node kinds (`file`, and the kinds of a
  definition, [ADR 0025](../architecture/decisions/0025-one-closed-vocabulary-of-kinds.md)),
  edge kinds with a `*_candidate` twin for every reference-resolved kind
  (ADR 0010), and a `provenance` property on every node and edge: `resolved`
  (a declared rule proved it) · `name_unique` (the only definition of that
  name) · `heuristic` (a candidate, or a receiver typed from a lexical hint) ·
  `synthesized` (a convention, never a reference). Candidate edges carry
  `candidates` = K. Tags are fixed numbers: a persisted one-way door.
- **Ids** (ADR 0009): the materializer diffs a file's definitions by symbol key;
  a kept key keeps its node id. Moving a function 40 lines changes nothing in
  the graph; renaming a sibling replaces only that sibling's node.
- **Ownership**: a file owns its out-edges. Re-resolving a file diffs its edge
  list, so an unchanged edge keeps its id. Before a node is removed, every edge
  touching it is dropped from its owner's bookkeeping and owners in other files
  re-resolve: deletion never orphans.
- **Imports (P1)**: TS/JS relative + index files + `.js`→`.ts`, `./cfg` → `cfg.json` after those (before
  `cfg/index.js`, but in a TypeScript file after it), and `./cfg/`, `.` and `..` → the index of the
  directory alone; `import`, `import()`, and `require` in any
  place, a bare statement and `module.require` too, of a string or a template string without `${}`,
  behind comments (`import(/* webpackChunkName: "a" */ "./a")`); tsconfig
  `paths`/`baseUrl`/`extends` (of the nearest one above that takes the file, else of the nearest; `paths` are
  below the `baseUrl` that holds in the end, whichever config says it, else beside the config that has them),
  workspace package.json `exports`/`main` (a target
  in build output — `dist/`, `build/`, `lib/`, `out/`, `esm/`, `cjs/` — that the
  checkout does not hold maps to the `src/` file it was built from; an exact name before a
  pattern, the longest pattern first; of the targets of one name those that Node takes
  in some case, which is each but one that has another before it under no condition that it is not
  under itself: first those whose own conditions the importer's tsconfig all names in
  `customConditions`, then those under nothing but what Node and TypeScript know, then any other
  (`browser`) where nothing else names a file, the fewest unmet conditions first; whether an import
  meets those that Node and TypeScript know is not known, so they are tried as `source`, `import`,
  `default`, `require`, `types`, `node`, until one has a file; what Node refuses, for a `null` or a
  name that is not exported, is looked for all the same), its `imports` (`#db`: the
  most specific name alone; the first of its targets that has a file or is another package's), and
  re-exports followed through barrels (`export * from`, `export { a } from`,
  `export { f as run } from` to `f`, ≤ 8 deep; a definition that a barrel exports shadows what it
  re-exports, one that it keeps for itself (`FileRecord::kept`) does not, nor does the `f` of
  `export default function f() {}`, and what an ES module names what its `export * from` have, also
  where that is of no file here) and through a clause with no source (`export { f as run }`, of the module's own
  `f` or one it imports by name); Python
  package roots (importer dir, root, `src/`) + `__init__.py` (before a module of
  that name, as Python has it) + submodules bound
  by `from . import x`, and what a module imports at its top it exports (`from pkg import Repo`
  where `pkg/__init__.py` has `from .store import Repo`); Rust: see _Rust paths_ below; Go: the
  module with the longest path that starts the import's (`resolve/go_modules.hpp`): the importer's
  own, one a `replace` with a local path leads to, or any other of the repository, also where
  neither a go.work nor a `replace` says so; of two with one path, the one a go.work uses. In it the
  package's directory (no `_test.go`), bound under the name its package clause says
  (`chi` of `.../chi/v5`); Java package path → class file, `.*` → directory, a Kotlin
  `a.b.X` → a Kotlin or Java file declaring that qualified name (`a.b.X.Companion.of` is `X.of`:
  what a companion has is its class's here), and in Java `a.b.UtilKt` → the
  Kotlin file whose class that is (_Languages that share packages_ below). The resolver
  probes package directories and class owners under the importer's
  visible roots (its Gradle/Maven source set + `main`, Kotlin and Java; else
  its nearest ancestor holding the name); PHP
  `use A\B\C` → composer.json PSR-4 (longest prefix), else the files declaring that class;
  `use function A\f` and `use const A\F` → the files declaring it; Ruby
  `require_relative` (beside the file and nowhere else, as Ruby has it), `require` over `lib/`, `app/`, root (a constant that no file requires:
  _Ruby constants by their place_ below); C/C++
  includer directory (of `<till.h>` last, and not where the system has a header of that name), then
  compile_commands.json's `-iquote` (not of `<till.h>`), `-I` and `-isystem`, in that order (a directory that both say is of the last; in one outside of the workspace nothing is indexed), and for a
  file that has a command there nothing else: what those directories have not is not indexed. For any other,
  then `include/`, then the one workspace header whose path ends in a spec that
  names a directory (`engine/core/error.hpp`), or for a bare quoted `"lib.h"` the one in a
  directory named `include`, unless the system has a header of that name, or it is of a library
  vendored here (`deps/lib/`) that the includer is not of; Lua dotted `require` over root, `lua/`, `src/`,
  wherever the call stands (`require("a").setup()`, `{ a = require("a") }`, `pcall(require, "a")`). A spec that
  names nothing in the workspace is `external`, never parked.
- **Lookup order**: local scope → (implicit `this` for Java/C++/Ruby, including
  out-of-line `Foo::m` bodies) → imported names (named, then wildcard; in Java
  and Kotlin the package's own names stand before the wildcard's) → same
  module (Go's package directory; the declared package in Java and Kotlin, in the source sets
  the file sees: `src/test` sees `src/main`, `jvmTest` sees `jvmMain` and `commonMain`,
  `resolve/jvm_source_roots.cpp`) → enclosing qualified scopes → what
  the language lets an undeclared name mean in another file
  (`resolve/unseen_names.cpp`, from the plugin's `receivers.unseen_names`):
  nothing in Python or a TypeScript module, a linked function in C, any
  top-level constant in Ruby. More than one target ⇒ candidate edges, capped at 32; past the
  cap (or more than 4 × 32 same-named definitions) the reference is counted
  `over_cap` without inspecting the bucket, so work per reference is bounded.
  Matching is by name only: no signature, so overloads share one name (several of them ⇒
  candidates). C++, Java, Kotlin, C# and Scala count the arguments of a call
  ([below](#overloads-over-a-hierarchy)), and so do Elixir and Erlang, where `join/1` and `join/2`
  are two functions (`extract/function_arity.cpp`, `resolve/counted_calls.cpp`): a call that says how many
  arguments it passes (a pipe adds one, `&join/2` says it, a default takes one less) goes to the
  function that takes them, and is a guess where none here does.
- <a id="kotlin-receivers"></a>**What a bare name of Kotlin is called on**
  (`resolve/kotlin_lookup.cpp`): the objects that the lambdas around it run on, the innermost
  first, before the file's and the package's names. Whose object that is, the last parameter of the
  function given the lambda says (`fun box(block: Box.() -> Unit)`, or an alias of such a type),
  and with `x.apply { }` and `x.run { }` the type of `x`. An extension called bare
  (`append("x")` of `fun Headers.append()`) is certain where one of those objects, the receiver of
  the function around it or a class around it is of its type, and all that has is known; it is
  `name_unique` where that is a library's class or built on one, which may have a member of the name
  ([below](#kotlin-library-extensions)); anywhere else it is a candidate, and
  so it is behind a block that runs on an object not known (`with(x) { }`, `types.library_self`),
  which may have one of the name. A `val` is written by its own class alone.
- <a id="kotlin-library-extensions"></a>**An extension on a type that is not here**
  (`KotlinLookup::on_value`, `resolve/kotlin_extensions.cpp`): `"a".toUrl()` of
  `fun String.toUrl()`, at the top of a file or in an object. The library may have a member or an
  extension of the name, so it is certain only where neither can be meant: the type is one of the
  language's own, whose members are known (`types.primitives`, `built_in_member`), and no import or
  path in either file makes it another one (`import vendor.String`, `vendor.String`), the receiver is
  what it is called and no import says they are two classes, no nearer scope shows another (an
  object around the call, an import by name, the package, a star import, in that order), and it
  takes no argument as the call passes none. On a value of any other class (`fun File.delete()`: Java
  has a member of that name, which comes first), with arguments (`String.startsWith` has other ones),
  or for some values of the type alone (`fun List<Id>.sum()`, `modifier::narrowed`), or where it is
  `internal` in another module, it is `name_unique`: the one that is in scope. So is one that an
  import names where the value's type is not told, or another, as a `String` is a `CharSequence`.
  One seen in another way is a candidate there. `fun Url.Companion.of()` is called on the class,
  `Url.of()`.
- **What a TypeScript callback is called with** (`types/expected.cpp`, `resolve/function_types.cpp`):
  `c` of `app.get("/", (c) => c.text("x"))` has the path `App get(1) '(0)`: what the function, which
  `get` takes second, is called with first. So have a function that is written for a variable, a
  field, a result or a member of a declared type, and one in an object literal. `Defs::parameters`
  has the lists (`extract/typescript_signatures.cpp`): `(,()<Ctx,Next>)` of a function that takes a
  string and one called with those two, `(:|<Handler,Auth>)` of a type that is one of two,
  `(()<=>)` of `interface Listen<T> { (cb: (e: T) => void): void }`, where `=` is what the type is
  given. An interface with several call signatures takes in each place what any of them does, and
  the resolver asks each: they have to say one type, or there is none. The body behind the
  signatures of an overloaded function has no say (`(:-)`), for no call sees it.
- **Which of several TypeScript signatures a call means** (`resolve/signatures.cpp`): the first, as
  they are written, that takes what is passed, but that the compiler asks one with a parameter that is
  one value (`at: 'row'`, `on: true`, no union) before all that have none, wherever it stands. What
  each accepts stands behind its list in `Defs::parameters` (`extract/typescript_accepts.hpp`):
  `(-,)#'row'|n,?b` of `(at: 'row' | number, all?: boolean)`. What a call passes stands in its hint
  (`extract::kPasses`): `Shop find;'row';t()` is what `shop.find('row', true)` gives, `on;'data';c1(1)`
  what `on` takes second in `on('data', (row) => ..)`. Of each signature that says yes, no or maybe:
  `no` leaves it out, `yes` ends the search where all are of one body, and what is left has to give one
  type. To Tier 3 `find('row')` and `find(1)` have one type until all is solved, for one variable may
  hold both; then each value's says by which calls it came (`types/called_types.hpp`). A text that is
  no word (`"ulsp.toml"`) is only told as a text, `s`. A JavaScript file says nothing of its calls: its
  hints are `find()`, whatever is passed, and there each signature may be the one.
- **A TypeScript type that no name says** (`types/unnamed_types.cpp`, `resolve/in_place.cpp`). One
  that is written in place, `{ scene: Scene }`, is a class without a name to Tier 3, whose members
  are the definitions it has anyway (`create.scene`). Its hint says where it is, `{}:+30:16`: from the
  name of the definition around the hint on, and how long, so that a save that moves the text changes
  none. `App["scene"]` is the member's type, `ReturnType<typeof make>` what a call of `make` gives,
  `InstanceType<typeof App>` an `App`. A member whose type is a type parameter of the function around
  has none, for each call makes another of it.
- **What a function gives that returns in several places** (`Solver::agree`; TypeScript, JavaScript):
  the one type that all of them have. `if (x) return null; return this.row;` gives a row or null,
  `[]` beside `this.rows` a list of rows (`Solver::merged`), a Store beside another class nothing,
  and none of it says anything of `this.row`. Two functions that give what the other gives are asked
  last, when nothing else can tell. A value that nothing says, `return x;` of a parameter, leaves the
  result unknown, and is not of the type that stands beside it.
- **What a type parameter is** (`Doubts::type_parameters`): another type for each caller, also for one
  above the function (`Solver::method`). No value says which: what is written to `held: T` is only
  checked, and `[this.held]` beside `[new Store()]` makes neither a Store.
- **What a value is handed to** (`Solver::meet`): `const all: Low[] = rows()`, `log(this.rows)` with
  `log(x: any[])`. A type that is known in all its parts neither learns there nor loses anything,
  so `this.rows` stays a list of rows in every other method, and `all` one of `Low`. What a value
  taught a parameter without a type, another value may contradict: then it has none. A name with a
  written type has it in every read (`Binding::copied`): nothing that stands beside `row` in
  `[far(), row]`, or was in a variable before it, says anything of `row`. Nor does a write declare a
  member (`Solver::adds_member`): `here.rows = found` in a file with `class Here extends Shop` is to
  the `rows` of `Shop`, in whichever file that is, and `here.rows` is what `Shop` says.
- **A TypeScript type that several files declare for all** (`resolve/global_types.cpp`):
  `declare global { interface Window { h: Hooks } }` here and `interface Window { sha: string }` in a
  script there. A member is looked for in every part, and is certain where one has it and says
  `declare global` of the same project (`ProjectConfig::one_project`: what its tsconfig takes together);
  what a script alone declares, or another project, may be of another program, and stays a guess.
  `window` is an object of the global `Window` where the file neither binds nor imports the name and
  no file declares it. Tier 3 knows the first and writes the path `window .`, the resolver the rest.
  `const { load } = api` has the same path, `api .`, and its key is what `api.load` is.
- **A value that a class holds, in Java and Kotlin** (`types/annotate.cpp`): `Color.RED.label()` and
  `Kind.Text.Plain.open()` are spelled as the path of a type is. Where Tier 3 has a type for the
  whole, a constant's or a field's, the member is that type's, but one of a body of its own comes
  first (`FAST { override fun run() {} }`); else the path is one.
- <a id="kotlin-source-sets"></a>**What one Kotlin file sees of another**: not what is `private` at
  the top of another file, nor what is compiled for other platforms only. A source set is told by
  the path, `src/jvmMain/kotlin` or `jvm/src`, and its platforms by its name (`common`, `jvm`,
  `jvmAndPosix`, `nonJvm`, `iosArm64`, `commonJvmAndroid`): it sees the sets that are compiled for
  each of its own, in `src/<set>/kotlin` those of its own module, and no set of tests but from one.
  A name with a word not in the list of `resolve/jvm_source_roots.cpp` limits nothing. `import p.*`
  shows the whole package, in whichever module a part of it is: of two modules that have a name the
  nearest one, by the source set or the directory; what is `internal` in another module is not
  among them. `commonTest` sees `commonJvmAndroid` too, for its module may be built for those
  platforms alone; `jsTest` does not. An `actual` function, property or member has an `overrides` edge
  to its `expect` one, where the parameters are the same, and so is used where that is
  (`resolve/overrides_expected.cpp`).
- **Scala's names** (`extract/scala_imports.cpp`, `resolve/companions.cpp`): a file is in the package
  that its clauses name together, and sees that one's names and what it imports, renamed or by
  `_`, from there to the end of the block. A package is one over all the modules of a build. Of a
  class and the object beside it a type means the class, and a receiver (`Till.open()`) the object.
- <a id="where-a-type-is-written"></a>**Where a type is written** (`types/places.cpp`, Java, C#,
  Kotlin and Swift): `Kit` in `class Spec extends Base` is the `Kit` that `Base` declares, and in the
  class beside it the package's. A solved type is a name, so its hint says which definitions of the
  file write that name (`in:5:Kit`, `extract::kWrittenIn`), where they are others than the one that
  reads it, and the resolver looks it up there. Written in several, it is certain when it means one
  type in all of them. Only a class with a base or with types in it, a C# namespace and a Swift
  extension give names a meaning of their own; a file with none of these says nothing. A type may be a
  path, `Outer.Inner` or `p1.Base`: its first name is what is looked up there, and each further one
  is a member of the one before.
- <a id="languages-that-share-packages"></a>**Languages that share packages**
  (`resolve/shared_packages.cpp`, from the plugins' `receivers.family` and `elsewhere`): a Java and
  a Kotlin file of one package see each other's types without an import, in the source sets each
  sees. The rest of what one has the other sees as the class file has it. Kotlin's `fun run()` of
  `util.kt` is Java's `UtilKt.run()`, or `Tools.run()` under `@file:JvmName("Tools")`; its property
  `size` is `getSize()` and `setSize(v)` (a `reads` and a `writes` edge to the property), and
  `isOpen` is `isOpen()` and `setOpen(v)`; a companion's member is `Cart.make()` and
  `Cart.Companion.make()`, an object's `One.INSTANCE.go()`. Java's `getName()` and `setName(v)` are
  Kotlin's `user.name` (a `calls` edge to the method) where no field of the name is in sight. By
  what a value may be alone, each is a candidate. Private members, a bare function of a Kotlin file,
  an alias and an extension as a method are not seen from Java. A method overrides one of the other
  language where the parameters are the same types by the names `elsewhere.types` gives, and
  Java's `getSize()` overrides the property `size`. A workspace with files of one of the languages
  only asks none of this (`QualifiedNames::mixed`).
- **Reads of a name** (`@reference.read` with `@reference.local`): a constant, a module's
  variable, an enum's member, a class's attribute or a function used as a value resolves as any
  other name does, by the scopes and imports around it, in every deep language. A parameter or a
  local of the name in a function around it is what is read there, and no reference then
  (`parse/locals.hpp`: Python's comprehensions, class bodies, `global` and `nonlocal` included).
  What a class of Python binds in its body, its own statements see, each what stands above it
  (`size = size` reads the module's), and so does what is read before a function is entered: a
  default, a decorator, an annotation, the first iterable of a comprehension. No method sees it, no
  `lambda` and no other part of a comprehension (`resolve/python_scopes.hpp`, by
  `extract/past_class.hpp`; the type engine has the same rule in `types/generator_scopes.hpp`).
  What can name nothing here is no reference at all: a builtin of Python, and the name of a module
  itself (`fmt` in `fmt.Println`). `self.side` in a Python class is the `side` that the body of the
  class or of a base here declares, the nearest one's. Where no body does, it is the one that the
  class assigns (`self.side = 1`), or the nearest base that does, also beside a base that is not
  here: never a guess on an unrelated class. `cls.side` and `cls.make()` are the same of what a
  method is called on, where `cls` is its first parameter and the method gives the name to nothing
  else (`extract/called_on.hpp`); any other `cls` may be any class, and what is written on it any
  class's.
  A read of a type (`Color` in `Color.RED`) is a `references` edge where a type is no value (C#,
  Java, Kotlin, Swift). Swift's `.red` with nothing before the dot is a member of whatever type is
  wanted there: any enum's case of the name, a candidate. Elixir's `@limit` is the module's
  attribute as last set above, never `def limit`; `user.age` is a key of a struct, never `def
  age(user)`. A call of a variable that holds a function
  (`isIP(host)` after
  `const isIP = require("net").isIP`) calls the variable, never a function of the name elsewhere.
- **What an imported module gives** (`resolve/module_names.cpp`): `store.Finder` after Go's
  `import "shop/store"`, `conf.Color.RED` after Python's `import conf`, `new api.Repo()` after
  `import * as api`. Each step is the module's own export, then a member of what that is, and all
  must be certain; a parameter or a local that has the module's name hides it (`?name`). An ES
  module's export may be another module (`export * as iso from "./iso"`, `import * as iso` and
  `export { iso }`): `z.iso.date()`, up to sixteen dots deep, and what such a call gives; where two
  `export *` each have another `iso` it is neither, whichever has the `date`. A call may
  be of a variable the module declares (Go's `var New = errors.New`). A value whose type comes from
  a module outside the workspace (`t *testing.T`) has that type's members, never one here. A type is
  spelled so too, for a base, an annotation, a composite literal or a receiver.
- **What an imported value is** (`resolve/imported_values.cpp`): after `import { repo } from "./repo"`
  the file knows a name. The path `repo . find()` starts with it, and its first step asks where
  the name is written: a constant gives an object of its type, whichever way it is exported, a class
  itself. `const own = repo`, a field `repo = repo` and an element `rows[0]` keep the path, so
  `Defs::type` may be `repo .`, a name of that file.
- **A method written in another file than its class** (`resolve/members_apart.cpp`): Go's
  `func (r *Repo) Find()`, Swift's `extension Repo`, C++'s `void Till::open() {}`. It is of the class
  that the name means there, not of whichever has the name: Go's of its package, Swift's of its module
  or of one it imports, C++'s of the class that its file includes or is included by. An alias of the
  name (`type Repo = a.Repo`) hands them on. What stands in a constant or a function (`const Kit = {
  gone() {} }`) is no class's where a file sees of another what it imports. Where several classes have
  the name and the method's file shows none of them, it is a guess.
- **The head of a block that adds to a type** (`extract/own_blocks.hpp`): Rust's `impl Till {}` and
  `impl Shop for Till {}`, Swift's `extension Till: Shop {}`, Elixir's `defimpl Shop, for: Till`. Each
  name in it is a reference, of the file, or of the module or function that the block stands in. A
  base is the type's where the type is in the file, and of nothing where it is not: there `Shop` is
  a name that is used, as is `Till` of `export default class extends Till {}`. The type itself is
  marked, for it is no use of it: `unreferenced` lists a type that has nothing but its own blocks,
  and `impact`, `affected` and the tests they name do not go from a type to who loads its file.
- **C#'s attributes** (`resolve/attribute_names.cpp`, a plugin's `attribute_suffix`): `[Audit]` is the
  `Audit` or the `AuditAttribute` in sight, whichever is built on `System.Attribute`, for C# refuses it
  where both are. A base that is not here and is called `..Attribute` says that it is one. Where that
  tells neither, or both, each is a candidate.
- **PHP's names** (`Lookup::php_whole`): `Curl\Util` is below the current namespace, or below what
  a `use` of its first part names; `\App\Util` and `namespace\Util` are said whole. That class is
  meant or none, never another called so, in a type, a base, a receiver and a `new`.
- **An absolute import of Python** (`resolve/imports_python.cpp`) starts at the importer's folder, the
  root of the workspace, `src/`, and then above the importer's own outermost package:
  `from app.models import Row` in `backend/app/api/main.py` is `backend/app/models.py`. What none of
  these answers is looked for in each folder above the importer, the nearest first, as when a project
  inside the workspace is run from its own folder: in `backend/tests/test_row.py` it is the same
  file. Not where a start before it has an `app` of its own, though without `models`, nor for a name
  of Python's library: `import json` in `far/json/read.py` is that one, though a program that is
  started in `far` gets the package. A folder that is a package itself is no start. A package in
  another folder is not found (`backend/app` from `jobs/run.py`).
  - Where the root and `src/` both have the module the import may lead to either: `python -m app.use`
    takes the one of the folder that it is started in. It is the root's for a file at the root, and
    for one of the package there that the import speaks of. Where the root has a `shop` for such a
    file and no `till` in it, the `shop.till` of `src/` is a guess: Python looks no further. So are
    both where the root's `shop` has no `__init__.py` and the one of `src/` has: on the path, it is
    the package, and the other a folder.
  - `shop.py` comes before a folder `shop/` without an `__init__.py`, and has no modules: beside it
    `from shop import till` is a name of that file, and `shop.till` is nothing.
  - **The importer's own folder is a start where the file is run as a script**, or as a test beside
    no `__init__.py`. Whether it is, the files say, or else the import may lead to either place and
    what it gives is a guess (`PythonLead`), in the module that has it and for whoever takes it
    from there. An import that leads nowhere for certain has no edge from file to file.
  - In a package it is no start for a file that speaks of the package: `from . import a`, `from
    shop.a import b` in `shop/util/where.py`. `import aiohttp` beside its `aiohttp.py` is the
    library's then, as it is in an `__init__.py` and in that `aiohttp.py` itself. A file that says
    nothing of the kind may be a script, and what the root has by that name is a guess as well.
  - In a folder that is no package, `import aiohttp` in `aiohttp.py` may be that file, where it takes
    something that the file has: whoever imports it by that name, or runs it as a script, has it so.
    A guess, as the library may be meant.
  - In a folder that is no package it is one, but a guess where the root or `src/` has the module as
    well (`python src/tests/t.py` and `python -m tests.t` differ), or where the name is one of
    Python's library. So is `import store` in an `app/main.py` that has `from app.store import Till`
    as well a library's (`called_by_folder`): run as a script, it would not find `app`.
  - `import time` is never a file: Python has a few modules before it looks for any.
- **The last statement of a Python module that binds a name says what it is**
  (`resolve/python_bound.hpp`). A definition, `from .impl import run` and `from .impl import *` all
  bind it again. So the ones that can be the last are gone through from the end up, each into the
  module that it takes the name from, as far as one that runs whatever else does. An indented one
  (`if`, `try`) may not run. If that leaves one thing the name is that, for certain. If it leaves
  several, or what a module that is not here may have, those that are known are candidates: of
  `try: from lib import run`, `except ImportError: def run()` the definition is a guess.
  - Of the arms of an `if` one runs, and of the `except`s and the `else` of a `try`: code in one finds
    nothing that another binds, and what its own arm binds in a statement of its own is as sure as at
    the top (`extract::PythonArms`, rows of `FileFacts::literals`). The first arm of a `try` runs with
    any of the others: what it bound may stand when an `except` runs, and an `except` may bind it
    again. The `else` runs once that arm is at its end, and has what it binds for certain. Who asks
    for the base of a class in an arm waits for which arm that is (`Statements::read_in_arms`).
  - A function runs once the module is read, so all of the module's statements count for it, as for
    another file. Code at the top, in the body of a class or in the head of a function finds what
    stands above it. A base is looked up where it stands. An annotation is so too before Python
    3.14; from there on, with `from __future__ import annotations` or in quotes it is once somebody
    asks for it, and means what the module has in the end. Where nothing says which and the two are
    not the same (`def line(till: Till)` between an import of `Till` and a `class Till`, or `m.Till`
    between `import a as m` and `import b as m`), both are candidates (`PythonUses::annotated`), and
    a rename of either asks (`PythonFiles::read_early`). `till.open()` there is what either of the
    two classes has (`PythonUses::of_either_type`), for a file that calls such a function as well.
    The extraction says which names an annotation reads between two such statements
    (`extract::kReadBetween`): a star above the classes of a file changes nothing for the others.
  - A type in quotes, `till: "Till | None"`, `list["Till"]`, means what its text does without them.
    `parse::QuotedTypes` reads each by the grammar, where it stands in the file: the queries say of
    its names what they say of any (`extract::PythonQuoted`), and the type engine reads the same
    nodes. A string that is no type (`"a sentence"`) says nothing.
  - Two modules may import each other. A statement that leads back to the name that is asked for
    gives what the rest gives, and is not sure. Where one of the two may be read before the other is
    at its end, it finds what stood above by then (`PythonModules::halts`), which counts as well.
    `from pkg import x` runs no `pkg/x.py` where the package gives itself an `x` above its first
    import (`PythonModules::has_itself`).
  - A file of a package is the package's name from the first import on that runs it, wherever that
    is: `from pkg import run` may be `pkg/run.py` although `pkg/__init__.py` has a `run`, unless a
    statement there runs the file first. That no file here imports it proves nothing: it is what a
    test runner or `import_module` loads. An editor's jump goes to what the package says. A module is
    never what is called or stands for a type.
  - A star brings what a plain `__all__` lists, the files of the package too, and nothing else;
    without one all but a `_name`. A list that is put together or changed (`__all__.append(..)`,
    `del __all__[0]`) may leave out any name, and so may one that something else may change (`names =
    __all__`, `fill(__all__)`, but not `sorted(__all__)`) or that a star replaces: `from b import *`
    where the `__all__` of `b` lists `__all__`. A package that is not at its list yet, for it imports
    who asks above it, gives all that it has by then, the files that ran too.
  - A value that no definition stands for (`run, walk = make()`, `for run in rows`, `if fast: run =
    other`) is found by one walk of the module's statements (`extract/python_values.cpp`), and nobody
    knows what it is. A function that says `global run` may give one at any time (`kGivenLater`).
  - The functions and classes of one name in one file are one thing here: which of them is meant is
    told elsewhere. A value below them (`run = wrap(run)`) may be anything, and both are candidates;
    one above them, or a type alone (`run: object`), says nothing.
  - A path is followed name by name (`PythonUses::reached`): `shop.tills.open()` is a method of the
    class `tills` where `shop/__init__.py` takes that from `tills.py`, not a function of the file. What
    a library's module has is the library's (`Workspace::ExportWalk::outside`), whichever class or
    function is called so here.
  - In a function its own import comes before what the module has by the name, and before what a
    function around it has. Where one function has both, `if fast: from a import run` and `else: def
    run()`, each is a candidate (`PythonUses::or_imported`).
  - A class that a module here takes from a library (`compat.py`: `from redis import Client`) is the
    library's, whoever imports it there (`PythonUses::of_library`).
  - `class Low(Till)` with a `Till` that is a guess has what each of them has, as candidates
    (`PythonUses::or_inherited`).
  - There is one walk. The resolver, the index (a rename, the sites of a name) and the jump from an
    import each say which files there are (`PythonModules`), and nothing else of it. It is held to
    Python itself: `bin/qa python-names` draws small projects, runs them, and compares.
  - What a module says of a name is worked out once a batch (`resolve/python_name.hpp`), and what
    the file that asks finds of it once a file: a name that one `def`, `class` or import binds,
    nearly each, is asked for by thousands of references and leads to no walk.
  - A walk notes the names that it asked for and, of each module that may be read half way, which
    others its answer hangs on: what they run, and what they have by then (`python_places`). So a
    save asks again whomever it may change.
- **Python's builtin decorators** (`types/decorators.cpp`): `@classmethod`, `@staticmethod` and
  `@property` say how a function is reached, so what it declares to give stands; any other
  decorator makes its type unknown, but `self` in it is the object all the same. `return cls()`
  with no declared result gives nothing: a subclass makes its own. `return self` gives the object
  the method is called on, of a class below too (`extract::kSelfType`), and `with store() as s`
  what `__enter__` gives.
- **None says nothing of a Python name** (`Solver::beside_none`): `self.api = None` before or after
  `self.api = Api()` leaves it an Api. `self.api or Other()` may be the Other all the same: only two
  of one class are certain. A name that an import binds and the same scope gives another value
  (`except ImportError: api = make()`) is undecided, and the members of both are candidates
  (`PythonUses::or_assigned`), but where the statements at the top of the module leave one of the two
  (`class Api` below the import). A member that the class of the other, written in this file, does
  not have is the import's (`Solver::lacks`, `extract::kOthersLack`). Where the import is a library's,
  what the classes of the file have is listed alone (`PythonUses::of_stand_in`).
- **What an object is given in Python** (`resolve/written_elsewhere.cpp`). An attribute that methods
  alone give (`self.client = Client()`, `cls.client = ..`) has that type for certain while every write
  that says whose it is agrees. Such a write names a class, an object of one or what gives it: `self`
  of a class that shares an object with this one, `x: Box`, `x = Box()`, `x = make()`, an imported
  `box`, `Box.client`. A `cls` that somebody hands on and `type(x)` may be any class. What is written
  on an object that nobody knows the class of (`response.client = self` of a parameter, one that is
  `x: typing.Any`, or of a `T` or an alias of the file) says nothing, as in a type checker, and by a `Protocol` it
  may be of any class; [known-limits.md](known-limits.md#types-of-a-value) has what that costs. The
  question is asked for the class it is read of (`PythonUses::read_of`): of two classes below one, what
  the first gives itself says nothing of the second. Where more than 64 classes write the name, the
  older rule holds, that of the other languages: any write on an unknown object makes a guess. A
  reference whose edge counts such a write for nothing is kept (`Resolver::trusted_refs`): a rename
  asks about it.
- **A class that a Python name holds** (`FileTypes::class_itself`): after `kind = Store`, in the body
  of a class or in a variable, `kind()` makes a Store and `kind.make()` is the class's. `Defs::type`
  says `Store .`, the class itself, to other files, and a call of what holds anything else gives
  nothing (`PythonUses::given_by`).
- **What `this` is in TypeScript and JavaScript** (`Solver::self_type`): an object of the class or of
  one below it. What gives it, a method, a getter, a field, `(): this` or `Promise<this>`, gives the
  object it is read of (`Solver::seen_on`): `new B().me().run()` is `B.run`, though `me` stands in A.
  To other files such a member says `self`, `Promise<self>`, or `self me()` where a base in another
  file has the `me` it calls (Python's too), and the resolver puts there what it was read of
  (`Lookup::type_of`). A method that gives `this` or another object of its class says nothing to
  them, and asked of one of a class below it is a guess.
- **What a function gives is a copy** (`Solver::give`: Python, TypeScript, JavaScript, Lua), and so
  is what a parameter is handed: `row = self.find()` and then `row = Other()` says nothing of
  `find()`, `self.show(row)` and `self.show(other)` nothing of `row`. A function that returns
  nothing gives no type, whatever a variable that holds its result is given later. `self` beside
  another object of its class is one of the class (`Solver::beside_self`). In TypeScript a list comes
  with an element of its own (`Solver::apart`): a caller that gives its variable a list of another
  class says nothing of the function's.
- **C and C++ macros** (`resolve/cpp_macros.cpp`) come before any scope: the
  `#define` and `#undef` lines the translation unit reads before the use, in that
  order, say which macro the name is. An `#ifndef X` default is none where `X` is
  one already; the name of `F(x)` with no `(` after it is not the macro. One
  definition in effect is certain. Where an `#if` decides, it is certain only when
  nothing else is called that, and otherwise a candidate beside what the scopes
  say. No macro is expanded: the names in a `#define`'s body are found by lexing it
  (`extract/cpp_macro_bodies.cpp`) and are the macro's own uses, looked up at the end
  of the unit, so what a scope at the use may hide (a variable, in C++ every bare
  name) is a candidate. There a macro's own name is not that macro, which is never
  expanded twice. An include guard's macro is no definition; the one macro of a
  header that holds nothing else is no guard. After an include whose file a macro
  names (`#include CONFIG_H`), a macro defined before it is a candidate.
- **What a macro is given** (`resolve/cpp_given.cpp`): in `GET(p, port)` the word
  `port` may be a member, a piece of another name or a string. Each macro's body says
  what it makes of each argument (`CppFacts::macro_makes`), through the macros it hands
  one on to: a name it makes another of (a member, a label, a tag too) has no edge, one it
  uses as it is has the usual one. The macro is the one in effect at the use, as above; where
  none is and the scopes there have a function `GET`, that is called. The edge is a candidate
  where the definitions that may be in effect disagree, and where nothing here is called `GET`
  but another file has a macro that is.
- **C names** (`resolve/c_scopes.cpp`): the blocks around the use, innermost first and
  each until its `}`, then one file scope, of which a use sees what the unit has read
  before it. Enumerators are in it whatever encloses their enum. `struct stat`, `union`
  and `enum` tags are a name space of their own: `stat()` is never the struct, and a
  bare `node` is the typedef. The two stay apart in the type of a receiver
  (`struct:node`, `extract::kTag`), which is looked up in the unit that uses it. Where a
  function declares a type called as one of the file, Tier 3 says which it is
  (`local:run.node`, `file:struct:node`: `extract/type_hints.hpp`).
  A function called that no include shows is still the workspace's one function of the
  name (the linker's rule), unless a header that is not in the workspace may declare another:
  `luaL_error` behind `<lauxlib.h>` is not proven to be a stub of that name in `tools/`. It is
  certain where such a header is called as a file that has the function (`<hiredis.h>` with
  `deps/hiredis/hiredis.c`, `"buffer.h.generated.h"` with `buffer.c`). Anything else unseen, a
  function that is only read too, is a candidate, and so is a `static` one of a header here that
  an include which found no file may mean.
- **C++ bare and `::` names** have their own lookup (`resolve/cpp_lookup.hpp`),
  in the standard's order: block scopes, class scopes with their bases, the
  enclosing namespaces outward with the using-directives in effect, then
  argument-dependent lookup. It sees one translation unit in the order the
  preprocessor reads it (`resolve/translation_unit.hpp`), up to the reference.
  Aliases and using statements are resolved where they are declared. `::f()`
  starts at the global namespace. A local
  variable or template parameter hides what is further out and
  binds to nothing indexed (`FileFacts::cpp`); an alias, a field and a variable
  outside functions are definitions, found as such. A bare name in a class template is
  not looked up in a base that names one of its parameters (`struct D : B<T>`): only
  `this->count` finds that one's, and with no other `count` in sight it is a candidate. Evidence that cannot decide — a
  macro of the name that an `#if` may define, a statement inside `#if`, an include closure past
  `TranslationUnit::kMaxInclusions` — gives candidates, as does a bare name no
  included file shows.
- **The type a C++ path leads through** is a use of it: `Store` of `Store::open()`, `Store::kMax`
  and `int Store::size() {`, an enum's and an alias's too. A namespace is none, and where a class
  and a namespace have the name, the class is certain only when the path leads to it
  (`CppLookup::leads_to`).
- **A path through a type alias** (`resolve/cpp_aliases.cpp`): `K::Fire` with `using K = Kind;`
  is `Kind::Fire`, looked up where the alias is written; one in a function counts to the end of
  its block. An alias of a template with a specialization gives a candidate.
- **Argument-dependent lookup** (`resolve/cpp_associated.cpp`): the namespaces of the arguments'
  types, their bases, what an alias stands for, the arguments a template is given and those its
  parameters default to (`Box<>` with `template <class V = N::T> struct Box`). An argument whose
  type is not told may be of any namespace: the function in view is certain only when no other
  namespace shows one that takes the call. Of two that take it, both are candidates.
- **Namespaces a macro opens** (`resolve/cpp_opened.cpp`): a file is read without what its macros
  stand for ([ADR 0029](../architecture/decisions/0029-macros-before-a-declaration-are-blanked.md)),
  so what stands between `LIB_BEGIN` and `LIB_END` is filed as if in no namespace, and its
  qualified name lacks `lib::`. The `#define` says which namespaces the macro opens
  (`NamespaceAliases`), so `lib::f` finds the `f` behind a use of it, and no other `f`.
- **C++ overloads** (`resolve/cpp_overloads.cpp`): of several functions, those
  that take as many arguments as the call passes stay, defaults and variadics
  counted (`Arity`); one left is certain. Types are not compared: two that
  both take the call are candidates, and so is one that cannot take it. A count
  the syntax does not settle (a pack, an `#if` between the parentheses) excludes
  nothing. In a class whose base is not proven, a name found further out is a
  candidate when a class of the base's name has it. A template specialization is
  a class of its own, `fmt::formatter<int>`: `fmt::formatter` is the template. Where the template
  has no body, `Conv<T>` has those written out as candidates.
- <a id="overloads-over-a-hierarchy"></a>**Overloads over a hierarchy** (`resolve/overloads.cpp`:
  Java, Kotlin, C#, Scala): a class's method that cannot take as many arguments as a call passes,
  or that is private to another class, hides nothing: the one of a base or of the scope around it
  that takes the call is meant. Where none does, the method that does not fit is a candidate: its parameters
  may have just been changed, or the call means a base's that is a library's.
  Defaults, varargs, a trailing lambda and the receiver of an extension are counted; a count the
  syntax does not settle (a spread, Scala's `using` list) excludes nothing, and neither do a
  method that overrides one and may have its defaults from there, or Scala's `f(a, b)` for a
  function of one tuple. A call of C# or Kotlin that writes types, `Get<Row>(1)`, means a method
  that declares as many, and one of C# that writes none means none whose parameters do not name
  each type (`T Get<T>(int n)`). Types are not compared: `open(String)` that a base has beside the class's
  own `open(int)` takes the call as well (in Scala one that is written there and that its own does not
  say `override` of), and so may one in another part of a C# `partial class` (each says so, and has
  the same name and type parameters, `detail::parts_of_one`; where no method beside the call takes it,
  that part's does), or a function outside the class, to which Kotlin goes on. The call is a candidate of each then, and
  `till::open` is too. An override leaves nothing beside it, nor does a name in C++ that hides what
  no `using` shows. Where the types of two methods are spelled in two ways, `Int` and `T` or
  `[Int]`, one that has no word `override` is another, but for what an interface asks for. A call on
  a class, `Big.of(1)`, and in Java and C# a bare one in a static method, is no candidate of an
  instance's method. Of a call that the next one is made on, `u.kit(1).read()`, no count is kept: its
  type is the one that all methods it may mean give, or none (`Signatures::given`, which TypeScript
  asks too, where the arguments first leave out some); of a class in the same file the types engine
  hands the question on (`Solver::read_several`, `Binding::several` for a bare `kit()`). Such a hint
  is a name, `kit()`, and is given only where the reader sees the function by it that was called: the
  one of the innermost function or callback around (`types/hidden_functions.hpp`). `run(0)` is one too,
  what `run` takes first: it says whose members the keys are of an object that `run` is called with
  (`types/expected.hpp`). A key `run` of an object is no function that `run()` calls. What a framework
  hands over by its name, a factory or a fixture, is no overload: two of a name say nothing.
- **Which base has it** (`resolve/base_order.hpp`): in the order in which they are written, but for the
  languages that have another. Scala asks the classes in their linear order: the last trait first, each
  class behind all that are built on it, one that writes the member (no `modifier::abstract_`) before a
  trait that only asks for it. Dart asks the mixins of `with`, the last one first, then the class; PHP
  the traits that a class uses before the one it extends, which is all that `parent::` means. What a
  trait or a mixin only asks for is no answer while another base has it, and a guess while one of PHP or
  Dart that is not in the index may. A base that is not in the
  index hides what those behind it have, and the call is a guess at that; not where the language makes
  the class write its own when two have one: an interface of Java, a protocol of a Swift struct or
  behind the first name of a class, a trait of Scala. There one that is not here still goes before a
  class whose member overrides what both have from a library: what `super.stop()` finds in such a class
  is a guess (`BaseOrder::hidden`). A Swift base in another file is most likely the class of its name
  where no manifest says the module (`detail::swift_likely_bases`): that is a doubt of the class's own
  method where it has one that takes the call too, and no edge to it.
- **Swift's labels** (`extract/swift_labels.hpp`, `resolve/swift_labels.hpp`) are part of a name:
  `buffer(string:)` and `buffer(capacity:)` are two methods, functions or initializers, and what a
  call writes before its arguments says which it means, a block behind the call included. The rules
  above hold for them as they do for a number of arguments: one that the call does not fit hides
  nothing, whether the other is a base's, an `extension`'s in another file or a function's of another
  file of the module. One that is left out has a default, of which `Arity` has only how many there
  are. Two that the call fits are candidates, for types are not compared, and so are two that one
  call may fit where the name stands without a call, `till.open` (`resolve/overloads_beside.cpp`);
  `till.open(url:)` says which it is. Of the plain types a rename also reads a literal, `open("x")`
  is no `open(_ n: Int)` (`engine/src/index/name_labels.cpp`).
- **What only reads as a function's declaration** (`extract/cpp_macro_use.hpp`) is no definition:
  `NO_COPY(Store);` in a class is a call of the macro, and `friend int scale(const Dec&);` declares
  what another scope defines, where no ordinary lookup finds it. A friend with a body is defined
  there. `rename` lists a friend declaration as a place it cannot prove. In a body
  `Lock lock(mutex);` makes an object, where each thing in the parentheses can be a value.
- **C++ receivers** (`extract/cpp_types.hpp`, `resolve/cpp_receivers.cpp`):
  `s_.parts().front().f()` is kept as that expression, a local variable replaced
  by what it was declared or initialized with. The resolver follows it step by
  step: a variable, a field (inherited ones too, in a body outside the class as
  well), a call's return type, `*`, `&`, `[]`, a range `for`, and what the
  standard smart pointers and containers hold, through `using` aliases. Each
  name is looked up where it is written, a local variable's type where that one
  is declared, and must be certain, then the class's member is `resolved`.
  Nothing is guessed past a type nobody spells, a class's own operator (an
  `operator&` of its own, a base's or a free one included, also for a library
  type; one is binary only when its parameters prove it), a template argument,
  a template with a specialization, a smart pointer with a deleter, a name two
  bases supply different declarations of or a base out of sight may (which one
  dominates is not worked out), or a field, member or alias whose `#if` does
  not hold at the call: those calls go by the rules below, or are candidates.
  `std::forward<S>(v)`, `std::move<S&>(v)`, `std::as_const<S>(v)` are an `S`.
  `std` is the standard library's only where no nearer namespace or alias is
  called that; a member of such a value is the library's and gets no candidates.
  `class X;` is indexed too; a member is looked for in the one definition with a body (below).
- **C/C++ declaration and definition** (`resolve/cpp_entities.cpp`,
  [ADR 0020](../architecture/decisions/0020-one-cpp-function-several-declarations.md)):
  functions that share the qualified name, the linkage and the parameter types as
  spelled are one entity when exactly one has a body, and so are `extern int x;` and
  `int x = 0;`, `class X;` and `class X {`. A use of a class lands on the one that is
  written out, wherever that is; of two (two programs, two platforms) each is a candidate.
  Parameter names, defaults,
  attributes and export macros do not count; a member's `const` and `&` do. The
  call is certain and lands on what its file has: its own definition, else the
  declaration. The definition's file owns a `defines` edge to each declaration,
  and the engine merges the two ends' edges (`QueryGraph::entity`), so either
  lists every caller once. `fs::path` is `std::filesystem::path` below the file's own
  `namespace fs = …;` (`extract/cpp_spelling.hpp`). `Row` may be `shop::Row` (`cpp_alike`): they
  are one where the definition has no declaration as it is written and one alone is left for it,
  in the class of a member, or in another file for a function defined in a `.cpp`. Two
  definitions, two declarations left, two paths (`shop::Row`, `bank::Row`) or a parameter list the
  syntax does not settle join nothing.
- **The body of a C++ test** (`resolve/cpp_fixtures.cpp`) is a member function of a class derived
  from its fixture: after the block scopes a bare name is looked up in the class that `TEST_F`
  names, resolved where the test stands, and its bases. The plugin says which argument of which
  macro that is (`@test.fixture`), and `Defs::receiver` of the test holds it.
- **What a test framework hands by name** (`resolve/providers.cpp`): `def test_total(store)` is a
  `calls` of the pytest fixture `store`: the one of the class around, else of the file, what that
  imports too, else of the nearest `conftest.py` above (`extraction.provider_files`). A fixture
  that takes its own name means the one further out. Of two of one name in one file neither is
  certain. One for every test (`autouse=True`) is called by each file with a test that sees it: of
  one name the nearest alone, also one that is not for every test. Tier 3 gives the parameter the
  type of what the fixture returns or yields (`types/provided.cpp`).
- **Ruby's order of ancestors** (`resolve/ruby_ancestors.cpp`): what a class prepends (the last
  first), the class, what it includes (the last first; of `include A, B`, A first), then its
  superclass's. A module comes with what it prepends and includes; one there already keeps its
  place, and one the superclass has is not added again. The first to have a method is certain,
  unless one that is not here or that may not have run (`include M if x`) stands before it.
  `super` is a call of the method it is written in, answered by the ancestors after that class;
  in a module, by those after it in what includes it. `extend` orders a class's own methods the
  same way. A class is opened again anywhere (`FileRecord::mixed_into`): all its bodies in one file
  are one; what another file mixes in, or `C.prepend(M)` does, may not be loaded with it, so its
  method and the class's are candidates.
- **Ruby calls on self** (`resolve/ruby_methods.cpp`): the class around the call and its ancestors
  answer, never the class that one is nested in. In a module, every class that includes it is asked:
  one common method is certain, several or a missing one give candidates, and so does a method the
  module has itself when an includer overrides it. Where a class has a `def self.call` and a
  `def call`, the receiver says which is meant (`RubyLookup::ask`): `Rec.call` and a bare call in a
  `def self.f` the first, `Rec.new.call` and one in a `def f` the second. `Request.load` is certain
  for `def self.load` and for what `module_function` or `extend self` exposes, not for an instance
  method. `x.level = v` calls `level=`.
- <a id="what-overrides-what"></a>**What overrides what** (`resolve/overrides.cpp`, an `overrides`
  edge from a method to the nearest one of its name on each way up its class's bases, 64 deep at
  most). In Python, Ruby, PHP, Dart, GDScript and JavaScript a class has one method of a name, so a
  proven base is proof. In Java, C#, Kotlin, Swift and C++ the parameters have to be the same types,
  each as its own file names it (`Defs::parameters`, C++'s `Arity`): other types are no
  override, a type parameter or an alias leaves a `heuristic` edge, unless `override` is written,
  every base is known and one method can be meant. A C++ method that says nothing is `virtual` where
  one that it overrides is; below a base that is not here, that is a guess. A Rust
  method overrides the item of the trait its `impl` is of. A Go type overrides an interface's methods where it has all of them, embedded ones
  too, with the same types by package (`resolve/go_interfaces.cpp`). An Elixir function answers for the
  `@callback` of a behaviour its module names, and one of a `defimpl` for its protocol's, where both
  take as many arguments (`resolve/elixir_callbacks.cpp`); with `use Port` alone, whose macro may
  say `@behaviour Port`, that is a guess. Private, `final` and static
  methods and constructors override nothing where the language says so. Of any other language the
  edge is `heuristic`, but where the word `override` proves it.
- **Python's `super().f()`** (`resolve/python_super.cpp`) is the first class behind the one it is
  written in that has `f`, in Python's order (C3), of that class and of every class built on it with
  several bases: one method from all of them is certain, two are candidates.
- **`import { serve } from "bun"`** (`resolve/ambient_modules.cpp`) is, where the path names no file,
  what the `declare module "bun" { }` blocks declare, in as many files as have one. Nobody else sees
  those names bare, and such a block makes no module of its file: a `.d.ts` that has nothing beside
  it which imports or exports is a script, whose `interface Done {}` is every file's. `import A = B.C`
  is `B.C` where it stands. `import Server from "bun"` is a guess, the one that is called so: which
  one a block has for its default is no fact of its file (an editor's jump reads it off the text).
- **A function, class or type of a TypeScript or JavaScript block** (`extract/script_blocks.cpp`,
  `Defs::block`) is seen in that block, and there before what is outside: `make()` in one callback of
  `describe` is not the `make` that another callback declares, nor is one in a list of functions
  that of the next (`const all = [() => { ... }, () => { ... }]`). No other file imports it; of
  JavaScript that is not said, where a function around the whole file may hand it on, nor of what is
  in a value (`const useCart = defineStore("cart", () => { function add() {} return { add }; })`),
  which another file may call by a guess. An interface and an alias hide no value: `Api.load()` and
  `new Api()` beside a function's `interface Api {}` are of the imported class.
- **One name of TypeScript may be a type, a value and a namespace** (`meant_as`, `base_of` in
  `resolve/outcome.cpp`): of `interface Kit` and `const Kit` a call, a read and a `new` mean the
  constant, and `x: Kit` the interface. A type is never a namespace: `Iterable<Row>` beside an imported
  `namespace Iterable` of functions is the library's. A class `extends` a value
  (`Refs::base_is_value`), what it `implements` is a type. `export { Kit }` hands on both. What the
  constant has is nothing of a type of its name, but for `type Kit = typeof Kit` (`Defs::type`
  `Kit .`).
- **A constant of TypeScript that has no value**, `declare const NAME: string`, `export const repo: Repo;`
  in a `.d.ts`, one of `declare module "db" { }` or of a namespace, is a definition as any other is, and
  its written type says whose members it has.
- **A check in front of a use** (`resolve/type_guards.cpp`): behind `isOpen(desk)`, which says
  `d is OpenDesk` (`Defs::type` `is:OpenDesk`), `desk.hasTill()`, which says `this is OpenDesk`, and
  `desk instanceof OpenDesk`, a member that `OpenDesk` declares again is a guess between the two.
- **A property's accessors** are methods of its name in TypeScript, JavaScript and Python: a read of
  it is one of the getter, a write one of the setter, of the class that has them before any base.
- **Ruby constants through ancestors** (`resolve/ruby_constants.cpp`): a constant the nesting
  around a reference does not hold is looked for in the ancestors of the class around it (included
  modules before the superclass, as `RubyLookup::member` orders them), then at the top level, for a bare
  name and for a path's first constant (`Shop::Repo` in `C < Base` is `Base::Shop::Repo` where Base
  holds `Shop`). **Assumption:** an ancestor outside the workspace (a gem's `Minitest::Test`,
  `ActiveRecord::Base`) holds no constant the reference means, so the top level answers past it
  (`RubyConstants.AnAncestorOutsideTheWorkspaceIsAssumedToHoldNoConstant`). A base the workspace
  has two classes of its name for (`Minitest::Test`, opened in a gem and in a test helper) may hold
  it where one of them does, or anything they are built on: no certain answer then. Where none
  does, it does not matter which one the base is, and the top level answers. More than 256 such
  classes, or a base that may be an assigned constant (`Test = Other::Base`), are not weighed: no
  certain answer. No certain answer has a guarded base either
  (an `include` that is no statement of the class body, `@reference.inherit.guarded`): its answer and the one without it are candidates, and the lookup goes on past the class only where nothing else in it answers; what a guarded `extend` (`@reference.inherit.singleton.guarded`) gives the class itself is a candidate. The type engine leaves such a
  name to this lookup; where its file declares one only after the method, it stays unknown.
- **Ruby constants by their place** (`resolve/autoload.cpp`, `resolve/ruby_autoload.cpp`): what
  the top level has of a bare name is the one definition of it in the workspace, or, in a program
  with an autoloader, the one in the file the name spells below a root (`Foo::BarBaz` in
  `app/*/foo/bar_baz.rb`). The second is `resolved` whatever `Admin::Bank` there is beside `Bank`:
  no bare `Bank` outside of `Admin` is that one. The plugin says what a root is (`autoload`), the
  project's files add to it (`config.autoload_lib`, `autoload_paths <<`), and the program is that
  of the nearest `config/application.rb`: two applications of a repository see none of each
  other's, an engine or a pack is a part of the one around it.
  Of several definitions the one at its place is meant, the others open it again, or are another
  program's (a script with a `module Bank` of its own). Stays a guess: a constant with two places; one
  a library is called after, and any found from inside a module a library is called after (`Customer`
  in `module Stripe`, with `gem "stripe"`, or `gem "stripe-ruby"` where no file here is `Stripe`'s own
  place), unless the library's source is in the workspace.
  **`::Bank`** starts at the top level, past the nesting and every ancestor (`RubyLookup::rooted`), in
  a use, a call, a superclass and an `include`. The `::` starts there unless it stands right behind
  what it could be of, as Ruby reads it: `raise ::Bank`, not `Admin::Bank`.
  **Acronyms** are read off the definition: a path and a constant are compared with case and `_`
  aside, so html_parser.rb is the place of the `HTMLParser` it defines, whatever
  `inflect.acronym` says, for Zeitwerk refuses a file whose constant is spelled otherwise.
- **Rails associations** (`resolve/ruby_associations.cpp`, a `type_of` edge from the model): the class
  of `belongs_to :bar`, `has_many :bars` and `class_name: "Foo::Bar"`, looked for as Active Record
  does, from the model's whole name outward. Certain in a class built on `ActiveRecord::Base`; in a
  module, which any class may include, and in any other class a guess. An association `through:`
  another and a `polymorphic:` one say no class by their name, and have no edge. The edge is from the
  class, for nothing in the code defines the method `bars` that it makes. What goes on over proven
  edges (`impact`, `affected --sure`, `relations` over more than one hop) goes on from what calls
  `bars` in that class, not from all that names it (`engine/src/index/association_users.hpp`).
- **A method that a framework runs** (`extract/framework_runs.cpp`, the plugin's `runs`):
  `SyncJob.perform_later(1)` has a second reference at the same word, a call of `perform` on an
  instance of what tells the class (`extract::kRun`). It is resolved as any call on a typed value
  is, private methods too. Where `perform_later` itself resolves to one of the class the second is
  dropped, and to one of a base it is a guess: the wrapper's body says what runs.
- **Mailer actions** (`resolve/ruby_actions.cpp`, the plugin's `actions`): `UserMailer.welcome(user)`
  and `UserMailer.with(...).welcome` call the public instance method of a class built on
  `ActionMailer::Base`. Like the models above, one built on a class that is here is what that one is
  built on (`RubyLookup::built_on_one`), whatever its name; the name counts where it is not here.
- **Ruby delegates** (`extract/ruby_delegates.cpp`): `delegate :total, to: :cart` is the definition of a
  method of its class and, at the same symbol, that method's call of `total` on what `cart` gives. The
  type of `cart` is that of a method, an instance variable, or a `belongs_to` or `has_one` of the class
  (`RubyLookup::associated_type`); with none of them the call is a guess.
- **Where an import is in view** (`Imports::visible`, `extract/import_scopes.cpp`): in the block,
  function body, class or inline module it is written in, for Python, ECMAScript's `require`, Lua,
  Zig, GDScript, Elixir and Rust; in its namespace for C# and PHP. The innermost scope that has the
  name wins. Two imports of one name in one scope (`try: from a import f` / `except ImportError:
  from b import f`, two `#[cfg]`s) are candidates, and so is the one that is found when the other is
  a library's. `import { f as run }` leads to `f` (`Imports::exported_names`), and a member of an
  imported class is the class's, never a function beside it.
- **Rust crates** (`resolve/cargo_crates.cpp`,
  [ADR 0026](../architecture/decisions/0026-rust-crates-are-read-from-cargo-toml.md)): `Cargo.toml`
  is read as data. It says which files start a crate (`[lib]`, `[[bin]]`, `[[test]]`, `[[example]]`,
  `[[bench]]`, `build`, and what cargo discovers by place) and which crate a name is to the code of
  a package: its own library, a path dependency, through `package =` and `workspace = true`. What
  another crate keeps to itself (`fn f`, `pub(crate)`, an item of a module it does not show) is no
  answer. A crate from a registry is outside, whatever file here has its name; one a `[patch]` may
  replace, or that depends on the target built for, gives candidates. An `extern crate kit as dep;`
  of the root names `dep` in every module, before a crate that the manifest calls so.
- **Rust paths** (`resolve/rust_paths.cpp`): each `use` tree is read once into its paths
  (`resolve/rust_uses.cpp`), and a path is followed segment by segment: module files, inline
  `mod {}`, enums, re-exports under a new name as well, `self`/`super`/`crate`. A segment that is
  not found ends it with no answer; none is ever left out. A module, a value and a macro of one
  name are three names: `mod login; pub use login::login;` puts neither in doubt. The targets of a package, as its
  Cargo.toml has them (_Rust crates_), are crates of their own; with no manifest `lib.rs`,
  `main.rs` and each file of `src/bin` are. `use args::f` starts in the module it is in (2018) or at the
  crate's root (2015), by the package's edition; with no manifest the first is certain when the
  module declares `args` and the root has no such `f`, the two together or the second alone are
  candidates (`log` may be crates.io's). In a block it starts at what the block binds, another `use`
  or an item (`use crate::args; use args::f;`, `resolve/rust_blocks.cpp`), else at what a glob of the
  block shows (`use crate::all::*; use args::f;`). Where the module has an `args` too, another one,
  rustc refuses the `use` (E0659), and it is a candidate at both. A `pub(super) use` or `pub(in crate::a) use` re-exports to the module it
  names and those inside it (`Imports::restriction`); `pub(self) use` to none. A module is its
  crate roots and its path below them (`RustLayout::module_of`): the caller is inside when it
  shares the crate root and the restriction's whole path is a prefix of its own. The same model
  decides what is private to a module (`RustLayout::inside`), which root `crate::` names, and
  the module `super` is (the one whose `mod` declares the file); a file no `mod` declares, or
  reached with no `mod` naming it, gives candidates. A file no crate
  root is known to declare places only its own inline modules; past that the answer is a
  candidate, never certain and never dropped. The file-level import edge of a `use` goes to the
  last module on its path that is certain.
- **What a `use` takes, asked of an index** (`resolve/rust_taken.hpp`): a rename has the facts of
  each file and no workspace of the resolver's, so it asks a walk of its own, which gives the
  definitions a path leads to, what is another crate's and what nobody says. A path in a function
  starts at the `use`s of its blocks. Another crate's is what starts at `std` and its like, or at a
  dependency whose manifest, and the workspace's where that says more, reads here: any other name
  that nothing has may be a module that a macro writes, and nobody says. So it is beside a glob of
  another crate where a macro is called among the items (`cfg_if!`, `include!`). Of two that an
  `#[cfg]` picks from it gives both, and beside one that an `#[cfg]` may leave out
  [what that hides](#rust-cfg) in the builds that have it. An `extern crate kit as dep;` of the root
  names a crate in every module. A test holds it to what the resolver says of the same files.
  What it has worked out is kept for as long as the files are the same (`RustLinks`): a hub is read
  once for all who import from it. An ordinary `.rs` file mounted by `#[path]` looks beside itself
  for child modules. If a plain `mod` also mounts it, it looks under its file stem too. The walk
  proves the plain mount back to a crate root; exhausting the name lookup's root budget does not
  mean the file is detached. All snapshot sources contribute incoming declarations before the
  first mount proof, including other crates in unrelated directories, and the index is reused;
  a detached chain or cycle still proves no mount.
- <a id="rust-cfg"></a>**What an `#[cfg]` may leave out, of Rust** (`resolve/rust_items.cpp`), an
  item, a `use` or a `mod`, by its own attribute or the macro it is given to: what it hides is a
  candidate beside it, another item of the name, a glob, an outer module. Where a path can mean
  nothing else it is certain: a build without it compiles no such path (`RustFound::sure`). It is a
  candidate where that build may mean what is not seen here: beside the glob of a crate, beside a
  macro called among the items that may write one (`include!`, a crate's, one of the workspace that
  is not `inert`), where the path starts with the name of a crate, and where std's prelude has the
  bare name; the crate's item is a candidate beside it. Of a file that several `mod name;` declare,
  each under its own `#[cfg]`, whoever sees one of them sees it; of two files, by `#[path]`, each is
  seen as its own `mod` says.
- **`#[path = "x.rs"] mod a;`** (`resolve/rust_moved.cpp`) is that file, read from the directory of
  the file it stands in, or of the inline module around it. The file is the module that names it,
  so `super::*` of a `x_tests.rs` is the code it tests, and its own `mod`s lie beside it, as beside a
  mod.rs. One its crate declares too (a test that reads `src/cat.rs`) is a module of both
  (`RustLayout::modules_of`): each sees of it what it may, and `super` of it is two modules, both
  candidates. A path a `cfg_attr` applies, or one on an inline module, puts the file out of sight:
  nothing in it is found, and the file of the module's name is never taken for it.
- **Rust names** (`resolve/rust_names.cpp`): the blocks outward, each with its own `use`s, then the
  module's items, its `use`s and its globs. A module sees nothing of the one around it without
  `use super::…`. No bare name reaches an item of an `impl` or a trait (`type Error`, `fn default`):
  only a path does, `Self::Error`, `Line::default`, and an `impl` in another file counts when the
  type it names there is the same one. A name nothing in view has is a crate's, by the manifest.
- **Rust macros** (`resolve/rust_macros.cpp`) have names of their own: `m!()` is never a function.
  One is found by the text above it (`macro_rules!` before the use, through `#[macro_use]` modules),
  then as an item: a `use`, `crate::m!`, another crate's `#[macro_export]`. What a macro is given is
  read from its tokens (`extract/rust_tokens.cpp`). The macros nearly every crate uses are known by
  name (`extract/rust_macro_names.cpp`: `std`'s, `tracing`'s, `anyhow`'s, ...): they take
  expressions, so `assert_eq!(size(), MAX)` calls and reads for certain, and write no item, so what
  stands beside `tracing::info!(..)` stays certain. A glob never makes `assert_eq!` another one:
  rustc refuses the use as ambiguous (E0659). Any other macro decides what becomes of its tokens:
  the uses in it are candidates, as is what a `macro_rules!` body names without `$crate`. It may
  write an item too, and then those beside it in the block are candidates, unless it is one of the
  workspace, called by its bare name, whose rules declare nothing (`extract/rust_macro_items.cpp`,
  `modifier::inert`).
- **The items a Rust macro is given** (`cfg_net! { pub fn connect() {} }`) are definitions. Where a
  call stands in the place of an item, in a module, an `impl`, a trait or an `extern` block, and its
  whole text parses as items, the file is read as if the call were not there
  (`extract/rust_given_items.cpp`); any other text stays tokens. That is told from the file alone, for
  its facts are cached alone, and `FileFacts::given` keeps which macro has which text. What the macro
  makes of them the resolver asks (`resolve/rust_given.cpp`) of its rules, whichever file has it
  (`rust_hands_on`): one that takes `$($item:item)*` and writes `$( #[cfg(..)] $item )*` hands them
  on, so what they use is certain, and they are as certain themselves as
  [any item under an `#[cfg]`](#rust-cfg), or plainly certain without one. `thread_local!`,
  `lazy_static!` and pin-project-lite's `pin_project!` are known by name. Of a macro that is not
  found, or does anything else with them, they and what they use are candidates.
- **Rust reads**: constants, statics, variants (`Color::Red`, in a pattern too), associated
  constants, functions as values, fields (`self.x`, a literal's, a pattern's, shorthand). What a
  parameter, a `let` or a pattern binds hides them from where Rust says it does
  (`plugins/rust/queries/locals.scm`): `let limit = limit + 1` reads the outer one. An edge onto a
  constant or a variant is a `reads` however it is spelled (`Shape::Circle(1)`). `x.len` is a field
  and `x.len()` a method; of a value nobody types, those this module may see are candidates.
- **Elixir modules** (`resolve/imports_elixir.cpp`) are named whole: an `alias`, or a nested
  `defmodule`, expands the first segment from where it stands to the end of its block; `import`,
  `require` and `use` give no short name. `String` is never `Shop.Orders.String`. The file-level
  import edge of `alias S.Repo` goes where `Shop.Repo` is, after `alias Shop, as: S`.
  `__MODULE__` is the module it is written in, in a `defimpl` too. `Desk.Till.open(1)` is a call of
  the function and a read of the module, which nothing else may name whole.
- **Elixir structs**: each key of `defstruct` and `defexception` is a `field` of its module.
  `%User{age: 1}` names one whole. `user.age` and `%{user | age: 1}` go by what `user` holds
  where the locals query says it is the one a pattern matched with a struct (`@binding`,
  `Collector::find_bound_types`), and are candidates where it is another. In a pattern a key is
  read, elsewhere it is written (`@scope.pattern`).
- **Type parameters** (`extract/type_parameters.cpp`): inside `class Box<T>` the name `T` is no
  reference and types no receiver, whatever type `T` the workspace has; `T::new()` stays unknown.
  C++ templates are its own lookup's.
- **Java case labels** (`extract/java_switch.cpp`): `case RED:` is the enum's when the variable
  switched over is declared as one, and an ordinary constant when it is a number or a string
  (`java.lang.String` spelled whole: a simple `String` may be a type of the package). A
  selector whose type the file does not tell gives candidates, of both, any enum's constant included.
- **Swift modules** (`resolve/imports_swift.cpp`) are SwiftPM targets: the directory that the
  package's `Package.swift` gives one, `.target(name: "Shapes", path: "Source")`, read as text and
  never run (the plugin's `@name.elsewhere` and `@name.here`), else `Sources/<Target>/` or
  `Tests/<Target>/`. A file that `exclude:` names is in no target, nor one that `sources:` does not;
  the default layout gives none back. Two targets that share a directory are two modules (`SwiftHome`).
  Of two directories the inner one is a file's; one package inside another is told
  by its `Package.swift`. A save that moves a target resolves the whole workspace again. No manifest
  is read for dependencies, so what another package declares is only a candidate, and an import of
  its module gives no import edge.
- **Markdown code spans** are `FileFacts::code_spans` (text, line, section), read
  from prose and table cells once, at extraction. "Docs that name X" and docs
  drift answer from them; no query parses Markdown.
- **Python parameters** are `FileFacts::params`, not definitions: no symbol
  row, no graph node, no search postings (as definitions they cost django +40%
  live memory and +45% cache). A keyword label `f(tags=1)` binds the parameter
  when its call resolves, with proof, to one callee declaring a keyword-eligible
  `tags` (`KeywordTarget`: the callee node and the parameter row); a read or
  write inside a function declaring that name is local and resolves to nothing
  indexed. LSP definition and references follow both; LSP refuses parameter
  renames because the index can miss reads in the function body.

- **Receivers (P1.5)**: `self`/`this`/`@`/`Self` → the enclosing class or the
  owner named by an `impl Foo` / Go receiver; an import namespace → its export
  table; a lexical binding (`x = new Foo()`, `x: Foo`, `Foo x`, Go `x *Foo`) →
  that class's member, provenance `heuristic`, for the uses inside the closure or
  block that declares `x` (`Bindings::region`), the innermost one winning; a qualified path (`Mod::f`,
  `M.add`) → the qualified-name table, looked up from each enclosing class or
  namespace outward as C++ does (`cache::f` inside `ulsp::cli` finds
  `ulsp::cache::f`; the whole path is the receiver, `a::b` in `a::b::f()` or
  a field typed `a::b::T`, and never a same-named variable); a type name →
  static member. In TypeScript and JavaScript a member is looked up among those of its side, an
  instance's or the class's (`MemberSide`), through the bases: `static open()` hides no inherited
  `open()`. `Till.open()` and `kit.Till.open()` ask the class, and `new Till().open()`, whose
  receiver is spelled the same, says that it is made (`extract::kMade`). What a module hands on by
  `export default new Till()` or `module.exports = new Till()` is an instance too, under whatever
  name it is imported (`ImportedValues::of_made`). Where the side that is asked for has no member of the
  name, the other side's is a guess (`or_other_side`): nobody says in JavaScript what `Till` holds.
  What is given to an object there (`kit.open = () => 1`) says so in `Defs::receiver`, and no bare
  `open` means it, but where a variable of the name has it too: `var open = kit.open = () => 1`
  (`extract::given_alone`). Rust's `<T as Trait>::m` is `Trait::m`. C++17 `namespace a::b {` is a
  scope per segment (`@name.path`). An untyped
  receiver gives candidate edges only, even for a unique name.
  Which spellings a language has (`->`, `Foo(...)` as a construction,
  `Foo x` vs `x Foo`, an implicit `this`, a directory as a package) is its
  plugin's `receivers` table (docs/plugins/authoring.md), never a language
  check in C++.
- **Incremental**: a resolution records every name it consulted. An upsert
  diffs the file's entries, and only files that consulted a changed name
  re-resolve — which also retries parked references. An entry (`Entry`,
  `resolve/records.hpp`) holds all that another file's lookup reads of a
  definition: its names, kind and type, who sees it, its modifiers but for those that
  `read_elsewhere` leaves out, its place among those of its
  name and kind, the kind and visibility of what is around it, and of a Python attribute whether
  the body of its class declares it or a method assigns it. **A rule that
  reads one thing more of a definition elsewhere adds it there**, or its answer
  stays when that thing changes. A file that
  appears or vanishes re-resolves importers whose spec mentions its stem, or
  whose resolution looked for it without a word of it in the spec (`entry_stems`: `lib.rs`,
  and of TypeScript every file that a tsconfig or a package.json says for that one import).
  Whoever looked through such an importer (`export * from './case'`) waits for none of its files:
  it is told by the names that the statement handed on before and those that it hands on now
  (`shown_names`), also when the importer is saved in the same batch. A Lua file that adds functions
  to the table that its `require` gave it hands on that table's name (`added_to`).
  A C/C++ header reaches files that name nothing in it: when its includes,
  using statements, aliases, inline namespaces or `#if` regions change
  (`include_signature`), or it appears or vanishes, every transitive includer
  re-resolves (`resolve/invalidation.hpp`). An import that names nothing it brings
  (C#'s `using X;`, `import x.*`, a Go package's path, `require`, `#include`) decides
  what the bases and the types written in its file mean: when one that has a target in
  the workspace comes or goes, in C and C++ moves (`include_signature`), or trades places with
  another of its name (two Go packages called `store`, of which a use means the first), whoever
  asked for a class with such a base or member re-resolves
  (`dependents_of_open_imports`). An import that names what it brings says which of those of the
  name it is (`ImportBinding`), and one that is asked again and leads where it did resolves its file
  all the same when it got there by a file or a name it did not wait for (`waits_for_more`).
  What a Rust macro makes of an item depends on which macro is above the call that is given it:
  `rust_shown` says that of every `use`, definition and call. In ECMAScript a name with more definitions than a
  lookup looks through (128) concerns fewer than all who asked for it: those that got to
  the class or the object it is in, or import the file (`resolve/definition_readers.hpp`).
  A member of a type written in place concerns those that asked for the function or the value it
  is written in: a hint that says only the place has them ask for that one (`holder_in_place`).
  What an import binds concerns those that look through the file's types and bases
  (`resolve/import_readers.cpp`). Who asks a Python module says which one (`binding_of`,
  `resolve/python_readers.cpp`): how its statements bind a name, where its imports lead, and, where a
  name may be taken from a module that is read to its half, which modules import each other
  (`PythonModules::halts`). Most ask for what the last statement gives, and what stands above it is no
  news to them. Who asks at a place, for a base where its class stands or for the type of a
  parameter that is written between two statements, reads that too and asks for their order
  (`PythonModules::bindings_at`). A save tells those by the text before and after: an import of a library,
  a function more, a file that nobody imports are news to no other file. Where that is not certain it is all who asked, and so it is
  past 64 names that would have to be looked for in every saved file. A body
  edit re-resolves none. A save
  that only shifts text (a comment, a blank line) re-resolves nothing, not even
  its own file (`resolve/shifted_facts.hpp`); a new FileFacts column does not
  compile there until someone says how it compares. Its record is built anew all
  the same, and keeps of the old one only `Resolved`, what resolving told: every
  other table holds rows and places of the facts, and a file restored from the
  cache numbers only its bases where the same text just extracted numbers every
  reference (`reduce_to_surface`). Stored edges name targets
  by row: when definitions above a target come or go, its readers' edges take
  the new rows (`Resolver::move_rows`) without re-resolving, once for all the files of a batch.
  `tests/analysis/random_saves_test.cpp` holds all of it to one rule: after any
  save, the updated graph says what a fresh one says, and waits for at least what
  that one waits for. What no edge says and a rename goes by is compared as well: the parameters
  that keyword labels name, what is proven of single references and what is taken on trust. Every
  run is made on a graph extracted in place and on one
  restored as a daemon starts (`restored.hpp`), whose files keep what was saved of them until they
  are resolved again. Its seeds meet a rare case once in
  thousands of saves; what one ever found is a row in `invalidation_test.cpp` or
  `shown_saves_test.cpp`. `ULSP_RANDOM_SAVES=deep` gives the same tests thousands of seeds, for a
  release, and `ULSP_RANDOM_SAVES=1149,357` those alone (`random_seeds.hpp`).
  In a debug build a rule that looks a name up in the workspace's tables and does not note it
  throws (`resolve/table_reads.hpp`). What a file shows by no name of a definition, an order or a
  relation, has no such check: `FileSurface` has to have it, and `dependents_of_change` to tell.
  Nor has it one for what an answer notes by an order that is told to nobody: a rule that stops at
  the first of several that answers asks them in an order of its own (`RustPaths::item_calls`).
  Definitions of several files it asks in theirs, by path, whole name, kind and place
  (`in_own_order`), or it asks all: file ids, the entries of a name and rows come in the order of
  the saves. `load_order_test.cpp` builds a project from its first file on and from its last.
  `crowded_names_test.cpp` and, for Python, `crowded_members_test.cpp` do the same where 130
  classes have each name, with a row for each way an edit gets past that crowd.
  `ResolveStats::files_resolved` is the counter the tests assert on.
- **Synthesized**: test file → subject file by naming (`foo.test.ts`,
  `test_foo.py`, `FooTest.java`, `foo_test.go`, `foo_spec.rb`), preferring an
  imported subject; test function → subject function (`test_load` → `load`).
  Only full pairs. A route's handler that no reference spells is linked here too
  (`resolve/routes.cpp`): the function a decorator or an annotation is on
  (`resolved`), and the action a string names by convention (`users#show`:
  `heuristic`); every other handler is an ordinary reference in the route
  ([Routes](../plugins/authoring.md#routes)). Emit → listen is not done.

Goldens: `tests/analysis/fixtures/<language>/resolve/` is a small project;
`_expected.edges` lists its edges (minus `contains`) with provenance, and
regenerates with `bin/dev golden`.

Precision/recall against real indexers: `bin/qa scip <repo>`
([qa.md](../engine/qa.md#ground-truth-binqa-scip)); the goldens are the unit-level
evidence. When you build the P2 partial-path resolver (stack-graphs style), land
it behind the same goldens and the SCIP baseline.

## Search and ranking (slice 11)

`index::SymbolTable` holds one row per definition in struct-of-arrays columns
(name, qualified name, kind, language, path, byte and line span, graph node,
body and signature XXH3, doc head, PageRank, flags); removing a file
tombstones its rows. `index::IntervalIndex` answers `file:line` → innermost
definition in O(log n + depth). `search::SymbolSearch` is built from a settled
table and is immutable:

1. `parse_query` splits names, qualified names (`App.run`, `Store::get`), a
   path (`src/app.ts:App.run`) and stemmed BM25 terms; sentences are tokenized
   server-side, stopwords dropped. `SymbolSearch::read` (`search/query_meaning`) then asks
   the index whether two words are two names or a topic, which name words spell when
   joined, and which of them nothing has.
2. Candidates per name: exact and prefix hits on the normalized-name array,
   trigram AND (segment-head trigrams, so `pcon` finds `parseConfig`) scored by
   the fuzzy DP; only when nothing matched, a some-of-trigrams pass scored by
   bounded Damerau-Levenshtein (typos). BM25 over subwords, qualified-name
   parents, path segments and the doc head runs for questions, or when names
   matched fewer than three symbols well. For a question `Question::answer`
   (`search/question`) replaces the name score: what a row has of it. The postings keep,
   per term, how many doc comments say it, which is half of what a word weighs
   (`Bm25Index::rarity`).
3. `rank::score`: `name × kind prior × (1 + log(1 + PR·N)) × proximity ×
   (1 + BM25) × provenance`, tests, vendored/generated code and what stands beside
   code (`index/beside_code`) × 0.6 unless the query mentions tests or that file; qualified and path matches boost, mismatches demote.

`rank::PageRankJob` runs pull PageRank over calls + references + imports
(candidate edges weigh 1/K) after a settle when more than 1% of edges changed;
`personalized()` seeds it for context packs. It iterates its own CSR today;
switch it to `graph_lite_pagerank` when graph-lite ships that entry point
(plan slice 05 / PR #62) — the CSR build and the iteration are the only code
that goes.

Labelled queries: `tests/analysis/fixtures/search/queries.tsv` over
`fixtures/search/corpus/` (camelCase fragments, typos, `file.ts:Class.method`,
questions), top-3 hit rate ≥ 0.9 gated in `analysis_search_quality_test`.
Latency: `analysis_search_bench` (not a ctest; run from `build/release`).

When you add `text_scan` (literal grep over mapped files, hits → enclosing
symbols), follow the search bench above. Prefix-array front-coding only pays past
~32 MB of names.

## What it owns

| Concern            | Shape                                                                                        |
| ------------------ | -------------------------------------------------------------------------------------------- |
| Node type tags     | The vocabulary — `function`, `class`, `module`, `file` — defined here, opaque to the library |
| Edge type tags     | `contains`, `calls`, `imports`, `references`, … and their `*_candidate` twins                |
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

## Types (Tier 3)

[`../architecture/tiers.md`](../architecture/tiers.md#tier-3-today)
has the design; the files:

| Path                                               | Job                                                                                     |
| -------------------------------------------------- | --------------------------------------------------------------------------------------- |
| `types/term`                                       | Hash-consed terms, union-find variables with levels, per-file arena                     |
| `types/extensions` · `receiver_methods`            | What a member read gives when the type has no such member; methods declared outside it  |
| `types/hoist`                                      | The names a block declares, known before it is read                                     |
| `types/solver` · `members` · `calls` · `wakeup`    | Worklist unification, occurs check, budget; waiting constraints, each woken on a change |
| `types/doubts`                                     | What rests on a value nothing typed has no type: marks, after the solver is done        |
| `types/rules`                                      | One row per node type, from each plugin's `types`                                       |
| `types/parts`                                      | What a row's `name`, `value`, ... select: a field, or a path of child types and tokens  |
| `types/generator` · `declarations` · `expressions` | The tree walk: scopes, hoisting, let-generalization, classes, metatables, generics      |
| `types/bindings` · `members_gen`                   | Declarations and assignments; class members (Python bodies, parameter properties)       |
| `types/doc_types`                                  | A JSDoc comment's `@type`, `@param` and `@returns`, read as annotations                 |
| `types/declarators`                                | C's nested declarators: the name inside, the type they make of the declaration's        |
| `types/values` · `self_calls`                      | Bodies as values, names every write agrees on; bare calls, open class bodies (Ruby)     |
| `types/diagnostics`                                | Certain-only diagnostics: arity, a member a closed class lacks                          |
| `types/infer` · `render`                           | `FileTypes`: typed sites, hover (`at`), inlay hints, diagnostics, the golden dump       |
| `types/annotate`                                   | Receiver and definition types into FileFacts, for the resolver                          |
| `types/places`                                     | Where the file writes each type's name, so that it is looked up there                   |

Extraction runs it for every file of a language with type rules (budgeted,
cancellable); the rules' fingerprint is part of the extractor version. The
resolver tries a typed receiver before any Tier 2 receiver rule: the type's
class (or a qualified owner, for a Lua class table) and its member, or — for
`x = make()` with `make` in another file — `make`'s `Defs::type`, or a member
path through types from other files (`Repo find()`: what `find` of the
imported `Repo` returns), each hop a certain lookup in the file that declares
it. `Repo apply()~` is what `apply` returns, or the `Repo` itself where the type
has no such member; `Repo store~IStore` is the field, or an `IStore`. Every file's imports are resolved before any file's references, so a hop
into another file never depends on resolution order. Goldens:
`tests/analysis/types/fixtures/` (types with provenance) and
`tests/analysis/types/projects/` (edges); `analysis_types_receiver_test` pins the
candidate → certain gain, that no Tier 2 certain edge is lost, and that every
edge Tier 3 adds is one SCIP ground truth (`_scip.tsv`, from
`scripts/fixtures/scip-truth.ts`) confirms.
