<!-- Generated from engine/src/plugin/schema.cpp. Do not edit: ULSP_REGENERATE=1 ctest --preset dev -R engine_plugin_schema_doc rewrites it. -->

# Plugin manifest schema

`plugin.lua` returns one table. Every key below is checked when the plugin loads: an unknown key, a wrong type or a missing required key refuses the plugin with an error naming the key and the fix. `[]` means "each item of the list". "Required" is relative to the enclosing table. How to use each tier: [authoring.md](authoring.md).

## Top level

| Key               | Type          | Required | Meaning                                                                                                                                |
| ----------------- | ------------- | -------- | -------------------------------------------------------------------------------------------------------------------------------------- |
| `name`            | string        | yes      | Plugin name: lowercase letters, digits, `-` and `_`. Unique among loaded plugins.                                                      |
| `version`         | string        | yes      | The plugin's own version, `MAJOR.MINOR.PATCH`.                                                                                         |
| `engine`          | string        | yes      | Minimum engine version, `>=MAJOR.MINOR`. A plugin needing a newer engine refuses to load.                                              |
| `description`     | string        | no       | One line for `ulsp status` and `ulsp plugin check`.                                                                                    |
| `languages`       | list of table | yes      | The languages this plugin serves; at least one.                                                                                        |
| `grammar`         | table         | yes      | The tree-sitter grammar: exactly one of `official` or `path`.                                                                          |
| `queries`         | table         | no       | Tree-sitter queries by kind (Zed/Helix capture names). Each value is a `.scm` path relative to the plugin dir, or inline query text.   |
| `extraction`      | table         | no       | How definitions read: name qualification, head keywords, visibility by spelling.                                                       |
| `scopes`          | table         | no       | Tier 2: lexical scopes and bindings by node type.                                                                                      |
| `imports`         | table         | no       | Tier 2: import forms and how a spec resolves to a file.                                                                                |
| `receivers`       | table         | no       | Tier 2 (P1.5): the spellings that type `x` in `x.m()` without Tier 3. Absent: `.` access, `new Foo(`, `x: Foo`.                        |
| `test_markers`    | table         | no       | What makes a file or function a test.                                                                                                  |
| `entrypoints`     | table         | no       | Where execution starts: roots for dead-code and reachability answers.                                                                  |
| `frameworks`      | list of table | no       | Framework conventions that synthesize edges, e.g. route string to handler.                                                             |
| `completion`      | table         | no       | Static completion sources.                                                                                                             |
| `string_literals` | list of table | no       | String arguments worth linking across files and languages (`mentions` edges).                                                          |
| `types`           | table         | no       | Tier 3: type rules, one row per node type (docs/plugins/authoring.md, Tier 3). A construct no row describes is unknown, never guessed. |

## `languages`

The languages this plugin serves; at least one.

| Key                      | Type           | Required | Meaning                                                                                   |
| ------------------------ | -------------- | -------- | ----------------------------------------------------------------------------------------- |
| `languages[]`            | table          | no       | One language.                                                                             |
| `languages[].id`         | string         | yes      | Language id, e.g. `lua` (the LSP `languageId`). Unique among loaded plugins.              |
| `languages[].extensions` | list of string | no       | File extensions with the dot, e.g. `.lua`. The longest match wins (`.d.ts` before `.ts`). |
| `languages[].filenames`  | list of string | no       | Exact file names, e.g. `Makefile`.                                                        |
| `languages[].shebangs`   | list of string | no       | Interpreter names for a `#!` first line; `lua` matches `#!/usr/bin/env lua5.4`.           |
| `languages[].aliases`    | list of string | no       | Other names for the language: editor modelines (`ft=py`), Markdown fence info strings.    |

## `grammar`

The tree-sitter grammar: exactly one of `official` or `path`.

| Key                | Type    | Required | Meaning                                                                                                                                         |
| ------------------ | ------- | -------- | ----------------------------------------------------------------------------------------------------------------------------------------------- |
| `grammar.official` | string  | no       | Id of a grammar compiled into the engine (`ulsp status` lists them).                                                                            |
| `grammar.path`     | string  | no       | Community grammar library (`.so`/`.dylib`/`.dll`) relative to the plugin dir. Not loadable yet: the plugin is refused with a message saying so. |
| `grammar.symbol`   | string  | no       | With `path`: the exported entry point, `tree_sitter_<name>`.                                                                                    |
| `grammar.abi`      | table   | no       | With `path`: the tree-sitter ABI range the library was generated for.                                                                           |
| `grammar.abi.min`  | integer | yes      | Lowest ABI version.                                                                                                                             |
| `grammar.abi.max`  | integer | yes      | Highest ABI version.                                                                                                                            |

## `queries`

Tree-sitter queries by kind (Zed/Helix capture names). Each value is a `.scm` path relative to the plugin dir, or inline query text.

| Key                   | Type   | Required | Meaning                                                                                                                                                                         |
| --------------------- | ------ | -------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `queries.tags`        | string | no       | Definitions and references (`@definition.*`, `@reference.*`, `@name`).                                                                                                          |
| `queries.locals`      | string | no       | Scopes, local definitions and references (`@local.scope`, `@local.definition`, `@local.reference`).                                                                             |
| `queries.highlights`  | string | no       | Syntax highlighting captures.                                                                                                                                                   |
| `queries.folds`       | string | no       | Folding ranges (`@fold`).                                                                                                                                                       |
| `queries.outline`     | string | no       | Document outline (`@item`, `@name`, `@context`).                                                                                                                                |
| `queries.injections`  | string | no       | Embedded languages (`@injection.content`, `@injection.language`).                                                                                                               |
| `queries.textobjects` | string | no       | Function/class/parameter text objects (`@function.outer`, ...).                                                                                                                 |
| `queries.facts`       | string | no       | Extraction patterns run after `tags`, in the FileFacts capture vocabulary (`@definition.*`, `@reference.*`, `@import`, `@test`, `@literal.<kind>`; analysis/extract/rules.hpp). |

## `extraction`

How definitions read: name qualification, head keywords, visibility by spelling.

| Key                                | Type                                                                                                                | Required | Meaning                                                                                          |
| ---------------------------------- | ------------------------------------------------------------------------------------------------------------------- | -------- | ------------------------------------------------------------------------------------------------ |
| `extraction.qualifier`             | string                                                                                                              | no       | Joins nested definition names into a qualified name; default `.`.                                |
| `extraction.keywords`              | list of table                                                                                                       | no       | Tokens before a definition's name that set its visibility or modifiers.                          |
| `extraction.keywords[]`            | table                                                                                                               | no       | One token; give `visibility`, `modifiers` or both.                                               |
| `extraction.keywords[].token`      | string                                                                                                              | yes      | The token as written, e.g. `pub`.                                                                |
| `extraction.keywords[].visibility` | string: one of `public`, `protected`, `private`, `internal`                                                         | no       | The visibility it sets.                                                                          |
| `extraction.keywords[].modifiers`  | list of string: one of `static`, `async`, `abstract`, `const`, `export`, `override`, `virtual`, `final`, `readonly` | no       | The modifiers it sets.                                                                           |
| `extraction.wrappers`              | list of string                                                                                                      | no       | Parent node types whose head tokens belong to the definition they wrap, e.g. `export_statement`. |
| `extraction.name_visibility`       | string: one of `capitalized_is_public`, `underscore_is_private`                                                     | no       | Visibility implied by the name's spelling.                                                       |

## `scopes`

Tier 2: lexical scopes and bindings by node type.

| Key                         | Type                                                                                                                                                                                  | Required | Meaning                                                    |
| --------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------- | ---------------------------------------------------------- |
| `scopes.scopes`             | list of string                                                                                                                                                                        | no       | Node types that open a lexical scope.                      |
| `scopes.definitions`        | list of table                                                                                                                                                                         | no       | Node types that bind a name.                               |
| `scopes.definitions[]`      | table                                                                                                                                                                                 | no       | One binding form.                                          |
| `scopes.definitions[].node` | string                                                                                                                                                                                | yes      | The binding node type.                                     |
| `scopes.definitions[].name` | string                                                                                                                                                                                | no       | Field holding the bound name; default `name`.              |
| `scopes.definitions[].kind` | string: one of `module`, `namespace`, `class`, `struct`, `interface`, `trait`, `enum`, `enum_member`, `function`, `method`, `field`, `property`, `constant`, `variable`, `type_alias` | yes      | What the binding defines.                                  |
| `scopes.references`         | list of string                                                                                                                                                                        | no       | Node types that are name references, usually `identifier`. |

## `imports`

Tier 2: import forms and how a spec resolves to a file.

| Key                             | Type                                                      | Required | Meaning                                                                                                                                                                                                                  |
| ------------------------------- | --------------------------------------------------------- | -------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `imports.calls`                 | list of string                                            | no       | Callee names whose first string argument is an import spec, e.g. `require`.                                                                                                                                              |
| `imports.nodes`                 | list of string                                            | no       | Node types holding an import spec in a string child, e.g. `import_statement`.                                                                                                                                            |
| `imports.wildcard`              | boolean                                                   | no       | An import brings every top-level name of its target into scope (Ruby `require`); default false.                                                                                                                          |
| `imports.resolvers`             | list of table                                             | no       | Tried in order; the first that names an existing file wins. None: imports stay unresolved.                                                                                                                               |
| `imports.resolvers[]`           | table                                                     | no       | One resolution rule.                                                                                                                                                                                                     |
| `imports.resolvers[].kind`      | string: one of `relative`, `rooted`, `module`, `callback` | yes      | `relative`: from the importing file's dir. `rooted`: from each of `roots`. `module`: `separator` becomes `/`, then `roots`. `callback`: `fn` decides.                                                                    |
| `imports.resolvers[].separator` | string                                                    | no       | `module` (required), `relative`: the spec's path separator, e.g. `.`, replaced by `/`.                                                                                                                                   |
| `imports.resolvers[].roots`     | list of string                                            | no       | `rooted`/`module`: dirs relative to the workspace root; `""` is the root. Default `{ "" }`.                                                                                                                              |
| `imports.resolvers[].suffixes`  | list of string                                            | no       | Candidates appended in order, e.g. `.lua`, `/init.lua`; one the spec already ends with is not appended again. The first root with any existing candidate wins, with all of its candidates. Default: the spec as written. |
| `imports.resolvers[].fn`        | function                                                  | no       | `callback`: `fn(spec, importing_file)` returns a workspace-relative path, a list of paths, or nil.                                                                                                                       |

## `receivers`

Tier 2 (P1.5): the spellings that type `x` in `x.m()` without Tier 3. Absent: `.` access, `new Foo(`, `x: Foo`.

| Key                           | Type                                                                            | Required | Meaning                                                                                                  |
| ----------------------------- | ------------------------------------------------------------------------------- | -------- | -------------------------------------------------------------------------------------------------------- |
| `receivers.member_access`     | list of string: one of `arrow`, `colon`                                         | no       | Member-access spellings beyond `.`, `?.` and `::`.                                                       |
| `receivers.constructions`     | list of string: one of `type_call`, `literal`, `any_case_literal`, `new_method` | no       | Constructor-shaped initializers beyond `new Foo(` that bind `x = ...` to a capitalized type.             |
| `receivers.declarations`      | string: one of `type_name`, `name_type`                                         | no       | A typed declaration beyond `x: Foo`: `type_name` is `Foo x` (Java, C#, C), `name_type` is `x Foo` (Go).  |
| `receivers.implicit_self`     | boolean                                                                         | no       | A bare `m()` inside a class may call that class's own `m` (Java, C#, Ruby); default false.               |
| `receivers.directory_package` | boolean                                                                         | no       | Files in one directory share a namespace without importing each other (Go, JVM packages); default false. |
| `receivers.members_only`      | boolean                                                                         | no       | A value's member (`x.f()`, `x->f()`) is never a free function (C, C++); default false.                   |

## `test_markers`

What makes a file or function a test.

| Key                              | Type           | Required | Meaning                                                         |
| -------------------------------- | -------------- | -------- | --------------------------------------------------------------- |
| `test_markers.files`             | list of string | no       | Globs over workspace-relative paths, e.g. `spec/**/*_spec.lua`. |
| `test_markers.calls`             | list of string | no       | Callee names that declare a test, e.g. `describe`, `it`.        |
| `test_markers.function_prefixes` | list of string | no       | Function name prefixes that mark a test, e.g. `test_`.          |
| `test_markers.annotations`       | list of string | no       | Decorators/annotations that mark a test, e.g. `Test`.           |

## `entrypoints`

Where execution starts: roots for dead-code and reachability answers.

| Key                     | Type           | Required | Meaning                                            |
| ----------------------- | -------------- | -------- | -------------------------------------------------- |
| `entrypoints.files`     | list of string | no       | Globs over workspace-relative paths, e.g. `bin/*`. |
| `entrypoints.functions` | list of string | no       | Function names that are entry points, e.g. `main`. |

## `frameworks`

Framework conventions that synthesize edges, e.g. route string to handler.

| Key                                      | Type           | Required | Meaning                                                               |
| ---------------------------------------- | -------------- | -------- | --------------------------------------------------------------------- |
| `frameworks[]`                           | table          | no       | One framework.                                                        |
| `frameworks[].name`                      | string         | yes      | Framework name, e.g. `lapis`.                                         |
| `frameworks[].detect`                    | list of string | no       | File names at the workspace root that switch it on; empty: always on. |
| `frameworks[].routes`                    | list of table  | no       | Calls that register a route.                                          |
| `frameworks[].routes[]`                  | table          | no       | One route-registering call.                                           |
| `frameworks[].routes[].calls`            | list of string | yes      | Callee names, e.g. `app:get`.                                         |
| `frameworks[].routes[].method`           | string         | no       | HTTP method the call registers; default `ANY`.                        |
| `frameworks[].routes[].path_argument`    | integer        | no       | 1-based argument holding the route string; default 1.                 |
| `frameworks[].routes[].handler_argument` | integer        | no       | 1-based argument holding the handler; default 2.                      |

## `completion`

Static completion sources.

| Key                            | Type           | Required | Meaning                                                   |
| ------------------------------ | -------------- | -------- | --------------------------------------------------------- |
| `completion.keywords`          | list of string | no       | Language keywords.                                        |
| `completion.snippets`          | list of table  | no       | Snippets in LSP snippet syntax (`$1`, `${2:name}`, `$0`). |
| `completion.snippets[]`        | table          | no       | One snippet.                                              |
| `completion.snippets[].label`  | string         | yes      | What the completion list shows.                           |
| `completion.snippets[].body`   | string         | yes      | The inserted text.                                        |
| `completion.snippets[].detail` | string         | no       | One line of description.                                  |

## `string_literals`

String arguments worth linking across files and languages (`mentions` edges).

| Key                          | Type                                                                          | Required | Meaning                                         |
| ---------------------------- | ----------------------------------------------------------------------------- | -------- | ----------------------------------------------- |
| `string_literals[]`          | table                                                                         | no       | One literal source.                             |
| `string_literals[].kind`     | string: one of `route`, `env_var`, `sql_table`, `topic`, `event`, `css_class` | yes      | What the string names.                          |
| `string_literals[].calls`    | list of string                                                                | yes      | Callee names, e.g. `os.getenv`.                 |
| `string_literals[].argument` | integer                                                                       | no       | 1-based argument holding the string; default 1. |

## `types`

Tier 3: type rules, one row per node type (docs/plugins/authoring.md, Tier 3). A construct no row describes is unknown, never guessed.

| Key                             | Type                                                                                                                                                                                                                                                              | Required | Meaning                                                                                                               |
| ------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------- | --------------------------------------------------------------------------------------------------------------------- |
| `types.style`                   | string: one of `typescript`, `lua`                                                                                                                                                                                                                                | yes      | How hovers spell types.                                                                                               |
| `types.nodes`                   | list of table                                                                                                                                                                                                                                                     | yes      | What each node type means to the type engine.                                                                         |
| `types.nodes[]`                 | table                                                                                                                                                                                                                                                             | no       | One node type.                                                                                                        |
| `types.nodes[].node`            | string                                                                                                                                                                                                                                                            | yes      | The node type. At most one row per node type.                                                                         |
| `types.nodes[].role`            | string: one of `literal`, `annotation`, `binding`, `parameter`, `function`, `member`, `call`, `construct`, `operator`, `record`, `table`, `class`, `field`, `return`, `transparent`, `cast`, `await`, `array`, `index`, `identifier`, `self`, `scope`, `declares` | yes      | What the node is; the other keys say where its parts are.                                                             |
| `types.nodes[].form`            | string: one of `wrapper`, `primitive`, `named`, `generic`, `array`, `union`, `literal`                                                                                                                                                                            | no       | `annotation`: how to read the type node.                                                                              |
| `types.nodes[].type`            | string                                                                                                                                                                                                                                                            | no       | `literal`, `operator`: the primitive type produced, e.g. `number`.                                                    |
| `types.nodes[].name`            | string                                                                                                                                                                                                                                                            | no       | Field holding the name (`binding`, `parameter`, `function`, `class`, `field`; `annotation` `generic`: the base name). |
| `types.nodes[].annotation`      | string                                                                                                                                                                                                                                                            | no       | Field holding a type annotation.                                                                                      |
| `types.nodes[].value`           | string                                                                                                                                                                                                                                                            | no       | Field holding a value or default.                                                                                     |
| `types.nodes[].names`           | string                                                                                                                                                                                                                                                            | no       | `binding`: child node type listing the names (Lua `variable_list`).                                                   |
| `types.nodes[].values`          | string                                                                                                                                                                                                                                                            | no       | `binding`: child node type listing the values (Lua `expression_list`).                                                |
| `types.nodes[].assign`          | boolean                                                                                                                                                                                                                                                           | no       | `binding`: an assignment to an existing name, not a declaration.                                                      |
| `types.nodes[].local_under`     | string                                                                                                                                                                                                                                                            | no       | `binding` with `assign`: a parent node type that makes it a declaration (Lua `variable_declaration`).                 |
| `types.nodes[].optional`        | boolean                                                                                                                                                                                                                                                           | no       | `parameter`: may be absent; its type includes the first `nullish` type.                                               |
| `types.nodes[].parameters`      | string                                                                                                                                                                                                                                                            | no       | `function`: field holding the parameter list.                                                                         |
| `types.nodes[].result`          | string                                                                                                                                                                                                                                                            | no       | `function`: field holding the return type annotation.                                                                 |
| `types.nodes[].body`            | string                                                                                                                                                                                                                                                            | no       | `function`, `class`: field holding the body.                                                                          |
| `types.nodes[].type_parameters` | string                                                                                                                                                                                                                                                            | no       | `function`, `class`: field holding type parameters; they are unknown inside.                                          |
| `types.nodes[].object`          | string                                                                                                                                                                                                                                                            | no       | `member`, `index`: field holding the object.                                                                          |
| `types.nodes[].property`        | string                                                                                                                                                                                                                                                            | no       | `member`: field holding the member name.                                                                              |
| `types.nodes[].method`          | boolean                                                                                                                                                                                                                                                           | no       | `member`: `a:b(...)` passes `a` first, and `function a:b()` binds `self`.                                             |
| `types.nodes[].callee`          | string                                                                                                                                                                                                                                                            | no       | `call`, `construct`: field holding the callee.                                                                        |
| `types.nodes[].arguments`       | string                                                                                                                                                                                                                                                            | no       | `call`, `construct`: field holding the argument list; `annotation` `generic`: the type arguments.                     |
| `types.nodes[].field`           | string                                                                                                                                                                                                                                                            | no       | `operator`: field holding the operator; `record`, `table`: child node type of one entry.                              |
| `types.nodes[].operators`       | list of string                                                                                                                                                                                                                                                    | no       | `operator`: the operators that produce `type`.                                                                        |
| `types.nodes[].key`             | string                                                                                                                                                                                                                                                            | no       | `record`, `table`: field of an entry holding its key.                                                                 |
| `types.nodes[].shorthand`       | string                                                                                                                                                                                                                                                            | no       | `record`: child node type of a `{ a }` entry.                                                                         |
| `types.nodes[].extends`         | string                                                                                                                                                                                                                                                            | no       | `class`: node type of the base-class clause.                                                                          |
| `types.nodes[].modifier`        | string                                                                                                                                                                                                                                                            | no       | `function`, `field` in a class: the token that makes it static.                                                       |
| `types.metatables`              | list of table                                                                                                                                                                                                                                                     | no       | Calls that make an instance of a class table, e.g. `setmetatable`.                                                    |
| `types.metatables[]`            | table                                                                                                                                                                                                                                                             | no       | One such call.                                                                                                        |
| `types.metatables[].call`       | string                                                                                                                                                                                                                                                            | yes      | The callee name.                                                                                                      |
| `types.metatables[].argument`   | integer                                                                                                                                                                                                                                                           | no       | 1-based argument naming the class; default 2.                                                                         |
| `types.nullish`                 | list of string                                                                                                                                                                                                                                                    | no       | Primitive types a member read looks through in a union, e.g. `nil`.                                                   |
| `types.opaque`                  | list of string                                                                                                                                                                                                                                                    | no       | Annotation names that carry no information, e.g. `any`.                                                               |
| `types.array_type`              | string                                                                                                                                                                                                                                                            | no       | The array type's name, e.g. `Array`.                                                                                  |
| `types.promise_type`            | string                                                                                                                                                                                                                                                            | no       | The promise type `await` unwraps, e.g. `Promise`.                                                                     |
