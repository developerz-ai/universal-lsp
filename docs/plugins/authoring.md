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

> Status, as of 2026-12: loading, validation, budgets, the sandbox and the
> registry ship, and the official plugins drive extraction: analysis builds every
> language's `ExtractionRules` from its plugin (`rules_from_plugin`), with no
> per-language C++ data. What reads each key: [What the engine reads](#what-the-engine-reads).
> What 1.0 promises to keep, and what a minor release may change:
> [stability.md](../engine/stability.md#plugins). A community
> plugin installs from its git repository, is pinned in `ulsp.lock`
> ([distribution.md](distribution.md)), and `ulsp serve` serves it to that
> project beside the official plugins
> ([A community plugin, end to end](#a-community-plugin-end-to-end)).

## What a plugin may never do

- Spawn a process.
- Open a network connection.
- Depend on an external binary.

This is the product, not only a sandbox policy: a language's capability must never
depend on what is installed on the machine (ADR
[0003](../architecture/decisions/0003-no-external-language-servers.md)).

## How deep a language goes

A language has the tier its plugin's rules reach ([tiers.md](../architecture/tiers.md)).
`ulsp status` and [languages.md](languages.md) name it, and nothing else decides it:

| Tier        | Needs                                                                                                                                                                       |
| ----------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `syntax`    | identity, `languages`, `grammar`, and `queries` (at least `tags` and `highlights`)                                                                                          |
| `structure` | the above plus `queries.locals`; with it come `facts`, `imports`, `receivers`, `entrypoints`, goldens, and accuracy measured against a compiler's index (plan 101 slice 18) |
| `semantics` | the above plus `types`                                                                                                                                                      |

`relationships`, the fourth, needs nothing more: the graph is made of what the others found.
Going from one to the next is a plugin change, never an engine change.

## A plugin in two files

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
  engine = ">=1.0",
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

Then check it the way the daemon loads it: `ulsp plugin check <dir>`
(`plugin::check_plugin_dir`, `engine/include/engine/plugin/registry.hpp`; from a test,
as [`tests/plugins/community_plugins_test.cpp`](../../tests/plugins/community_plugins_test.cpp)
does). An error names the file, the key and the fix:

```
plugin error at plugins/toml/plugin.lua: key 'languages[1].extensions[1]' is "toml",
not an extension (fix: write it with the leading dot, e.g. ".toml")
```

## Identity, files and grammar

| Key                   | Rule                                                                                                                          |
| --------------------- | ----------------------------------------------------------------------------------------------------------------------------- |
| `name`                | `[a-z][a-z0-9_-]*`, at most 64 characters, unique among loaded plugins.                                                       |
| `version`             | The plugin's own `MAJOR.MINOR.PATCH`.                                                                                         |
| `engine`              | `">=MAJOR.MINOR"`: that minor or a later one **of the same major**. Any other engine refuses the plugin, never half-loads it. |
| `description`         | Optional. One line, printed by `ulsp plugin check`.                                                                           |
| `languages`           | One entry per language id. Each needs at least one of `extensions` (with the dot), `filenames`, `shebangs`.                   |
| `languages[].aliases` | Other names for the language: editor modelines (`ft=py`), Markdown fence info strings, injection names.                       |
| `grammar`             | `{ official = "<id>" }` for a grammar compiled into the engine. See [Which grammar](#which-grammar).                          |

Two plugins claiming the same plugin name, language id, extension or file name is
an error naming both. File selection: exact file name first, then the longest
extension (`x.d.ts` tries `.d.ts` before `.ts`), then the `#!` line, where shebang
`lua` matches `#!/usr/bin/env lua5.4`. A file none of them tells is read in the language of the C
or C++ file that includes it: `#include "commands.def"`.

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
query text: a value ending in `.scm` is a path, anything else holding `(` or `@` is
query text (`engine/src/plugin/manifest.cpp` `read_query`). A plugin in this repo
keeps each query in a file: the build refuses inline text there. Capture names follow
the Zed/Helix conventions, so existing query files port as they are.

| Kind         | Drives                                                                           | Key captures                                                                                               |
| ------------ | -------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------- |
| `tags`       | definitions, references, symbol search                                           | `@definition.<kind>`, `@reference.<kind>`, `@name`                                                         |
| `locals`     | scopes in query form                                                             | `@local.scope`, `@local.definition`, `@local.reference`                                                    |
| `highlights` | semantic tokens                                                                  | `@keyword`, `@function`, ...                                                                               |
| `folds`      | compiled and checked; folding ranges come from the tree (see below). Provisional | `@fold`                                                                                                    |
| `outline`    | compiled and checked; `plugins_golden_test` prints it. Provisional               | `@item`, `@name`, `@context`                                                                               |
| `injections` | embedded languages                                                               | `@injection.content`, `@injection.language`                                                                |
| `facts`      | FileFacts beyond `tags`                                                          | `@import`, `@test`, `@definition.route`, `@literal.<kind>`, `@qualifier`, `@name.path`, `@name.declarator` |

An `injections` query whose every pattern has a `#set! injection.text "~H|~L"` is run only on a
file with one of the texts: a language that seldom holds another says so.
Where the text is common, `#set! injection.node "call_expression/template_string"` says more: the
node, right below the one before the slash, without which the pattern matches nothing. Most
TypeScript has a backtick, and few files a tagged template. An index then searches only the files
whose tree has one, if every pattern says it. A name that no node of the grammar is, is refused.
Guard: `Injections.AFileWithoutTheNodesOfAPatternIsNotSearched`.

Say whose the embedded text is. The `<script>` of a page and the C of LuaJIT's `ffi.cdef` are parts
of the program around them. A string is not: a pattern for one (`<<~RUBY`, `R"sql(...)sql"`,
``gql`...` ``) has `#set! injection.apart`. What the string defines is then found by `search` and
seen in the outline, and only the string itself uses it: a stub that a test writes to a file is no
class of the program. What it imports, and a test or a route in it, is not the file's. A name it uses
and does not define may still be the program's, where both are one language. Guard:
`QuotedPrograms.EveryLanguageSaysWhatItsEmbeddedTextIs`.

As of 2026-12 the LSP builds `documentSymbol` from the extracted definitions and
`foldingRange` from the syntax tree (`engine/src/lsp/syntax.cpp`), not from
`outline` or `folds`. Leave them out of a new plugin: nothing reads them.

The `<kind>` of a definition is one of a closed list: `module`, `class`, `struct`,
`interface`, `enum`, `type`, `function`, `method`, `enum_member`, `constant`, `variable`,
`field`, `macro`, `section` (and `route`, below). It is part of the symbol's handle, so
pick by [kinds.md](kinds.md), which says what each construct of the shipped languages is,
not by the language's keyword: a trait is an `interface`. Two patterns of one query may
claim a name: a class with the token `enum` is an `enum`, whichever pattern stands first.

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
`@reference.local`. The predicate tests `@name`, or the capture it names:
`(#is-not? local @_req)` keeps a `require(...)` no parameter or local shadows.
`(#has-ancestor-through? @c call_expression directly_assignable_expression)` holds when,
past any ancestors of the first type that close as `@c` does (their last child opens
with the same token), the next is of one of the rest: a nesting of any depth one pattern
cannot spell (Swift's `self.cube[0][1][2] = l`; `self.make[0]()[0] = l` stops at the `()`).
`(#not-has-parent? @c dotted_name)` looks one node up, `(#not-has-ancestor? @c dotted_name)` all the
way: prefer the first on a pattern that matches every name of a file.
"At the top level" is a pattern that starts at the root, `(program [(lexical_declaration ...) ...])`:
those are run apart, and no deeper than they reach. One that starts at the declaration and asks
`(#has-parent? @c program)` is tried at each declaration of the file, and holds a match for every
alternative behind it open until the value comes
([measured](../engine/performance.md#measured-what-17-asks-of-a-file-2026-12-30)).
`(#has-field? @c source)` holds when the node has a child in that field. Ask it where the field
comes after a list the pattern goes through: written as `source: (_)` behind the list, each entry
leaves a match open until the node ends, and tree-sitter compares all open matches at every node.
`injections`
are analysed, not only highlighted: inject a region only when it really is that
language (what a Rust macro is given is mostly not Rust, so plugins/rust injects
nothing; the engine finds the calls that are given plain items). `facts` speaks the capture vocabulary in
`analysis/include/analysis/extract/rules.hpp`; `@literal.<kind>` takes `env_var`,
`sql_table`, `topic`, `event` or `css_class`, and what a project's settings say for
[`autoload`](#autoload-and-associations) (`autoload_root`, `autoload_ignore`, `library`, `acronym`);
anything else is refused when the language is first used. `#strip!` cuts what it matches out of one.
`@scope.file` marks a region whose
definitions only their own file sees (a C++ anonymous namespace, a `static`
function): no other file's lookup lands on them, except that such a definition in a
C or C++ header belongs to the files that include the header before the use.

These captures say what a shape alone does not:

- `@reference.skip`: nothing in the region is a use. Elixir's `@spec get(Item.t()) :: Item.t()`
  calls nothing; TypeScript's `ns.Store` is one name, not also a `Store`. With
  `@reference.skip.unowned` a reference with a `@qualifier` still is: `%User{age: integer()}`.
- `@reference.local`: the use means a local variable when the plugin's `locals` query shows one of
  that name in a function around it: after `const run = pick()`, `run()` is no call of a `run`
  elsewhere. On an assignment's target it keeps `count = 2` after `let count = 1` from writing
  an outer `count`; the write still types the local. On a read of a bare name it leaves out the
  parameters too; an import or a definition inside the function is no local, and resolves. With a
  receiver (`self.count`) the name is a member's, whatever local has it. Needs `queries.locals`,
  whose walk adds up to a third to the extraction time of a language with no other use for it.
- `@reference.macro`: the use of a macro where macros have names of their own (Rust's `twice!(1)`):
  it lands on a `macro` definition and never on a function, and its edge is a `calls`.
- `@reference.path`: a path of Rust's (`Color::Red`): the engine reads the value it names, and a
  capital before that as a type.
- `@reference.tokens`: a token tree of Rust, whose grammar leaves a macro's arguments unread. The
  engine reads the uses in it: as expressions in a macro known to take them (`assert_eq!`,
  `format!`), as candidates in any other.
- `@name.arguments`: text that ends the definition's qualified name, not its name: C++'s
  `struct formatter<int>` is a `formatter` named `formatter<int>`, beside the template it specializes.
- `@name.declarator`: a whole declarator of the C or C++ grammar in place of `@name`: the
  definition's name is the one inside it, however many `*`, `[]` and parentheses are around it
  (`void *(*copy)(const void *)` declares `copy`). A function's name defines nothing here.
- `@doc`: what a definition's own text says of it, a docstring. **A comment needs no capture**:
  in every language the comment that ends on the line above a definition is its doc, above
  its attributes, annotations and decorators, and above an `export` or a `template <...>`. A
  blank line below it, code before it on its line, a ruler (`// -----`), the file's licence
  and commented-out code make it none (`analysis/src/extract/doc_comments.hpp`). Its marks are
  read off the comment, so a plugin does not say how its language writes one.
- `@doc.attribute`: a statement before a definition that is its doc, with `@doc` on the text
  (Elixir's `@doc "Opens it."`), or that may stand between the two (`@spec`), without. An edit
  takes it as a part of the definition, as it does an attribute, an annotation and a decorator.
- `@import.prefix`: the part every entry of a grouped import shares. `alias Shop.{Item, Price}`
  with `@import.prefix` on `Shop` and `@import.source` on each entry gives `Shop.Item` and
  `Shop.Price`. With no brace between them the source follows the prefix directly: PHP's
  `__DIR__ . '/x.php'`. Capture the constant as `@import.name` too: that is what tells
  it from a literal path that only spells `__DIR__/`.
- `#strip! @name`: leaves the ends of a node out of the name, in its text and in its range, so a
  rename edits the name alone. The regex says which end: `"^:"` is for Ruby's `:realm`, `":\\s$"`
  for Elixir's `age: `, one token with its colon. On `@import.name` it cuts the name an import
  binds: Elixir's `alias Shop.Repo` binds `Repo`. On a definition's first `@qualifier` it cuts
  the owner path: Ruby's `class ::A::B::C::D` captures `::A::B::C` as `@qualifier.absolute` and
  strips `^::`. This regex and that of `#match?` are ECMAScript's; one that looks back at a
  group (`\\1`) is asked of no text of more than 256 bytes: such a one passes neither `#match?`
  nor `#not-match?`.
- `@binding` with `@binding.type`: the variable declared at this name holds a value of that type,
  for as long as the plugin's `locals` query says that the name means it: Elixir's `%User{} =
  user`. A reference whose `@qualifier` is the variable is then of that type. For a language with
  no `types` table; capture only what proves it. **Provisional**, as are the next two and
  `@reference.skip.unowned`: they may change in a minor release.
- `@scope.pattern`: a region that takes a value apart. What is captured in it as a
  `@reference.write` is a read: `%User{name: n}` before a `=` reads `name`, after it sets it.
- `(#set! reference.receiver "__MODULE__")` on a reference's pattern: its receiver, where no node
  of the match spells it: the `:id` of Elixir's `@enforce_keys [:id]` is a key of the module.
- `@reference.write.also`: a write beside another use of the same name: Ruby's `x.level += 1` calls
  `level`, then `level=`.
- `@reference.read.key`, `@reference.write.key`: a key of an object that is taken apart
  (`const { load } = deps`) or made (`{ load: x }`), beside any other use of the name there. It is
  a member of the type that `types` finds for the object; where it finds none, the key is dropped.
- `@definition.<kind>.member`: written inside a function, owned by the class around it: a PHP
  promoted parameter, Ruby's `@radius = 1`. The first per qualified name is kept, and what the
  declaration refers to still belongs to the function.
- `@definition.section.title`: a part of a program that is found by a title and that no name in code
  means (Ruby's `task :sweep do`, `shared_examples "a sum" do`). It is no owner: a class written in it
  has the name it would have beside it.
- `@definition.method.static`: a method of the class itself that no word of its own says is one
  (Rails' `scope :open, -> { ... }`).
- `@definition.method.delegated`: a method that a call makes, which calls one of another object:
  Ruby's `delegate :total, to: :cart` and `def_delegators :@cart, :total`. The engine reads the
  call around the name (`analysis/src/extract/ruby_delegates.cpp`): the options of Active Support
  and of Forwardable, and what the method is called on. **Provisional**: it may change in a minor
  release.
- `@definition.<kind>.until`: a definition only up to the first `@definition.until` of the file: PHP's
  `define('X', 1)` declares a global constant until a `namespace` statement stands before it. Say
  "none after that statement" this way: an optional sibling in front of what is wanted
  (`(namespace_definition)? @_ns (expression_statement ...)`) keeps a match open at every
  `namespace` of the file, and tree-sitter compares all open matches at every node.
- `@definition.skip`: the node has no definition, whatever else captures one at it. For a case told
  by what stands after the names: JavaScript's `const { a, b } = load()` defines them,
  `const { a, b } = require("x")` imports them.
- `@definition.implicit`, on the name of a definition that another pattern has: code runs it without
  writing that name: an operator, Kotlin's `operator fun get`, Lua's `__index`, the `main` that starts a
  program. Mark only what the language means by the name, a `main` at the top level and not a method
  of that name, and no constructor of `receivers.constructors`. It is left out of the
  list of what nothing uses, an answer about its uses says that such a run is not looked for, and
  `rename` refuses it. C++ operators, and the conversions and destructors of C++ and C#, have it on
  their own.
- A statement that names several modules: where they are children of the `@import`, or stand each in a
  child of its own (Python's `import a, b as c`, ECMAScript's `const a = require("a"), b =
  require("b")`), each is an import, with the names that its match or its part gives. Where they share
  one child, a list, put `@import` on each source: Make's `include a.mk b.mk`, Julia's `using A, B`;
  or `@import.part`, if one alone is to be an import that is the whole statement: SCSS's
  `@import "a", "b"`.
- `@import.name` with a `@name` in its match: what the module calls it, where the import gives it
  another name, `Till` of Solidity's `import {Till as Box}`.
- `@import.part`: joins an import's names to it when its source stands after them. One pattern
  captures the part with `@import` and `@import.source`, the other the part with `@import.name`;
  the names of a part that no import has are none.
- `@import.names`: the list that the names stand in, where the modules stand in one of their own:
  Lua's `local a, b = require("a"), require("b")`. One match for each module, with `@import`, and
  `@import.part` on the child of its list: its name is the one that has as many commas before it.
- A `@qualifier` that starts with the language's separator (Ruby `class ::Shop::Store`) is the path from
  the root: the definitions around it are not part of the name.
- `@reference.inherit` with a `@qualifier`: the base belongs to the type the qualifier names in this
  file: Swift's `extension Outer.Inner: Base`.
- `@receiver` on a definition's type node: the definition is an extension, called on a value of the
  one type that node names (C#'s `static void Shout(this Store s)`, Kotlin's `fun Store.shout()`).
  The name is read in the extension's own file, so a class of the same name elsewhere never takes
  it. `@receiver.unnamed` (on any node of the match) marks one no single name spells: a generic
  `this T t`, a path. A value takes those as candidates.
- `@receiver.interface` on the name of what the block around a definition implements, `Size` of
  Elixir's `defimpl Size, for: List`: the definition is no extension, and overrides that one's of its
  name. **Provisional**: it may change in a minor release.
- `@import.relative` beside `@import`: the source is a path from the file's own directory, and only
  the resolvers of kind `relative` are asked: Ruby's `require_relative "dep"`, which a `dep.rb` on
  the load path does not satisfy.
- `@import.project` beside `@import`: the statement holds in every file of the project, not only
  its own: C#'s `global using Shop;`, and Rust's `extern crate`, which at the root names a crate
  in all of it.
- Any other `@reference.<context>` with a `@qualifier`: the qualifier is the receiver no `.` spells,
  resolved like `Item.Id`: C#'s `new Item { Id = 1 }` writes `Item`'s `Id`. A qualifier that is
  no name (`new() { Id = 1 }`, an initializer) is an expression's receiver, `?`: a candidate.
- `@reference.inherit.unnamed`: something has the base, but nothing with a name: Ruby's
  `Class.new { include M }`, `base.extend(M)`, an `include` in a script. No definition gets the
  base, the file refers to `M`, and a call in `M` that depends on its includers is a candidate. A
  plain `@reference.inherit` on the same name wins, so a broad `unnamed` pattern can follow the
  precise ones. Where the call is on a constant, as in Ruby's `C.prepend(M)`, `C.extend(M)` and
  `C.send(:include, M)`, `C` may have it: its methods are candidates beside the ones of `M`.
- `@scope.other_self`: a block whose `self` is not the class around it: a class with no name
  (Ruby's `Class.new { ... }`, `Struct.new(:a) do`) or a block run on another object
  (`x.instance_eval { ... }`). A guarded base taken anywhere in it belongs to no enclosing class.
- `@scope.receiver`: a block whose bare names are looked for on an object of its own first, with
  `@scope.receiver.callee` on the name of the call it is given to, whose last parameter says the
  object's type (Kotlin's `fun box(block: Box.() -> Unit)`), or with `@scope.receiver.type` on
  that type (`object : Port { }`). For Kotlin alone.
- `@reference.inherit.guarded`: a base the class may not have. Capture it broadly: extraction gives
  it to the class around it unless a method is nearer, where no class has it. A plain
  `@reference.inherit` (Ruby: an `include` that is a statement of the class body) and an `unnamed`
  one on the same call win over it, so a precise pattern needs no list of the arms it is not in
  (`include M if x`, an `else`, a `rescue`, a loop, a block). A name the base would answer gives
  candidates: the base's and what the lookup finds without it, which goes on past the class only
  where nothing else in it answers; neither is certain.
- `@reference.inherit.singleton`: a base of the singleton class of the class around, which no
  definition is: Ruby's `extend M` and `self.extend M` in a class body. What it gives the class
  itself (`def self.f; m; end`) is answered through it. `other.extend M` is no `singleton`: it
  is an `unnamed` base, never the class's.
- `@reference.inherit.singleton.guarded`: one the body may not run (Ruby's `extend M if x`): what
  it gives the class is a candidate. A plain `singleton` capture on the same call wins, so the
  precise statement pattern comes with one broad guarded one.

### `locals` captures

One query answers two readers. Extraction asks it whether a name is a local, so that a read of a
parameter is no reference to a definition elsewhere (`#is-not? local`). An editor asks it what
each name means: go to definition, highlights, references, rename and completion of a local or a
parameter are this query's answers and nothing else's, in every language
(`tests/engine/lsp/locals/<language>.txt` marks what each name of a source must mean).

A `@local.definition` is visible from its own place to the end of the innermost `@local.scope`
around it, and definitions of one name in one scope are one variable. Where a language says
otherwise, with a capture of this list; a `@local.` name that is not here is refused when the
plugin's query loads:

**Scopes.** Flags add up; one node may have several.

- `@local.scope.from` with `@local.scope.to`: one scope from the start of the first node to the end
  of the second. Java's `try (R r = open()) { }` declares `r` for the body, not for `finally`.
- `@local.scope.function`: has what a `@local.hoisted` in it binds.
- `@local.scope.whole`: a name bound in it is seen before its place too, as a function's body sees
  the file's names.
- `@local.scope.class`: a function scope whose names its own statements see, and no scope inside
  it: a Python class body, whose `limit = 1` is no bare `limit` in a method.
- `@local.scope.closed`: sees no name around it (a Ruby `def`, a PHP `function`).
- `@local.scope.member` with `@local.definition.initializer`: the name is not visible from inside a
  member scope nested in its own scope: the `n` of Kotlin's `class C(n: Int)` is for the property
  initializers and `init` blocks, not for the functions. `@local.definition` on the same name as
  well makes it visible everywhere.

**Definitions.**

- `@local.definition.assigned`: a definition only where no scope around has the name; there it
  writes that one. Ruby's `total = 1` in a block.
- `@local.definition.outside`: the name of the scope it is written in, which the scope around that
  one has: a function in a function (`def helper():`). It is read there too:
  the first `run` of `def run(run):` is not the parameter.
- `@local.free` on a name: no definition, whatever else captures it as one. For a case told apart by
  what is missing: JavaScript's `export { a }` has no `source`, `export { a } from "x"` names an `a`
  of its own.
- `@local.pattern`: every `@local.reference` in it is a definition, but for `_` and what a
  `@local.pinned` in it holds. Elixir's `{:ok, x} = ...` with `^y`.
- `@local.after` on a declaration: its names are visible only past its end, and are new variables,
  whatever had the name. Lua's `local x = x()` calls the outer `x`. `@local.after.same`: past its
  end, but still the scope's one variable of the name. With a `@local.definition` in the same match
  it is about that one alone; with a `@local.declared`, about the names in that node.
- `@local.hoisted` on a name or pattern: what it binds is visible in the whole
  `@local.scope.function` around it, whatever block it is in: JavaScript's `var`. Names bound in a
  scope inside the pattern stay there. With no such scope around, the file has it.
- `@local.outside` on a part of a scope that is read before it is entered: a default value, the
  bases of a class. What the body of a class around it binds is seen from there.
- `@local.leak` with a `from`/`to` scope: past the end of the leak the names are the scope's around
  too. Swift's `guard let`.
- `@local.outer`, `@local.file` on a name: in this scope it is the enclosing scope's, or the file's.
  Python's `nonlocal` and `global`. Where that one does not have the name, extraction takes it for
  no local and leaves it to the resolver; an editor goes to what the scope itself binds.

**Uses.** Only an editor reads these; extraction does not run a pattern that captures nothing else.

- `@local.reference`, `@local.reference.write`: a name read or written as a value. It may mean a
  local or not; the scopes decide.
- `@local.member`: never a use of a local, whatever else captures it: the `x` of `p.x`. A
  definition captured there still is one: Kotlin's `fun g()`, a member in a class, in a function.
- `@local.label`: names a parameter of what is called: `f(total=1)`.
- `@local.unsure`: may be the local or something else of its name, and only types could tell: the
  key of Go's `sizes{total: 1}`. A rename of such a local refuses and names the place.
- `@local.interpolated`: a string whose `{name}` reads `name`; `@local.interpolated.unsure`: one
  that may be such a string.

**Type parameters.** `T` of `class Box<T>` is asked as a local is, in scopes of its own: a value of
the name beside it is another thing. Only an editor reads these too.

- `@local.type` on the name where it is declared, `@local.type.scope` on the declaration that has it:
  seen in the whole of it, before its place too. `@local.type.scope.from` with
  `@local.type.scope.to`: from the start of the first node to the end of the second, as TypeScript's
  `infer U` is.
- `@local.type.reference`: a name read as a type, a parameter or not.

**Fields that a pattern reads.** `path` of `const { path } = route` binds a variable and names
a field of what `route` is. Go to definition goes to the field where that type is known, and to
the variable where it is not; a rename and the references stay the variable's.

- `@local.field` on the name, with `@local.field.in` on the pattern right around it. Alone, it
  says that the facts have a reference there (Rust's `Point { x }`), whose proven edge answers.
- `@local.fields` on a pattern with `@local.fields.of` on the value it takes apart, or with
  `@local.fields.type` on the type written for it, which is asked first. The value is read as
  `<value>.<name>`: capture only what a member can be written behind.
- `@local.fields.key` on the key that a pattern in a pattern (`@local.fields`) is under:
  `base` of `{ base: { url } }`.

**Properties**, set on the pattern of a definition or a reference:

- `(#set! local.rename "{old}: {new}")`: what a rename writes there. `{ total }` is a key and a
  variable.
- `(#set! local.member)`: the definition is a member too (TypeScript's
  `constructor(private store: Store)`), which other files may use: no rename of a local.
- `(#set! local.member_of "IntrinsicElements")`: no variable at all, but a member of the type of
  that name, whatever the scopes around have: JSX's `<style>`. It hides nothing and is no use of
  anything here; an editor goes to the entry of the type, or nowhere.
- `(#set! local.from_outer)`: the definition reads the name of the scope around as well: Swift's
  `if let total {`.
- `(#set! local.labelled)`: a parameter that callers may name. Its rename edits the calls that are
  proven to be of its function and refuses when one is not.

### `extraction`

How a definition reads, beyond its node:

```lua
extraction = {
  qualifier = "::",                                   -- joins Outer::inner; default "."
  module_qualifier = "\\",                            -- PHP's App\Models\User::find; default: qualifier
  setter_suffix = "=",                                -- `x.level = v` calls `level=` (Ruby); default: no call
  attribute_suffix = "Attribute",                     -- `[Audit]` names `AuditAttribute` (C#); default: `Audit`
  keywords = {                                        -- tokens before the name
    { token = "pub", visibility = "public" },
    { token = "async", modifiers = { "async" } },
  },
  wrappers = { "export_statement" },                  -- parents whose head tokens count
  annotations = { "annotation" },                     -- Dart: what stands beside it, before it
  name_visibility = "capitalized_is_public",          -- Go; "underscore_is_private": Python
},
```

### `reopened`

A question by a name that has two definitions is refused, for they may be two things. Where they
are one that several files open, this says so, and the answer is about all of its places:

```lua
reopened = {
  kinds = { "class", "module" },                      -- any class or module, under its full name
  apart_by = { "method", "base" },                    -- both define `run`, or have two bases: two classes
  package_files = { "Gemfile", "*.gemspec" },         -- a package's root: nothing is one across two
  nested_packages = true,                             -- false: the outermost root counts (CMake)
},
```

- Where each part has to say that it is one, name no kind, and give the word the modifier:
  `{ token = "partial", modifiers = { "partial" } }` (C#, Kotlin's `expect` and `actual`).
- Which files share a name at all is `receivers.unseen_names` and `directory_package`: with
  `es_module` only scripts and what is declared global do.
- When in doubt leave it out. The refusal costs a second question; two classes in one answer are
  wrong, and nothing in it shows that.
- Only a file that is indexed marks a package: one of a language ulsp has, or a manifest it reads.
  `tests/engine/index/reopened_test.cpp` has a case for each language that declares any of this.

## Tier 2: scopes and imports

Scopes are the [`locals` query](#locals-captures) and nothing else.

### `imports`

What extracts an import is an `@import` capture (with `@import.source` and
`@import.name`) in `tags` or `facts`. `resolvers` turn a spec into a file, tried in order; the first root of the
first resolver with an existing candidate wins, with every candidate that exists
under it. Where a directory above the importer has the module below the same roots too, as
`backend/lib/` beside `lib/`, the import is of either and has no edge. A suffix the spec already ends
with is not appended again (`require "x.rb"`). `wildcard = true` says an import brings every top-level name
of its target into scope (Ruby `require`).

Languages whose resolution needs project semantics resolve natively in
`analysis/src/resolve` (JS/TS: tsconfig and package.json; Python: packages and
relative dots; Rust: Cargo.toml and module files; Go: go.mod and go.work; C/C++: include dirs; and
every language with `unseen_names = "package"` and no resolver of its own, as Java and Kotlin:
the package path, in its own files and those of its `family`). Their plugins declare the import
forms only; declaring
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
  resolvers = {
    { kind = "module", separator = ".", roots = { "", "lua/", "src/" }, suffixes = { ".lua", "/init.lua" } },
    { kind = "relative", separator = ".", suffixes = { ".lua", "/init.lua" } },
  },
},
```

A convention no table expresses gets a callback
([`tests/engine/plugin/fixtures/toy-lang`](../../tests/engine/plugin/fixtures/toy-lang/plugin.lua)).
Import resolution runs it through `Registry::call`, within the
[budget](#budgets): what it returns is workspace-relative, and only a file that
exists there is a target. A Lua error, an overrun, or a number or boolean makes the
import unknown. Only an installed plugin may have callbacks: the build refuses an
official plugin with one.

```lua
{ kind = "callback", fn = function(spec, importing_file)
    if spec:sub(1, 1) == "@" then return "vendor/" .. spec:sub(2) .. ".toy" end
    return nil  -- no answer: the next resolver, or unresolved
  end },
```

### `autoload` and `associations`

**Provisional**: one autoloader and one framework have them, Ruby's Zeitwerk and Rails.

```lua
autoload = {
  suffix = ".rb",
  application = "config/application.rb",   -- its directory is a program of its own
  parts = { "*.gemspec", "package.yml" },  -- a directory with one is a part of the program
  roots = { "app/*", "app/*/concerns" },   -- below either
  load_path = { "lib", "" },               -- below the workspace: where a `require` looks
},
```

Where a constant is found that no file requires: `Foo::BarBaz` in `foo/bar_baz.rb` below a root,
case and `_` aside. One definition at such a place is proof (`resolved`), whatever other modules
have of its last name. Two such places are a guess, and so is what a library may have: a
`@literal.library` names one, `aws-sdk-s3` for a module `Aws`, and in a module of that name a bare
constant may be its. A project adds roots in its own files, which a query reads:
`@literal.autoload_root` (`"lib"`, `"#{config.root}/lib"`, the arguments of a `join`),
`@literal.autoload_ignore` for a directory below one that is none.

```lua
associations = {
  models = { "ActiveRecord::Base" },       -- whose subclasses have the calls
  singular = { { many = "ies", one = "y" }, { many = "s", one = "" } }, -- the first that fits
},
```

What `@reference.association` captures (`belongs_to :bar`, `class_name: "Foo::Bar"`) is looked up as
Rails does, by the name of the model from the inside out, and gives a `type_of` edge: the class of
a member. `@reference.association.many` captures a name of several (`has_many :bars`), which
`singular` turns into that of one. A word that `@literal.acronym` has is looked up in its spelling
too: `has_one :http_log` finds `HTTPLog` where a file says `inflect.acronym "HTTP"`.

### `runs` and `actions`

**Provisional**: which frameworks run a method under another name is still being learned.

```lua
runs = {
  { method = "perform",                      -- of a new instance
    calls = { "perform_later", "perform_in" }, -- on the class: `SyncJob.perform_later(1)`
    through = { "set" },                     -- `SyncJob.set(wait: 5).perform_later(1)`
    given = { "perform_all_later" } },       -- with instances: `perform_all_later(SyncJob.new(1))`
  { method = "perform", calls = { "enqueue" }, common = true },
},
```

A framework that defines `perform_later` is no part of the workspace, so without this nobody calls
`perform`. With it each such call is one of `perform` too, at the same place, and its edge is as
good as what tells the class: proven for `SyncJob.perform_later` and for a variable that holds a
`SyncJob`, a guess for `job.perform_later` where nothing says what `job` is. `common = true` is for
a word that other things have a method for (`dispatch`, `enqueue`): then only a call that tells the
class counts, and no guess is made. A class that defines `perform_later` itself runs its own, and
its body says what that calls. A rename of `perform` stops at these calls: they do not spell it.

Use it only where the name of the method is fixed. Ruby has it for Active Job, Sidekiq (with
`push_bulk` of sidekiq-bulk) and Delayed Job, PHP for Laravel's `dispatch` (`handle`), Python for a
Celery task that is a class (`delay` runs `run`).

```lua
actions = {
  bases = { "ActionMailer::Base" },          -- whose subclasses take the call
  through = { "with" },                      -- `UserMailer.with(user: 1).welcome`
},
```

A class that is built on one of `bases` makes an instance for a call on the class:
`UserMailer.welcome(user)` is a call of the public `UserMailer#welcome`. Read in Ruby.

A name with a namespace in `bases`, or in `models` of `associations`, is the library's class wherever
it stands. One without (`ApplicationMailer`) is a name that applications give theirs: it counts where
no class here has it, and else what that class is built on decides.

### `receivers`

**Provisional**: names and meanings may change in a minor release. How `x.m()` finds the type of `x` without Tier 3 (P1.5): the spellings
around a name that lexical hints read. Absent, a language gets `.`/`?.`/`::`
member access (`::` but where the sign gives a type: `joins_a_path`, `code_words.cpp`), `new Foo(` constructions and `x: Foo` annotations only.

```lua
receivers = {
  member_access = { "arrow" },     -- also `obj->m` (C, C++, PHP); "colon": `obj:m` (Lua)
  constructions = { "type_call" }, -- `x = Foo(...)` binds x: Foo (Python, Kotlin, Swift);
                                   -- "literal" `Foo{...}`, "any_case_literal" `foo{...}`,
                                   -- "new_method" `Foo.new`
  constructors = { "__init__" },   -- what `Foo(...)` runs: `initialize`, `constructor`, ...;
                                   -- "@type": the method named as its type (Java, C#, C++)
  contracts = {                    -- what a library calls on a type that names no base for it: a
                                   -- rename asks. Of a type that has all the members, each a name
                                   -- or with the types it takes (in Go, and gives) behind it
    { of = "fmt.Stringer", members = { "String()(string)" } },
  },
  instance_separator = "#",        -- how people write an instance's method where `.` is the
                                   -- type's own: Ruby's `Publish#call` and `Publish.call`
  declarations = "type_name",      -- `Foo x` (Java, C#); "name_type": `x Foo` (Go)
  implicit_self = true,            -- a bare `m()` in a class may be `this.m()`; without it
                                   -- no bare name reaches a member (TS, Python, Go)
  directory_package = true,        -- a directory's files share one namespace (Go, JVM)
  members_only = true,             -- `x.f()` is never a free function (C, C++)
  callable_fields = true,          -- `deps.load()` may call the function that a field holds
  globals = { "JSON", "Array" },   -- the language's own: a member read of one is nobody's here
  unseen_names = "module",         -- what a bare name the file never shows can mean
  family = "javascript",           -- languages with the same word see each other's definitions
},
```

`callable_fields` is asked last: a method of the name comes first, and only a field that can hold
a function is an answer. What fills the field is one `overrides` edge further. A name of
`globals` that a file declares, imports or binds itself is not the language's there, nor is one
that a `declare global` of the workspace has.

`unseen_names` decides what one definition of a name is worth to a file that
neither declares nor imports that name. State what the language does:

| Value          | A name from another file                                                                | For example         |
| -------------- | --------------------------------------------------------------------------------------- | ------------------- |
| `"module"`     | needs an import: no edge                                                                | Python, Go, Rust    |
| `"es_module"`  | the same, except from a file with no import or export, a script: a candidate            | TypeScript          |
| `"package"`    | is seen when both files declare the same package                                        | Java, Kotlin, Scala |
| `"namespace"`  | is seen when declared outside every namespace; inside one, functions and constants only | PHP                 |
| `"linker"`     | is certain for a function or variable with external linkage, a candidate for a type     | C                   |
| `"workspace"`  | is certain for any top-level definition: everything loads into one namespace            | Ruby                |
| `"candidates"` | may be meant: a candidate, never a certain edge                                         | the default         |

Leaving it out means `"candidates"`. Before this key existed, a plugin without
it got a certain `name_unique` edge for any name defined once in the workspace,
which was wrong whenever the name came from a library or a builtin. Definitions
under an `@scope.file` capture are never seen from another file, but for a C or C++
header's, which its includers see; those under `@scope.global` always are.

### Languages that share names

A language sees its own definitions only, unless its plugin names a `family`: TypeScript, TSX and
JavaScript have one, C and C++ another. A language of a family that also has
`unseen_names = "package"` **shares packages** with the others of it that have: a type is seen in
its package without an import, and through one, whichever of the languages it is written in. Java
and Kotlin do (`family = "jvm"`). Any other language joins by the same two lines, with its package
clause captured as `@file.package` and no definition (Scala's is a `@definition.module` as well, and
Scala stays apart); no C++ names one.

What the others see is the class file a source file becomes, not its text, so nothing but a type is
seen bare. Where the two differ, `elsewhere` says how, once, in the language that is unlike them:

```lua
receivers = {
  unseen_names = "package",
  family = "jvm",
  elsewhere = {
    file_class = "Kt",             -- `fun run()` of util.kt is their `UtilKt.run()`; a
                                   -- `@file.class` capture gives the file another name
    accessors = true,              -- a property `size` is their `getSize()`, `setSize(v)`, and
                                   -- their `getName()` is the property `name` here
    instances = { "INSTANCE", "Companion" }, -- the fields that hold a type's one object
    types = {                      -- compared where a method here overrides one of theirs
      { name = "Int", names = { "int", "Integer" } },
    },
  },
},
```

A property they read by its getter is a `reads` edge to the property, one they set a `writes`; a
getter read here as a property is a `calls` edge to the method. An `elsewhere` without a `family`
is refused.

### Names every language can write

`foreign_names` says that a program of any other language may use a definition by its plain name:
through the linker, a module map, an FFI. There is no edge for it. Who asks about such a function,
constant or type is told of the places where code of another language writes the word, as uses that
no edge explains, `affected` goes on from them, and a rename refuses.

| `foreign_names` | Which definitions                                                  | Who has it     |
| --------------- | ------------------------------------------------------------------ | -------------- |
| `"linked"`      | what is outside a type and seen outside its file, all a header has | C, Objective-C |
| `"global"`      | of these, what an `@scope.global` capture covers (`extern "C"`)    | C++            |

What only declares a function for another language to define (`extern`, `[DllImport]`, `declare
function`) is such a use too.

A binding is a hint: the resolver acts on it only when the type resolves to a
class-like definition, and the edge it gives is `heuristic`. Declare only what
the language really spells: `type_call` in a language where `Foo(x)` may be a
function (Go conversions, Rust enum variants) would bind a wrong type.

## Agent facts: tests, entry points, string literals

```lua
entrypoints = { files = { "main.lua", "bin/*.lua" }, functions = { "main" } },
```

`map` reads `entrypoints` to say where a program starts and to leave those definitions out of
`unreferenced` (`engine/src/index/architecture.cpp`). `ulsp affected` lists every test for a change
that reaches one, but for a program that nothing starts without the name of its file:

```lua
entrypoints = { named = { files = { "**/examples/*.rs" }, marks = { "__main__" } } },
```

A file with a `#!` line is one in every language, unless `entrypoints.files` gives it a place.

`tests` says which files a runner is given, and what a framework loads for tests that do not name
it. `affected` lists those files and the ones with a `@test` in them, and no others:

```lua
tests = {
  files = { "*_test.rb", "*_spec.rb", "**/test/**/test_*.rb", "!test_helper.rb" },
  given = {
    { files = { "conftest.py" }, to = "below" },       -- the tests in its directory and below
    { files = { "**/spec/support/**" }, to = "suite" }, -- those of the test/, tests/ or spec/ it is in
    { files = { "jest.setup.js" }, to = "all" },       -- those of the language, wherever they are
    { files = { "**/templatetags/*.py" }, to = "all" }, -- found by its place, imported or not
    { functions = { "TestMain" }, to = "below" },
  },
},
```

**With `files`, name in `given` all that a framework loads by its place.** Any other program beside
the tests is then one that a test starts by its name, and a change that reaches it reaches no other.
Without `files`, every file under `tests/`, `spec/` and the like is listed, and what helps the tests
is a reason for every test file.

A definition under a decorator, an annotation or an attribute (`@reference.decorate`) may be run by
whoever that hands it to: a command line's `@app.command()`, a validator, a job queue. No list of
libraries says which do. `entrypoints.private_decorators` has the few that do not, the language's
own (`property`, `Override`, `derive`), and a definition under any other is not reported as
unreferenced, nor are the members of a class under one.

Tests and the strings that name something outside the code are captures in `facts`:

| Capture                                       | Says                                                                                                                                                                                                  |
| --------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `@test`, `@test.suite`, with `@name`          | this definition or call is a test. Without one, only the path says so (`test/`, `*_spec.lua`): add it where a test has a form of its own                                                              |
| `@test.named`, with `@name`                   | only the name of this definition says that it is a test: it is one in a file whose path says so too. It wins over a `@test` on the same node. `def test_connection` in a class of the program is none |
| `@test.title`, once or more, with `@test`     | the words the test is known by, instead of `@name`: `TEST_F(Till, Opens)` is `Till.Opens`, `("opens", "[till]")` is `opens`                                                                           |
| `@test.fixture`, with `@test`                 | the class whose members the body of the test has with nothing in front of them                                                                                                                        |
| `@provider`, `@provider.name`                 | this function is run by a framework, which hands its result to who names it: by the function's name, or by that string. `@provider.everywhere`: to every test that sees it, too                       |
| `@reference.provided`, with `@name`           | names such a function: a parameter, a string. What `@reference.provided.not` holds, names with commas between, something else hands to the function under that decorator                              |
| `@literal.env_var`, `@literal.sql_table`, ... | this string is the name of an environment variable, a table: searchable, and its users linked                                                                                                         |

A `@test` whose `@name` is no definition is one itself, a `function` called by its title: `search`
finds `test "closes the till" do`, and what the test calls is called by it. No code uses a title,
so a rename of one is refused. The files whose providers every file below them is handed are named
in `extraction.provider_files` (`conftest.py`). In Ruby a provider is a factory, which every test of
the project is given: `create(:till)` has the type of what `factory :till` makes. No capture says
so: the engine reads the calls that are references already (`analysis/src/extract/ruby_factories.cpp`).

## Routes

What a web framework serves is a definition of kind `route`, named by method and
path (`GET /users/:id`), with a `calls` edge to the function that serves it. It is
captured in `facts`, and nowhere else: no table of the plugin repeats it. **Provisional**: the
`@route.*` captures may change in a minor release.

```scheme
; app.get("/users/:id", auth, users.show)
(call_expression
  function: (member_expression
    object: (identifier) @route.on
    property: (property_identifier) @route.method (#any-of? @route.method "get" "post"))
  arguments: (arguments
    . (string (string_fragment) @route.path (#match? @route.path "^/"))
    [
      (identifier) @route.handler
      (member_expression property: (property_identifier) @route.handler)
      (arrow_function)
    ]) @definition.route)
```

`@definition.route` is the region whose references are the route's: the argument
list, not the whole call, so `app.get` itself stays outside and a chain of calls
does not nest. A closure in it needs no capture, its calls are already the route's.
Several matches on one region are one route: what one pattern cannot hold at once
goes in others, with `@route.part` in place of `@definition.route`.

| Capture                                                     | Says                                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| ----------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `@route.path`                                               | The path as written, quotes or not. Several: a route each. `@route.path.whole`: no prefix goes before it, nor a `/` (a ServeMux host). `@route.path.piece`: all of them are one path, joined in order (Vapor's `"users", ":id"`).                                                                                                                                                                                                                         |
| `@route.method`                                             | The word that gives the method: `get`, `HttpGet`, `GetMapping`, `"GET"`. One that is none (`route`, `HandleFunc`) is `ANY`, or what `(#set! route.method "GET")` says.                                                                                                                                                                                                                                                                                    |
| `@route.handler`                                            | A name the route is given (middleware too: it runs), or the definition it decorates.                                                                                                                                                                                                                                                                                                                                                                      |
| `@route.controller`, `@route.action`                        | A type and its method, where a word names the method: `[UserController::class, 'show']`. One string with both (`'UserController@show'`) is a convention: its edge is `heuristic`.                                                                                                                                                                                                                                                                         |
| `@route.on`                                                 | The router it is registered on.                                                                                                                                                                                                                                                                                                                                                                                                                           |
| `@route.block` with `@route.router`                         | In one pattern, a name the node makes a router (`const api = express()`). In the route's own, with `@route.on`: it is a route only after a `@route.router` of that name in the same node.                                                                                                                                                                                                                                                                 |
| `@route.prefix` with `@route.path`                          | A region whose routes the path goes before. With `@route.binds`, the routes registered on that name (`api := r.Group("/api")`); with `@route.mounts`, those on that router or in the function of that name (`.nest("/api", users())`).                                                                                                                                                                                                                    |
| `@route.prefix` with `@route.module` or `@route.controller` | What goes before the controllers named in the region, or the controller of the routes that name only an action.                                                                                                                                                                                                                                                                                                                                           |
| `@route.chain` with `@route.path`                           | A call whose path goes before the routes called on what it returns: `app.MapGroup("/api").MapGet(...)`, `r.Group("/v1").GET(...)`; several in a chain join outermost first.                                                                                                                                                                                                                                                                               |
| `(#set! route.resources "laravel")`                         | `rails`, `phoenix`, `laravel` or `laravel.api`: the seven routes of a resource, `heuristic` edges; `@route.only` and `@route.except` hold the lists (`only: []`: none).                                                                                                                                                                                                                                                                                   |
| `(#set! route.servemux)`                                    | The path is a Go ServeMux pattern: a method before it (`GET /users/{id}`) is the route's. Elsewhere `GET started/` is a path.                                                                                                                                                                                                                                                                                                                             |
| `(#set! route.tokens)`                                      | ASP.NET: `[controller]` in a prefix is the class name less `Controller`, `[action]` in a route the decorated method's name. Elsewhere they are path text.                                                                                                                                                                                                                                                                                                 |
| `(#set! route.text "get\|post ('/ (\"/")`                   | What a file must hold for the pattern to match: one of the words, then one of the tails, blanks, comments between skipped; no tail: the word is enough. `@GET` and `[get` stand right after that character, `@.get` in a decorator (`@app.get`), `!get` after no dot, `~outer` ends a longer word. Route patterns are a query of their own, run on such files only: they cost a tenth of an extraction. A pattern that says nothing is run on every file. |
| `@route.rails`                                              | A `routes.draw` block, read by Rails' own nesting rules (`analysis/src/extract/rails_routes.cpp`).                                                                                                                                                                                                                                                                                                                                                        |

A prefix is joined only when the same file states it. A router mounted by another
file, Laravel's `/api` for `routes/api.php` or Django's `include()` leaves the path as
this file writes it: it is then the end of the served path, not the whole.

A router is the variable its name means where it is written, as the language's locals
query tells: a parameter or an inner `api` of the same name is another router.

Capture what states both ends. A path with no handler (`app.get("title")`, a test
client's `client.get("/users")`) is not a route. A handler the source gives but does
not name (`$handler`, `&health{}`, what `makeHandler(policy)` returns, a module's
callbacks) makes a route with no edge: never the edge to an argument it was made from.

What the official plugins leave out, because the source at hand does not state both
ends or the shape is not read yet:

- Routes made by where a file is (Next.js), by a name alone (ASP.NET's
  `{controller}/{action}`), or by a class of handlers (Flask's `MethodView`, a
  Django REST router, Fastify's `route({ ... })`).
- Spring and JAX-RS annotations on an interface: there they describe a client as often.
- What is nested in a Phoenix `resources` block (shown without the outer
  resource's path); Rails `mount`, `concern`, `devise_for`,
  `draw(:name)` files, and controllers whose file says an acronym (`MCPController`).
- A Flask blueprint's prefix given to `register_blueprint`.
- Which class a receiver names: `Route::get` is Laravel's even in a file that imports
  another `Route`; a query cannot say "unless the file imports something else".
- A comment before a route's first argument (`app.get(/* x */ "/a", h)`): a pattern's
  `.` anchors the path to the first named node, and a comment is one. Between the
  router and its method, or after the path, a comment hides nothing.

## Completion

```lua
completion = {
  keywords = { "and", "break", "do" },
  snippets = { { label = "if", body = "if ${1:cond} then\n\t$0\nend", detail = "if block" } },
},
```

Snippet bodies use LSP snippet syntax.

## Callbacks

A callback is a Lua function in a place [schema.md](schema.md) allows one (as of
2026-12: `imports.resolvers[].fn`, which import resolution runs; see
[`imports`](#imports)). Rules:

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
| CPU time per callback or load    | 2 s of the worker thread            | as above; after 8 such callbacks the plugin is not called again                       |
| Memory per Lua state             | 64 MiB (all plugins on that thread) | as above; a refused allocation is retried after a collection first                    |
| What a plugin returns            | 16 MiB, from `plugin.lua` or a call | the plugin is refused; the call is an error                                           |

Instructions decide in practice: they cost milliseconds. CPU time is for what the
count cannot see, such as joining megabytes of text in a loop. What is returned
counts unfolded: a table or a string used twice counts twice.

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
  cost, `(len+1)^(quantifiers+1)` times the pattern's length, exceeds 10^9 — use a
  plain `find` or a shorter subject;
- `string.rep` of an empty string returns `""`;
- `table.concat/insert/move/remove/sort/unpack` refuse a range over 2^20 elements,
  and a table with a `__len` metamethod where they would ask for its length.

Each plugin has its own environment with its own copies of the library tables.

## Coverage is allowed to be partial

Start with the everyday subset and expand. An unsupported construct degrades to
**unknown**, never to a guess: an agent acts on a confident wrong answer.

## Distribution

- **Official plugins** live in `plugins/<dir>/` and are compiled into the binary
  (`cmake/EmbedPlugins.cmake`): no install step, no plugin file read at runtime.
  The build also loads each one once and writes down what must be known of a
  language before it is used — how its files are named, its query files, its
  tier, its part of the extractor version (`analysis/official_languages.hpp`).
  So a plugin that does not load fails the build, with the plugin and the key in
  the message, and a running process loads a plugin only when it first extracts
  a file of its language. Nothing to regenerate by hand after an edit.
- **Community plugins** live in their own git repositories.
  `ulsp plugin install <git-url>[@<ref>]` fetches one, validates it and pins it;
  commands, lockfile and offline use: [distribution.md](distribution.md).
  The daemon serves each workspace the official plugins plus what its
  `ulsp.lock` pins (`session::WorkspaceLanguages`,
  [distribution.md](distribution.md#how-ulsp-serve-uses-them)).
- **`ulsp.lock`** pins a project's community plugins, checked in beside
  `ulsp.toml` and written by `ulsp plugin install`:

  ```toml
  version = 2

  [plugin.toy-lang]
  git = "https://example.com/o/toy-lang"
  ref = "v1.2.0"
  commit = "0123456789abcdef0123456789abcdef01234567"
  content = "sha256:<64 hex>"
  ```

  `commit` is a full commit id; `content` is a hash of the files the forge
  exports for it. Fetching an existing pin again (a fresh clone, a cleared
  store) must reproduce that hash; an explicit `ulsp plugin update` or
  `install <url>@<ref>` that resolves a new commit writes a new pin with its own
  hash. A `version = 1` file (`git` and `commit` only) is migrated by
  `ulsp plugin install`: [distribution.md](distribution.md#ulsplock).

## Which grammar

`grammar = { official = "<id>" }` names a grammar compiled into the engine
([languages.md](languages.md)), and is the only form there is: an installed plugin brings no
native code ([ADR 0018](../architecture/decisions/0018-plugins-from-forge-archives-pinned-by-content.md)).
Pick the one whose syntax covers your language. For a language no shipped grammar parses, open a
[language request](../../.github/ISSUE_TEMPLATE/language-plugin.yml): a grammar is one row of
`third_party/manifest.json`.

## Tier 3

**Provisional**: rows, roles and keys may change in a minor release. `types` gives a language typed hover, inlay hints and Tier 3 receiver typing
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
- `plugins/lua`, `plugins/typescript` (and `tsx`), `plugins/python`,
  `plugins/go`, `plugins/java`, `plugins/rust`, `plugins/ruby`, `plugins/csharp`,
  `plugins/kotlin`, `plugins/php`, `plugins/swift` and `plugins/c` are the worked examples. The
  golden dumps under `tests/analysis/types/fixtures/` show what each produces,
  and `tests/analysis/types/<language>_test.cpp` what each leaves unknown.

Shapes the statically typed languages needed, each spelled with the keys above:

| Shape                                           | Row                                                                                                                                                                                                                           |
| ----------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `Store a = x, b;` (Java)                        | A `binding` row on the declaration with `annotation` and `names` = the declarator's node type, plus a `binding` row on the declarator (`name`, `value`). An `opaque` type (`var`) is no annotation: the value types the name. |
| The same in a class body                        | Each declarator is a member, and a name the class's methods read without `this`, wherever in the body it is declared.                                                                                                         |
| `a, b int`, `var x, y Store` (Go)               | Nothing to add: a `parameter` or `binding` whose `name` field holds several names gives each the type.                                                                                                                        |
| `a.b(x)` as one node (Java `method_invocation`) | A `call` row with `object` and `property` instead of `callee`. Without a receiver it is a bare call.                                                                                                                          |
| `func (s *Store) Get()` (Go)                    | A `function` row with `object` = the receiver's field: a member of the receiver's type when this file declares that type; the receiver name is the instance.                                                                  |
| `struct { ... }` under a `type` (Go)            | A `class` row with `field` = the member list's node type. Such a row is never an alias: `type Celsius float64` is a type of its own.                                                                                          |
| `&self` (Rust)                                  | A `parameter` row with `method = true`: the instance, bound by no argument. In such a language a class function without one is static (`Store::new`).                                                                         |
| `static` inside a `modifiers` node (Java)       | `modifier = "static"` as usual: the token is also looked for one level down, in a child no row describes.                                                                                                                     |
| `(Store) s`, `&mut T`: parts not in child order | A `cast` row with `annotation` and `value` fields; a `wrapper` annotation row with `annotation` = the field holding the type.                                                                                                 |
| `Store{name: n}`, `Store { name }` (Go, Rust)   | The `construct` row's `arguments` names the literal body; give that body a `record` row and its keys are never read as variables.                                                                                             |
| `for (Store each : all)` (Java)                 | A `declares` row with `annotation`: the name has the declared type instead of none, in a scope that ends with the node.                                                                                                       |
| `case RED:` over an enum (Java)                 | A `switch` row: `value` = the selector field, `names` = the label node. A bare name in a label is a member of the selector's type where the type engine proves it; elsewhere the resolver keeps its own reading.              |
| `&x` but not `<-ch` (Go `unary_expression`)     | A `transparent` row with `field` and `operators`: only those operators give the operand's type.                                                                                                                               |

**Library types that hand on what they hold** are rows of `types.wrappers`: `Option`, `Vec`,
`Promise`, `Task`, `Optional`. A row says which type argument it is about (`argument`, the first
unless said), and by what a value of the type gives it (`gives`), stays what it is (`keeps`),
becomes another type of the table (`makes`), or passes it to a function (`passes`), which is the
first argument unless the entry says another (`map_or:2`):

```lua
{
  types = { "Option" },
  gives = { "unwrap()", "?", "for", "Some" },   -- a method, syntax, a loop, a pattern
  keeps = { "as_ref()" },
  makes = { { type = "Result", by = { "ok_or()" } } },
  passes = { "map", "map_or:2" },               -- `|row| ..` gets a `Row`, `map_or(0, |row| ..)` too
},
{ types = { "Arc" }, through = true, wraps = { "new" } },  -- `arc.grade()`, `Arc::new(row)`
```

- **List what is always so.** A member a row does not list gives nothing, which is only a guess
  less. TypeScript's `find()` is left out for that: a type guard given to it gives another type.
- **A type of the workspace is never one of these**, whatever its name: the resolver looks it up
  where the value is written, and follows an alias to the library's (`type Result<T> =
  std::result::Result<T, Error>;`). A method that the workspace adds to the library type answers
  for itself.
- **An entry of `passes` is one argument.** `load().then(show, fail)` hands the row to `show`
  alone. A method that calls two functions with it has two entries: `groupBy`, `groupBy:2`.
- **`argument` is the value, not what gives it.** Rust's `Enumerate<I>` is about an iterator. A
  stage that no code spells the type of is a row of its own behind a `#`: `enumerate()` makes
  `#pairs`, a loop over those `#pair`, and that gives `.1`.
- **Every entry stands in code that uses it**, `tests/analysis/types/wrappers/<language>`, behind
  `row: <first type>`; `WrapperTables` fails for a row, a type or an entry that none does, and for
  a use that is not certain. Compile that code where you can: it is what says the row is true.
- `promise_type` and `array_type` need no row: `await` gives the first's argument, `[]` and a loop
  the second's.
- A pattern names what it takes apart by a `pattern` row (`callee` = `Some`; without one, a tuple).
  A `switch` row and a `declares` row with `object` or `value` say of what; the closure's
  parameter needs nothing more than its `function` row.

`self_type` names a class's own type in its body: `Self`. Where a class may be extended (Swift),
`operators` on the `class` row lists the tokens of those that cannot (`struct`, `enum`): `Self` is
that type there, and unknown elsewhere. In a `mixin`, Rust's `trait`, it is no type of its own:
what a method gives of it is of the type it is called on, so `circle.scaled()` is a `Circle`.

Where a grammar names no field (C# in places, Kotlin nearly everywhere), any key
that takes a field also takes a path of steps joined by `/`. A step is a field,
a child's node type, a token meaning the child after it, or `*` for the first
named child: `names = "variable_declaration/variable_declarator"`,
`value = "="`, `callee = "*"`. Other shapes C# and Kotlin needed:

| Shape                                     | Key                                                                                                                                                                                                                                                                                                                                                                                                                |
| ----------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `Repo.Create()` of another file's type    | `static_receivers`: the resolver must find the type and a static member of it, else the receiver is unknown.                                                                                                                                                                                                                                                                                                       |
| `_store` for `this._store`                | `bare_members`: a class's fields and properties are names its methods see, wherever in the body they are declared. A local, a parameter or a lambda's parameter hides them.                                                                                                                                                                                                                                        |
| `record Price(Store From)`                | `parameters` on the `class` row: the header's parameters are members. `names` limits them to those holding that child.                                                                                                                                                                                                                                                                                             |
| `async Task<Store> F()`                   | `promise_type = "Task"`: `await` gives the `Store`.                                                                                                                                                                                                                                                                                                                                                                |
| A block's last line is its value (Kotlin) | `sequence` and `branch` rows with `block = true`: the names declared in it end with it.                                                                                                                                                                                                                                                                                                                            |
| `repo.apply { put() }` (Kotlin)           | `arguments = "call_suffix/value_arguments"`: what else the suffix holds is a trailing lambda. `returns_receiver` gives the receiver back, unless its type has a member of that name: then that member's result. In a lambda given to a `rebinds_self` call no bare name is read as a member of the class around it. In one given to a `library_self` call (`launch { ... }`) it is: only `this` is another object. |
| `class Repo(IStore store)` (C#)           | `arguments` on the `class` row: the header's parameters are no members. A method reads one after what the class and its bases have; a field's initializer reads the parameter.                                                                                                                                                                                                                                     |
| `/** @param {Repo} r */` (JavaScript)     | `doc_types = true`: `@type {T}`, `@param {T} name` and `@returns {T}` right above a declaration are its annotations. A name is read, `?T`, `T\|null` and `Promise<T>` too; any other type makes the value unknown.                                                                                                                                                                                                 |
| `Store?`, `x ?? y`, `x!!`, `x?.y`         | The annotation form `optional`. `present` on an `operator`, `branch` or `transparent` row: the part that is the value only when it is not null. `optional` on a `member`, `call` or `cast` row: null too when the object is, or when the value is no such type. A hover shows the null; a member read looks through it.                                                                                            |
| `fun Store.twice()` (Kotlin)              | `object` on the `function` row: `this` is a `Store`. The function is no member of the class it is written in, and is seen in that class only; a top-level one is seen everywhere, after the type's own members.                                                                                                                                                                                                    |

Shapes a language that declares no types needs (Ruby):

| Shape                                            | Key                                                                                                                                                                                                                                                                                            |
| ------------------------------------------------ | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| A name is what it is assigned                    | `agreeing_writes`: a local, a field or a method's result has a type only when every value written to it has that type or is `nullish`, which the type then includes. One write nobody can read (a parameter, a pattern, `+=`) makes it unknown. The lexical hint (`x = Foo.new`) obeys it too. |
| The last line is the result                      | A `sequence` row on each body, `names` = a child that gives no value (`ensure`); `alternatives` = children that may give the value instead (`rescue`).                                                                                                                                         |
| `if`, `case`, `a ? b : c`, <code>a \|\| b</code> | A `branch` row with `alternatives` = the fields or child nodes holding a value; an `operator` row with `alternatives` = its operand fields. A branch ending in a call from `never` (`raise`) gives none.                                                                                       |
| `a && b`                                         | An `operator` row with both sides in `alternatives` and `absent` = the left one: it is the value when it is null or false. `b` alone is the type only where `a` can be neither.                                                                                                                |
| A bare name may be a method                      | `self_calls`: a name no local has is a call on `self`. `isolated` on a `function` or `class` row hides the locals around it. In a class body, a block runs on an unknown `self`; `rebinds_self` lists members that do the same.                                                                |
| `module M` mixed into anything                   | `mixin` on the `class` row: `self` is unknown in its methods.                                                                                                                                                                                                                                  |
| `Shop::Store`, reopened classes                  | `nested_types` = the separator, so types are named by path; `open_classes`, so a member this file does not declare is looked up in the others.                                                                                                                                                 |
| `attr_reader :store`                             | `attributes`: the call, the field's `prefix`, and whether it `reads` or `writes`. A field anyone may write has no type.                                                                                                                                                                        |
| `Store.new`, `Struct.new(:a)`                    | `constructor` and `class_factories`. A class that defines `self.new`, or inherits one from a class of the file, gives what that returns. A constant the file assigns again is every value it is given, the class of that name one of them.                                                     |

PHP declares what members and parameters are and nothing about locals, so it
takes `agreeing_writes` beside annotations, and a parameter's type is one more
write to it:

| Shape                             | Key                                                                                                                                                                   |
| --------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `$this`, `self`, `static`         | `self_name = "$this"`: that variable is the instance; in a class `self` is the class and `static` the one called, unknown in a trait (`mixin`) or an anonymous class. |
| `$repo->store`, `$repo->store()`  | `properties_apart`: a property and a method may share a name.                                                                                                         |
| `__construct(private Repo $repo)` | `property` on the `parameter` row: a member too, of that name.                                                                                                        |
| `$a ?: $b`                        | `value` on the `branch` row: the value when the first of `alternatives` is absent.                                                                                    |

Swift's grammar puts the parts of a declaration side by side, with fields that
repeat:

| Shape                                       | Key                                                                                                                                                                                                         |
| ------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `func f(a: A, b: B)`: no parameter list     | `parameters` = the node type a `parameter` row describes: the function's own children of that type are its parameters.                                                                                      |
| `let a = x, b: T = y`                       | `name` a path through a field the node holds more than once (`name/bound_identifier`): each starts a name of its own, with the annotation and the value that follow it.                                     |
| `if let a = x, let b = y`                   | A `declares` row declares every child of its `name` field, not the first alone. With `present` = the field of the values, each name has the one after its `=`, not null; `if let a` alone, the outer `a`'s. |
| `f(_ a: A)`, `{ (s: Store) in ... }`        | The `name` field holds the type too: what the annotation selects is no name.                                                                                                                                |
| `try x`, `find(id: x)`                      | `value` on a `transparent` row: the operand, and the only part read. A label is no name.                                                                                                                    |
| `static` in `modifiers > property_modifier` | `modifier` as usual: a child that holds only the token counts as the token.                                                                                                                                 |

C declares a name inside nested declarators, each changing the type the
declaration gives it, read from the outside in as C means them (`int *a[3]` is
an array of pointers to int):

| Shape                           | Key                                                                                                                                                                                                                         |
| ------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `*p`, `(p)`, `p[3]`, `p(int)`   | A `declarator` row: `name` = what it wraps. `form = "array"` makes an array of the type, `parameters` a function giving it (its parameters unknown), anything else keeps it. `value` on `init_declarator`: the value.       |
| `Store *a = x, b[3];`           | A `binding` row with `name` = the field holding the declarators and no `value`: each name gets its own type and value. A prototype's name is a function; its definition column, what it returns.                            |
| Any `name` through a declarator | Selects the name inside it: a function's, a parameter's, a field's or a typedef's.                                                                                                                                          |
| `int (*f(void))(int)`           | A `function` row with `parameters` = the declarator: the innermost function declarator holds the parameters, and the result is what the declarators outside it make of the type.                                            |
| `typedef struct S { ... } T;`   | A `class` row with `body` = the type: `T` is an alias of `S`, and `S` is declared too. A typedef of a function or an array is not read.                                                                                     |
| `struct S` as a type, `stat()`  | A struct's tag is a type and never a value: a function of the same name is that function.                                                                                                                                   |
| `#ifdef A ... #else ... #endif` | `declares` rows on the conditionals, `names` = `declaration`: which branch holds is the build's, so what any declares is unknown. `alternatives` = the `#else` field: a conditional without one (an include guard) is read. |

A method that returns the instance it runs on is stored as `self`: the caller gets
the type it called the method on, a subclass included. In Ruby that is a method
ending in `self`, or in `new` in a class method; in PHP one that declares `static`
or returns `$this`. PHP's `self` is not that: it is the class it is written in, so
with `Base::build(): self`, `Child::build()` is a `Base`, and `new self` makes one.

What a typed language must leave unknown, because saying more would be a guess:
a literal whose type follows its use (Rust `1`, a Go untyped constant, any Swift literal), a
member a class of the file does not declare (a base, a trait or an `impl` in
another file may), anything read through a library type that has no row in
`types.wrappers`. Two deliberate approximations, both
pinned by tests: a pointer or reference reads as what it points to (`*Store`
and `&Store` have `Store`'s methods), and a Go multi-value result reads as its
first value (`s, err := New()` types `s`; the hover of `New` shows that one
result). Ruby adds two: a subclass that overrides a method or assigns an
inherited field is not looked for, so a type is what the class itself gives, and
a block is taken to run on the `self` around it unless `rebinds_self` or a class
body says otherwise. A name of `never` is the usual one unless this file defines a method
of that name. In C#, a header parameter is taken to be meant when no base the
project holds has a member of that name. PHP shares the first, and adds one: a call that may rebind a
variable it is given (`preg_match($p, $s, $m)`, `extract()`, `$$name = 1`) is not
taken as a write. Hovers are spelled in the `style` the table names.

## Testing a plugin

- `ulsp plugin check <dir>` for the load itself (`plugin::check_plugin_dir`), for what the
  plugin uses that is provisional, and for the queries: each compiles against its grammar, and
  an `@definition.<kind>` of no known kind is refused with the list (`parse::check_queries`;
  `ulsp plugin install` runs it too).
- `plugins_kinds_test`: what each construct of each deep language is, and its qualified
  name, stated beside it in `tests/plugins/kinds/`.
- `plugins_official_test`: every query of every official plugin compiles
  against its grammar; `typescript` and `tsx` (and the ECMAScript part of `javascript`) carry the same queries.
- `plugins_language_table_test`: the table the build makes of the plugins says
  what each plugin says, and every language's extractor version hashes the same
  bytes as ever.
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

## What the engine reads

As of 2026-12. Every key is validated at load; this is which ones change an answer.

| Key                                             | Read by                                                                                 |
| ----------------------------------------------- | --------------------------------------------------------------------------------------- |
| `languages`                                     | file detection (`analysis/src/parse/language_registry.cpp`)                             |
| `queries.tags`, `facts`, `locals`, `injections` | extraction (`analysis/src/extract/rules_from_plugin.cpp`)                               |
| `queries.highlights`                            | semantic tokens (`engine/src/lsp/highlight.cpp`)                                        |
| `extraction`, `receivers`                       | extraction and resolution (`rules_from_plugin.cpp`, `analysis/src/resolve/records.cpp`) |
| `imports.resolvers`, `imports.wildcard`         | import resolution (`analysis/src/resolve/imports.cpp`)                                  |
| `entrypoints`                                   | `engine/src/index/architecture.cpp`, `program_starts.cpp`, `named_programs.cpp`         |
| `tests`                                         | `engine/src/index/test_files.cpp`, `given_tests.cpp`                                    |
| `reopened`                                      | questions by a name (`engine/src/index/reopened.cpp`)                                   |
| `completion`                                    | LSP completion (`engine/src/lsp/assist.cpp`)                                            |
| `types`                                         | Tier 3 (`analysis/src/types/rules.cpp`)                                                 |
| `queries.folds`, `outline`                      | nothing yet: checked against the grammar by `plugins_official_test`                     |

## A community plugin, end to end

[`examples/starlark/`](examples/starlark/plugin.lua) is a complete plugin written
the way a third party would: outside `plugins/`, for a language the official set
does not have (Starlark: Bazel `BUILD` files and `.bzl` extensions).

| File                                                                 | Shows                                                                                                                                                      |
| -------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------- |
| [`plugin.lua`](examples/starlark/plugin.lua)                         | a new language id on a grammar the engine ships (`python`), `.bazel` + exact file names, `aliases`, `name_visibility`, `unseen_names`, completion snippets |
| [`queries/tags.scm`](examples/starlark/queries/tags.scm)             | `def` functions, `x = rule(...)` as a function, module constants, targets named by their `name = "..."` argument                                           |
| [`queries/facts.scm`](examples/starlark/queries/facts.scm)           | `load()` as `@import` with `@import.source` and every bound `@import.name`; `*_test` targets as `@test`                                                    |
| [`queries/highlights.scm`](examples/starlark/queries/highlights.scm) | an authored highlights file: generic patterns first, the last pattern on a node wins                                                                       |

Its test,
[`tests/plugins/community_plugins_test.cpp`](../../tests/plugins/community_plugins_test.cpp)
(`plugins_community_test`), is the template for your own:

1. `plugin::check_plugin_dir(dir, options)` — the daemon's load, callbacks pinned.
2. `plugin::Registry` over `load_official_plugins` plus yours — proves no
   extension, file name or language id collides with an official plugin.
3. `parse::Language` built from `analysis::find_grammar` and
   `extract::rules_from_plugin`, then `extract::extract_file_facts` on a sample —
   proves your queries compile against the grammar and extract what you meant.

Two limits a community plugin meets, as of 2026-12:

- **Grammar.** It uses one the engine ships whose syntax covers the language
  (Starlark rides Python's): [Which grammar](#which-grammar).
- **Imports.** A Bazel label (`//pkg:defs.bzl`) maps to a file by package layout,
  which no `relative`/`rooted`/`module` resolver states; a `callback` resolver
  could ([`imports`](#imports)). The example declares no resolvers: its imports
  are recorded, bound names and all, and left unresolved — unknown, never
  guessed.
