# Kinds of a definition

Every definition has one kind, from one closed list
([ADR 0025](../architecture/decisions/0025-one-closed-vocabulary-of-kinds.md)). A plugin
captures it (`@definition.<kind>`), and `search kind:`, every answer, the export and the
symbol's handle use the same word. A kind is an idea, not a keyword: a Rust trait and a
Java interface are both an `interface`, and the signature line still shows the language's
own word.

The list lives in `engine/include/engine/plugin/definition_kinds.hpp`. Each deep language's
constructs are stated, one line each, in `tests/plugins/kinds/`; `plugins_kinds_test` holds
them and this table's rows to it.

| Kind          | What it is                                                                              | Constructs                                                                                                                                                                                                                                                                                                                                                                                                                                |
| ------------- | --------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `module`      | Named only to hold other definitions                                                    | C++, C#, PHP, TypeScript `namespace` · Rust `mod` · Ruby `module` · Elixir `defmodule` · Solidity `library` · Scala, Perl, protobuf `package` · Terraform `module`                                                                                                                                                                                                                                                                        |
| `class`       | A type with a body of its own that is none of the next three                            | `class` · C# and Java `record` · Kotlin and Scala `object`, Kotlin `annotation class` · Swift `actor` · PHP `trait`, Dart `mixin` (their members are copied into others) · Ruby `Struct.new`, `Class.new` · TypeScript, JavaScript `const X = class {}`                                                                                                                                                                                   |
| `struct`      | A record of fields                                                                      | C, C++, Rust `struct` and `union` · C#, Swift, Solidity, Julia, Zig `struct`, C# `record struct` · Go `type T struct` · `typedef struct { … } T;` · protobuf `message` · GraphQL `type` and `input` · SQL table and view · Erlang, OCaml and Haskell record                                                                                                                                                                               |
| `interface`   | What a type promises                                                                    | Java, C#, TypeScript, Kotlin, PHP, GraphQL `interface` · Go `type T interface` · Rust, Scala `trait` · Swift, Elixir, Objective-C `protocol` · Python class over `Protocol` · C++ `concept` · Java `@interface` · Haskell type class · protobuf `service`                                                                                                                                                                                 |
| `enum`        | A type that lists its values                                                            | `enum` everywhere, `enum class` in C++ and Kotlin · `typedef enum { … } T;`, `typedef NS_ENUM(type, T) { … };` · Python class over `Enum`, `IntEnum`, `StrEnum`, `Flag`, `IntFlag`, Django's `TextChoices` and `IntegerChoices` · OCaml variant, Elm custom type, Haskell `data` of several constructors                                                                                                                                  |
| `type`        | Any other name for a type                                                               | `typedef` and C++ `using T =` · `type T =` (TypeScript, Rust, Python, Lua's Luau) · `typealias` · Python `T: TypeAlias` · Go `type T =` and a type over another (`type Status int`) · C# `delegate` · associated type (Rust, Swift) · Elixir `@type` · GraphQL scalar and union                                                                                                                                                           |
| `function`    | A callable of a file, a module or another function                                      | Every free function · Elixir `def`, `defp`, `@callback`, a protocol's too: Elixir has no methods · Kotlin extension (`Shape.twice`) · Lua `function M.f()` · a test known by its title: `test "closes it" do`, `it("closes", …)`, `TEST_F(Till, Closes)` as `Till.Closes`                                                                                                                                                                 |
| `method`      | A callable reached through a type or an object, at its declaration and its definition   | Every method, static or not · constructors, under their language's name: `Base.Base` (Java, C#), `Base::Base` (C++), `Base.constructor` (Kotlin, TypeScript, JavaScript), `Base.init` (Swift), `__init__`, `initialize`, `__construct` · Rust `fn` in an `impl` or a `trait` · C# and Swift indexers · Ruby `attr_reader`, a member of `Struct.new` and `Data.define`, Rails' `scope`, RSpec's `let` and `subject` · a function an object holds: JavaScript `{ f() {} }`, `{ f: () => {} }`, Lua `{ f = function() end }`, `M:f()` |
| `enum_member` | One value of an `enum`                                                                  | Enumerator, case, variant (its named fields are its `field`s)                                                                                                                                                                                                                                                                                                                                                                             |
| `constant`    | A value never assigned again, and not one per instance                                  | `const` of Go, Rust, PHP, C#, C, C++, and of a module or namespace in TypeScript and JavaScript · Rust `static` · `static final` and an interface's fields (Java) · `static readonly` (C#, TypeScript) · Kotlin `const val`, `val` of a file or an object · Swift `let` of a file, `static let` · Ruby constant · Elixir `@name value` · Lua `<const>` · Python name spelled `LIMIT`                                                      |
| `variable`    | Any other value of a file or a module                                                   | Globals · `let` and `var` of a module (TypeScript, JavaScript) · Rust `static mut` · a computed top-level property (Kotlin, Swift) · Python name not spelled `LIMIT` · CSS and shell-like variables                                                                                                                                                                                                                                       |
| `field`       | Any other value of a type or of its instances                                           | Field, property, attribute, event, column · Python class attribute, `self.name = value` · Ruby `@name`, `@@name` · Lua `M.name = value` · a key of Elixir's `defstruct` and `defexception`                                                                                                                                                                                                                                                |
| `macro`       | Expanded before the program runs                                                        | C, C++ `#define` · Rust `macro_rules!` · Elixir `defmacro`, `defguard` · Clojure, Julia, Erlang, CMake macros                                                                                                                                                                                                                                                                                                                             |
| `section`     | A titled part of a file, which no name in code means                                    | Markdown heading · TOML table · an element's `id` (HTML, Vue, Svelte, Astro) · Dockerfile stage · Ruby shared examples, a factory, a Rake task                                                                                                                                                                                                                                                                                                                                                                                     |
| `route`       | What a web framework serves, named `METHOD /path` ([authoring.md](authoring.md#routes)) | Express, Fastify, Flask, FastAPI, Rails, Laravel, Spring, ASP.NET, Phoenix, …                                                                                                                                                                                                                                                                                                                                                             |

A file has the kind `file` in answers and exports; no definition does.

## Which one, when a construct could be two

- **`class` or `struct`**: the language's keyword decides, and `struct` where it has none
  but the thing is only named fields. A Go struct type with methods stays a `struct`.
- **`constant` or `field`**: `constant` when it is the type's own value and the declaration
  says it is never assigned again. A read-only field of an instance is a `field`.
- **`constant` or `variable`**: the declaration decides. Only Python has none, so there it is
  the spelling PEP 8 gives a constant.
- **Go's `const ( Open Status = iota )`**: `constant`s. The language has no enum, and which
  of its constants belong together is a convention.
- **Python `enum` and `interface`**: the class names one of the standard bases above itself.
  A class over a class of your own that is an enum stays a `class`: one file cannot show it.
- **Two patterns of a plugin on one name**: the facts query wins over `tags`; within one
  query the kind that says more wins (`enum` over `class`, `constant` over `field`,
  `method` over `function`), whichever stands first.

## Qualified names

The names of the definitions around it, joined as the language joins them: `Outer.inner`,
`Shop::Store::find`, PHP `App\Models\User::find` (`extraction.qualifier` and
`extraction.module_qualifier`). A package clause that is no definition (Java, Kotlin, Go) is
not part of it: the path says it.

- Every tool reads `.`, `::`, `\` and `#` as the same separator, and Lua's `Shape:area`:
  `Shop.Store.find`, `Shop::Store#find` and `Shop::Store::find` name one method.
- A C or C++ macro is in no scope: `LIMIT`, wherever its `#define` stands.
- A C++ friend function with a body is named by the class it is written in, `shop::Shape::weight`.
  To C++ it is the namespace's, but found by no lookup of that name, only by its argument.
- An alias holds nothing. `typedef struct shape { int id; } shape_t;` is `shape`, `shape.id`
  and the alias `shape_t`; `typedef struct config { … } config;` is `config` once, and a
  `typedef` of a struct with no tag names it.
- A function or class expression named as what it is assigned to is that definition:
  `exports.save = function save() {}` is `save`, not `save` and `save.save`.
- Two segments are the same only where the language says so twice: a constructor
  (`Order.Order`), or a function declared in one of its own name.
