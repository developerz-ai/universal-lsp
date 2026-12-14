# Writing a language plugin

A plugin is a directory with `plugin.lua` at its root. `plugin.lua` returns one
table: who the plugin is, which files it serves, which tree-sitter grammar parses
them, which queries to run, and the tier tables that teach the engine the
language. Every key is listed in the generated [schema.md](schema.md); this page
explains how to use them, tier by tier. The reference plugin is
[`plugins/lua/`](../../plugins/lua/plugin.lua).

The engine reads the table once, validates it strictly, and compiles it to native
structs. Lua is not consulted per syntax node. It runs only for the callbacks a
plugin declares for irregular cases.

> Status: loading, validation, budgets, the sandbox and the registry ship, and
> the official plugins drive extraction: analysis builds every language's
> `ExtractionRules` from its plugin (`rules_from_plugin`), with no per-language
> C++ data. Graph consumers of `test_markers`, `entrypoints`, `frameworks` and
> `string_literals` land with later plan 101 slices.

## What a plugin may never do

- Spawn a process.
- Open a network connection.
- Depend on an external binary.

This is the product, not only a sandbox policy: a language's capability must never
depend on what is installed on the machine (ADR
[0003](../architecture/decisions/0003-no-external-language-servers.md)).

## Depth: T1+tags or T2+T4

[ADR 0005](../architecture/decisions/0005-language-tiers-deep-and-breadth.md)
gives every language one of two declared depths:

| Level   | Needs                                                                                                                                                 |
| ------- | ----------------------------------------------------------------------------------------------------------------------------------------------------- |
| T1+tags | identity, `languages`, `grammar`, and `queries` (at least `tags` and `highlights`). No C++.                                                           |
| T2+T4   | the above plus `scopes`, `imports`, `receivers`, `test_markers`, `entrypoints`, `frameworks`, goldens and SCIP-measured accuracy (plan 101 slice 18). |

Promotion from one to the other is a plugin change, never an engine change.
What ships at which level: [languages.md](languages.md), generated from the
registry.

## A T1+tags plugin in two files

```
plugins/toml/
├── plugin.lua
└── queries/
    ├── tags.scm
    └── highlights.scm
```

```lua
return {
  name = "toml",
  version = "0.1.0",
  engine = ">=0.0",
  languages = {
    { id = "toml", extensions = { ".toml" }, filenames = { "Cargo.lock" } },
  },
  grammar = { official = "toml" },
  queries = {
    tags = "queries/tags.scm",
    highlights = "queries/highlights.scm",
  },
}
```

Then check it the way the daemon loads it (`ulsp plugin check <dir>`; the library
function is `plugin::check_plugin_dir`). An error names the file, the key and the
fix:

```
plugin error at plugins/toml/plugin.lua: key 'languages[1].extensions[1]' is "toml",
not an extension (fix: write it with the leading dot, e.g. ".toml")
```

## Identity, files and grammar

| Key         | Rule                                                                                                                         |
| ----------- | ---------------------------------------------------------------------------------------------------------------------------- |
| `name`      | `[a-z][a-z0-9_-]*`, unique among loaded plugins.                                                                             |
| `version`   | The plugin's own `MAJOR.MINOR.PATCH`.                                                                                        |
| `engine`    | `">=MAJOR.MINOR"`. A plugin needing a newer engine is refused, never half-loaded.                                            |
| `languages` | One entry per language id. Each needs at least one of `extensions` (with the dot), `filenames`, `shebangs`.                  |
| `grammar`   | `{ official = "<id>" }` for a grammar compiled into the engine. See [Bringing your own grammar](#bringing-your-own-grammar). |

Two plugins claiming the same plugin name, language id, extension or file name is
an error naming both. File selection: exact file name first, then the longest
extension (`x.d.ts` tries `.d.ts` before `.ts`), then the `#!` line, where shebang
`lua` matches `#!/usr/bin/env lua5.4`.

An extension two languages use belongs to one of them; the other lists it under
`shared_extensions` with the `content_markers` that claim a file. `.h` is C's, and C++
takes the ones whose text holds a construct no C file can:

```lua
{ id = "cpp", extensions = { ".cpp" },
  shared_extensions = { ".h" }, content_markers = { "class * {", "std :: *" } }
```

A marker is tokens with one space between them, `*` any one word. Comments,
string and character literals, preprocessor directives and `[[attributes]]` are not
searched, the whole file is, and one match decides. Write only what the other language
cannot hold: `class x;` is C too. An `extern "C"` guard around C declarations leaves a
header C; a `#ifdef __cplusplus` block with a class in it makes it C++, whose
grammar reads both halves. `[languages]` in `ulsp.toml` overrides the answer.

## Tier 1: queries

`queries` maps a kind to a `.scm` file relative to the plugin dir, or to inline
query text. Capture names follow the Zed/Helix conventions, so existing query files
port as they are.

| Kind          | Drives                                 | Key captures                                                      |
| ------------- | -------------------------------------- | ----------------------------------------------------------------- |
| `tags`        | definitions, references, symbol search | `@definition.<kind>`, `@reference.<kind>`, `@name`                |
| `locals`      | scopes in query form                   | `@local.scope`, `@local.definition`, `@local.reference`           |
| `highlights`  | semantic tokens                        | `@keyword`, `@function`, ...                                      |
| `folds`       | folding ranges                         | `@fold`                                                           |
| `outline`     | document symbols                       | `@item`, `@name`, `@context`                                      |
| `injections`  | embedded languages                     | `@injection.content`, `@injection.language`                       |
| `textobjects` | function/class/parameter selections    | `@function.outer`, `@class.inner`, ...                            |
| `facts`       | FileFacts beyond `tags`                | `@import`, `@test`, `@literal.<kind>`, `@qualifier`, `@name.path` |

A query path must stay inside the plugin dir: no absolute path, no `..`. Official
plugins have every query compiled against their grammar in `plugins_official_test`.

`highlights` is the only source of an editor's colours: a plugin without one has
no semantic tokens. The rule is that of tree-sitter's own highlighter, so an
upstream `highlights.scm` ports with its order kept:

- On one node the **last** pattern in the file wins. Generic patterns go first
  (`(identifier) @variable`), the ones that refine them after.
- An **inner** node paints over the one around it, wherever the patterns stand. The
  outer token is split around it: in `"a ${b} c"` a `@string` on the whole keeps
  `"a ` and ` c"`. Capture the token you mean, not the node that holds it.
- `@none` and `@embedded` take the colour away: plain text inside a coloured node.
  A capture name the engine has no style for (`engine/src/lsp/highlight.cpp`)
  paints nothing and hides nothing.
- `#is-not? local` sees the plugin's `locals` query.
- An injected region is painted by its own language, over its host.

A file copied from a grammar starts with its origin, copyright and SPDX id; one
written here starts with `; Authored here: <why>`. Guard:
`scripts/lint/plugin-query-notices.ts`.

Extraction reads `tags`, `facts`, `locals` and `injections`. A plugin without
`tags` extracts with its grammar's own `tags.scm`. `locals` runs only when a
`tags` or `facts` pattern uses `#is? local` / `#is-not? local` or captures
`@reference.local`. `injections`
are analysed, not only highlighted: inject a region only when it really is that
language (Rust macro token trees are not Rust items, so plugins/rust injects
nothing). `facts` speaks the capture vocabulary in
`analysis/include/analysis/extract/rules.hpp`; `@literal.<kind>` takes a
`string_literals` kind (`route`, `env_var`, `sql_table`, ...), anything else is
refused when the language is first used. `@scope.file` marks a region whose
definitions only their own file sees (a C++ anonymous namespace, a `static`
function): no other file's lookup lands on them, except that such a definition in a
C or C++ header belongs to the files that include the header before the use.

Seven more captures say what a shape alone does not:

- `@reference.skip`: nothing in the region is a use. Elixir's `@spec get(Item.t()) :: Item.t()`
  calls nothing; TypeScript's `ns.Store` is one name, not also a `Store`.
- `@reference.local`: the use means a local variable when the plugin's `locals` query shows one of
  that name in a function around it: after `const run = pick()`, `run()` is no call of a `run`
  elsewhere. Needs `queries.locals`, whose walk adds up to a third to the extraction time of a
  language with no other use for it.
- `@name.arguments`: text that ends the definition's qualified name, not its name: C++'s
  `struct formatter<int>` is a `formatter` named `formatter<int>`, beside the template it specializes.
- `@import.prefix`: the part every entry of a grouped import shares. `alias Shop.{Item, Price}`
  with `@import.prefix` on `Shop` and `@import.source` on each entry gives `Shop.Item` and
  `Shop.Price`. With no brace between them the source follows the prefix directly: PHP's
  `__DIR__ . '/x.php'`. Capture the constant as `@import.name` too: that is what tells
  it from a literal path that only spells `__DIR__/`.
- `#strip! @import.name`: cuts the front of the name an import binds: Elixir's `alias Shop.Repo`
  binds `Repo`.
- `@reference.write.also`: a write beside another use of the same name: Ruby's `x.level += 1` calls
  `level`, then `level=`.
- `@definition.<kind>.member`: written inside a function, owned by the class around it: a PHP
  promoted parameter, Ruby's `@radius = 1`. The first per qualified name is kept, and what the
  declaration refers to still belongs to the function.
- `@reference.inherit` with a `@qualifier`: the base belongs to the type the qualifier names in this
  file: Swift's `extension Outer.Inner: Base`.
- `@reference.inherit.unnamed`: something has the base, but nothing with a name: Ruby's
  `Class.new { include M }`, `base.extend(M)`, an `include` in a script. No definition gets the
  base, the file refers to `M`, and a call in `M` that depends on its includers is a candidate. A
  plain `@reference.inherit` on the same name wins, so a broad `unnamed` pattern can follow the
  precise ones.

### `locals` captures

A `@local.definition` is visible from its own place to the end of the innermost `@local.scope`
around it. Where a language says otherwise:

- `@local.after` on a declaration: its names are visible only past its end. Lua's `local x = x()`
  calls the outer `x`.
- `@local.scope.from` with `@local.scope.to`: one scope from the start of the first node to the end
  of the second. Java's `try (R r = open()) { }` declares `r` for the body, not for `finally`.
- `@local.scope.function`: a scope whose code runs when it is called, so a use in it sees what was
  assigned to an outer local further down.
- `@local.hoisted` on a name or pattern: what it binds is visible in the whole
  `@local.scope.function` around it, whatever block it is in: JavaScript's `var`. Names bound in a
  scope inside the pattern stay there. With no such scope around, the file has it.
- `@local.definition.initializer` with `@local.scope.member`: the name is not visible from inside a
  member scope nested in its own scope: the `n` of Kotlin's `class C(n: Int)` is for the property
  initializers and `init` blocks, not for the functions. `@local.definition` on the same name as
  well makes it visible everywhere.

### `extraction`

How a definition reads, beyond its node:

```lua
extraction = {
  qualifier = "::",                                   -- joins Outer::inner; default "."
  keywords = {                                        -- tokens before the name
    { token = "pub", visibility = "public" },
    { token = "async", modifiers = { "async" } },
  },
  wrappers = { "export_statement" },                  -- parents whose head tokens count
  name_visibility = "capitalized_is_public",          -- Go; "underscore_is_private": Python
},
```

## Tier 2: scopes and imports

### `scopes`

```lua
scopes = {
  scopes = { "chunk", "do_statement", "function_declaration", "function_definition" },
  definitions = {
    { node = "function_declaration", kind = "function" },        -- name field defaults to "name"
    { node = "for_numeric_clause", kind = "variable" },
  },
  references = { "identifier" },
},
```

`kind` is one of the node kinds of the code graph (`function`, `method`, `class`,
`variable`, ... — [schema.md](schema.md#scopes)). The `locals` query states the
same facts in query form; ship it either way, it is what editors reuse.

### `imports`

`calls` lists callees whose first string argument is an import spec (`require`);
`nodes` lists node types holding a spec in a string child (`import_statement`).
`resolvers` turn a spec into a file, tried in order; the first root of the
first resolver with an existing candidate wins, with every candidate that exists
under it. A suffix the spec already ends with is not appended again
(`require "x.rb"`). `wildcard = true` says an import brings every top-level name
of its target into scope (Ruby `require`).

Languages whose resolution needs project semantics resolve natively in
`analysis/src/resolve` (JS/TS: tsconfig and package.json; Python: packages and
relative dots; Rust: crates and module files; Go: go.mod; Java: package dirs;
C/C++: include dirs). Their plugins declare the import forms only; declaring
`resolvers` there is refused at resolution time. PHP is split: a `use`
namespace resolves natively by composer.json PSR-4, a `require` path by the
plugin's resolvers.

| `kind`     | Resolves `spec` as                                                             | Keys                             |
| ---------- | ------------------------------------------------------------------------------ | -------------------------------- |
| `relative` | a path from the importing file's directory                                     | `separator`, `suffixes`          |
| `rooted`   | a path from each of `roots` (default: the workspace root)                      | `roots`, `suffixes`              |
| `module`   | `separator` replaced by `/`, then like `rooted`                                | `separator`, `roots`, `suffixes` |
| `callback` | whatever `fn(spec, importing_file)` returns: a path, a list of paths, or `nil` | `fn`                             |

Lua's `require("a.b")`:

```lua
imports = {
  calls = { "require" },
  resolvers = {
    { kind = "module", separator = ".", roots = { "", "lua/", "src/" }, suffixes = { ".lua", "/init.lua" } },
    { kind = "relative", separator = ".", suffixes = { ".lua", "/init.lua" } },
  },
},
```

A convention no table expresses gets a callback
([`tests/engine/plugin/fixtures/toy-lang`](../../tests/engine/plugin/fixtures/toy-lang/plugin.lua)):

```lua
{ kind = "callback", fn = function(spec, importing_file)
    if spec:sub(1, 1) == "@" then return "vendor/" .. spec:sub(2) .. ".toy" end
    return nil  -- no answer: the next resolver, or unresolved
  end },
```

### `receivers`

How `x.m()` finds the type of `x` without Tier 3 (P1.5): the spellings
around a name that lexical hints read. Absent, a language gets `.`/`?.`/`::`
member access, `new Foo(` constructions and `x: Foo` annotations only.

```lua
receivers = {
  member_access = { "arrow" },     -- also `obj->m` (C, C++, PHP); "colon": `obj:m` (Lua)
  constructions = { "type_call" }, -- `x = Foo(...)` binds x: Foo (Python, Kotlin, Swift);
                                   -- "literal" `Foo{...}`, "new_method" `Foo.new`
  declarations = "type_name",      -- `Foo x` (Java, C#); "name_type": `x Foo` (Go)
  implicit_self = true,            -- a bare `m()` in a class may be `this.m()`
  directory_package = true,        -- a directory's files share one namespace (Go, JVM)
  members_only = true,             -- `x.f()` is never a free function (C, C++)
  unseen_names = "module",         -- what a bare name the file never shows can mean
},
```

`unseen_names` decides what one definition of a name is worth to a file that
neither declares nor imports that name. State what the language does:

| Value          | A name from another file                                                                | For example      |
| -------------- | --------------------------------------------------------------------------------------- | ---------------- |
| `"module"`     | needs an import: no edge                                                                | Python, Go, Rust |
| `"es_module"`  | the same, except from a file with no import or export, a script: a candidate            | TypeScript       |
| `"package"`    | is seen when both files declare the same package                                        | Java, Kotlin     |
| `"namespace"`  | is seen when declared outside every namespace; inside one, functions and constants only | PHP              |
| `"linker"`     | is certain for a function or variable with external linkage, a candidate for a type     | C                |
| `"workspace"`  | is certain for any top-level definition: everything loads into one namespace            | Ruby             |
| `"candidates"` | may be meant: a candidate, never a certain edge                                         | the default      |

Leaving it out means `"candidates"`. Before this key existed, a plugin without
it got a certain `name_unique` edge for any name defined once in the workspace,
which was wrong whenever the name came from a library or a builtin. Definitions
under an `@scope.file` capture are never seen from another file, but for a C or C++
header's, which its includers see; those under `@scope.global` always are.

A binding is a hint: the resolver acts on it only when the type resolves to a
class-like definition, and the edge it gives is `heuristic`. Declare only what
the language really spells: `type_call` in a language where `Foo(x)` may be a
function (Go conversions, Rust enum variants) would bind a wrong type.

## Agent facts: tests, entry points, frameworks, string literals

```lua
test_markers = {
  files = { "spec/**/*_spec.lua" },          -- globs over workspace-relative paths
  calls = { "describe", "it" },              -- callees that declare a test
  function_prefixes = { "test_" },
  annotations = { "Test" },
},
entrypoints = { files = { "main.lua", "bin/*.lua" }, functions = { "main" } },
frameworks = {
  { name = "lapis", detect = { "config.lua" },   -- empty detect: always on
    routes = {
      { calls = { "app:get" }, method = "GET" },  -- path_argument = 1, handler_argument = 2
    } },
},
string_literals = {
  { kind = "env_var", calls = { "os.getenv" } }, -- argument = 1
},
```

These feed the graph's `tests`, reachability, route-to-handler and cross-language
`mentions` edges. Argument positions count from 1, as Lua does.

## Completion

```lua
completion = {
  keywords = { "and", "break", "do" },
  snippets = { { label = "if", body = "if ${1:cond} then\n\t$0\nend", detail = "if block" } },
},
```

Snippet bodies use LSP snippet syntax.

## Callbacks

A callback is a Lua function in a place [schema.md](schema.md) allows one (today:
`imports.resolvers[].fn`). Rules:

- **Pure.** Same input, same output. No I/O, no globals carried between calls.
- **Small.** An escape hatch for an irregular construct. If most of a language is
  callbacks, the declarative schema is missing something: say so in an issue.
- **Values only.** Arguments and results are nil, booleans, numbers, strings or a
  list of strings. Anything else is an error.
- **Deterministic `plugin.lua`.** Each worker thread runs `plugin.lua` again in
  its own Lua state and must find every function where the load found it.

### Budgets

| Limit                            | Default                             | On overrun                                                                            |
| -------------------------------- | ----------------------------------- | ------------------------------------------------------------------------------------- |
| VM instructions per callback     | 100 000                             | the construct resolves to **unknown**; the plugin's `budget_exceeded` counter goes up |
| VM instructions for `plugin.lua` | 10 000 000                          | the plugin is refused at load                                                         |
| Memory per Lua state             | 64 MiB (all plugins on that thread) | as above; a refused allocation is retried after a collection first                    |

An overrun is sticky for the rest of the call: `pcall` cannot swallow it. A Lua
error resolves to unknown too and counts under `errors`.

### The sandbox

Available: the base library, `string`, `table`, `math`, `utf8`, `os.clock`.
Absent: `io`, the rest of `os`, `package`/`require`, `debug`, `coroutine`,
`dofile`, `loadfile`, `print`, `collectgarbage`, `string.dump`. Changed, because
the instruction hook cannot see inside a C function:

- `load` takes text only (never bytecode), at most 1 MiB, in a fresh environment;
- `setmetatable` refuses `__gc`;
- `string.find/match/gmatch/gsub` refuse a pattern whose worst-case backtracking
  cost, `(len+1)^(quantifiers+1)`, exceeds 10^8 — use a plain `find` or a shorter
  subject;
- `string.rep` of an empty string returns `""`; `table.move` refuses ranges over
  2^24 elements.

Each plugin has its own environment with its own copies of the library tables.

## Coverage is allowed to be partial

Start with the everyday subset and expand. An unsupported construct degrades to
**unknown**, never to a guess: an agent acts on a confident wrong answer.

## Distribution

- **Official plugins** live in `plugins/<dir>/` and are compiled into the binary
  (`cmake/EmbedPlugins.cmake`): no install step, no plugin file read at runtime.
- **Community plugins** live in their own git repositories. Until git install
  lands (plan 101 slice 21 decides the transport), one loads from a local
  directory.
- **`ulsp.lock`** pins a project's community plugins, checked in beside
  `ulsp.toml`:

  ```toml
  version = 1

  [plugin.toy-lang]
  git = "https://example.com/toy-lang.git"
  commit = "0123456789abcdef0123456789abcdef01234567"
  ```

  Full commit ids only: a tag or a short hash can move.

## Bringing your own grammar

tree-sitter grammars are written in JavaScript and compiled to C: a
plugin-build-time step the engine never sees. A plugin may declare a library it
built:

```lua
grammar = { path = "grammar/libtree-sitter-toy.so", symbol = "tree_sitter_toy", abi = { min = 14, max = 15 } },
```

The declaration is validated today, then refused with a message saying community
grammar loading is not supported yet. Until it is, use a grammar the engine ships
(`grammar = { official = "<id>" }`).

## Tier 3

`types` gives a language typed hover, inlay hints and Tier 3 receiver typing
(`x.m()` resolved certain when `x`'s type is proven). It is one row per node
type, each with a `role` and the field names where its parts are
([schema](schema.md#types)); the engine's constraint generator reads the tree
through them, and anything no row describes is unknown — never guessed.

```lua
types = {
  style = "lua",                       -- how hovers spell types
  nullish = { "nil" },
  metatables = { { call = "setmetatable", argument = 2 } },
  nodes = {
    { node = "number", role = "literal", type = "number" },
    { node = "identifier", role = "identifier" },
    { node = "assignment_statement", role = "binding", names = "variable_list",
      values = "expression_list", assign = true, local_under = "variable_declaration" },
    { node = "dot_index_expression", role = "member", object = "table", property = "field" },
    { node = "function_call", role = "call", callee = "name", arguments = "arguments" },
    { node = "for_generic_clause", role = "declares", names = "variable_list" },
    -- ...
  },
},
```

Rules of thumb:

- **Every binding form needs a row**, or a `declares` row that names its names
  with no type. A binding the rules miss would read as an outer variable of the
  same spelling — a confidently wrong type.
- Only `operator` rows may share a node type (one row per result type),
  `literal` rows too (`operators` lists the prefixes before the quote that
  give that row's type: Python's `b'x'` is `bytes`; the row without them is
  the default), plus one `annotation` row beside any other: Python's
  `identifier` is a name read in an expression and a type in an annotation.
- An annotation `form` says how to read a type node: `wrapper`, `primitive`,
  `named`, `generic`, `array`, `union`, `literal`. Type parameters are
  variables (a generic function is instantiated per call, a generic class's
  members see each use's type arguments); a bounded one (`T extends Base`) is
  unknown, as are `opaque` names (`any`). `primitives` names annotation names
  that are the literal rows' types (Python `int`); `optional_type` and
  `union_type` name generics that are unions (`Optional[T]`, `Union[A, B]`).
- A `class` row reads interfaces and object type aliases too: a body of
  `field`/`function` rows is a nominal type with members; a body an annotation
  row reads (`type A = B | C`) is an alias.
- Diagnostics are opt-in and certain-only: `strict_arity` (a call's count
  outside what the function declares) and `closed_classes` (a member a class
  and every base lack; `object_members` lists what every instance has).
- `plugins/lua`, `plugins/typescript` (and `tsx`) and `plugins/python` are the
  worked examples. The golden dumps under `tests/analysis/types/fixtures/` show
  what each produces.

## Testing a plugin

- `plugin::check_plugin_dir` (`ulsp plugin check`) for the load itself.
- `plugins_official_test`: every query of every official plugin compiles
  against its grammar; every `string_literals` kind and every framework with
  `routes` has its `@literal.<kind>` capture in `facts.scm`; `typescript` and
  `tsx` (and the ECMAScript part of `javascript`) carry the same queries.
- `plugins_golden_test`: each sample under `tests/plugins/<language>/` is run
  through its plugin; the outline, the FileFacts (definitions, references,
  imports, tests, routes, env vars, SQL tables) and the resolved edges with
  provenance must equal `<sample>.golden`. A change that alters output alters a
  golden, visibly, in the diff: `bin/dev golden`, then review it.
  `<sample>.highlights.golden` holds the colours, painted by the engine's own
  `lsp::highlight`, and `<sample>.scopes.golden` the scopes: required of the
  languages in `kDeepLanguages`, checked for others where the file exists.
- `plugins_languages_doc_test`: [languages.md](languages.md) equals what the
  registry renders. After adding or changing a plugin:
  `ULSP_REGENERATE=1 ctest --preset dev -R plugins_languages_doc`.
- `analysis_file_facts_golden_test` and `analysis_resolve_golden_test` pin the
  same plugins over the analysis fixtures (multi-file resolution included).
