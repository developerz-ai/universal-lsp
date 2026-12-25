// The plugin manifest schema's rows: ONE table that drives load validation
// (schema.cpp) and the generated docs/plugins/schema.md. Beside it, which rows
// are not stable yet, and which left.
#include "engine/plugin/compile_rules.hpp"
#include "engine/plugin/manifest.hpp"
#include "engine/plugin/schema.hpp"

#include <array>

namespace ulsp::plugin {
namespace {

using enum FieldType;

// clang-format off
constexpr std::array rows = std::to_array<FieldSpec>({
    {"name", string, true, "Plugin name: lowercase letters, digits, `-` and `_`. Unique among loaded plugins.", {}},
    {"version", string, true, "The plugin's own version, `MAJOR.MINOR.PATCH`.", {}},
    {"engine", string, true, "The engine the plugin is written for, `>=MAJOR.MINOR`: that minor or a later one of the same major. Any other engine refuses it: 1.0 refuses `>=0.5`. An engine 0.x is a preview of the next major and answers as its `.0`: 0.8 takes `>=1.0`.", {}},
    {"description", string, false, "One line, printed by `ulsp plugin check`.", {}},

    {"languages", list, true, "The languages this plugin serves; at least one.", {}},
    {"languages[]", record, false, "One language.", {}},
    {"languages[].id", string, true, "Language id, e.g. `lua` (the LSP `languageId`). Unique among loaded plugins.", {}},
    {"languages[].extensions", list, false, "File extensions with the dot, e.g. `.lua`. The longest match wins (`.d.ts` before `.ts`).", {}},
    {"languages[].extensions[]", string, false, "An extension.", {}},
    {"languages[].shared_extensions", list, false, "Extensions another language claims, e.g. `.h`: such a file is this language when its text holds one of `content_markers`, whatever the name says.", {}},
    {"languages[].shared_extensions[]", string, false, "An extension.", {}},
    {"languages[].content_markers", list, false, "Constructs no valid file of the other language holds, as tokens with one space between them, the first a word; `*` is any one word, `...` any tokens but `;`, `{` and `}` whose brackets close: `class * {`, `class * ... : ... * {`. Comments, strings, preprocessor directives and `[[attributes]]` are not searched.", {}},
    {"languages[].content_markers[]", string, false, "A token sequence.", {}},
    {"languages[].filenames", list, false, "Exact file names, e.g. `Makefile`.", {}},
    {"languages[].filenames[]", string, false, "A file name.", {}},
    {"languages[].shebangs", list, false, "Interpreter names for a `#!` first line; `lua` matches `#!/usr/bin/env lua5.4`.", {}},
    {"languages[].shebangs[]", string, false, "An interpreter name.", {}},
    {"languages[].aliases", list, false, "Other names for the language: editor modelines (`ft=py`), Markdown fence info strings.", {}},
    {"languages[].aliases[]", string, false, "An alias.", {}},

    {"grammar", record, true, "The tree-sitter grammar.", {}},
    {"grammar.official", string, true, "Id of a grammar compiled into the engine (`ulsp status` lists them).", {}},

    {"queries", record, false, "Tree-sitter queries by kind (Zed/Helix capture names). Each value is a `.scm` path relative to the plugin dir, or inline query text.", {}},
    {"queries.tags", string, false, "Definitions and references (`@definition.*`, `@reference.*`, `@name`).", {}},
    {"queries.locals", string, false, "Scopes, local definitions and their uses (`@local.scope`, `@local.definition`, `@local.reference`; all of them: authoring.md, `locals` captures).", {}},
    {"queries.highlights", string, false, "Syntax highlighting captures.", {}},
    {"queries.folds", string, false, "Folding ranges (`@fold`).", {}},
    {"queries.outline", string, false, "Document outline (`@item`, `@name`, `@context`).", {}},
    {"queries.injections", string, false, "Embedded languages (`@injection.content`, `@injection.language`).", {}},
    {"queries.facts", string, false, "Extraction patterns run after `tags`, in the FileFacts capture vocabulary (`@definition.*`, `@reference.*`, `@import`, `@test`, `@literal.<kind>`; analysis/extract/rules.hpp).", {}},

    {"extraction", record, false, "How definitions read: name qualification, head keywords, visibility by spelling.", {}},
    {"extraction.qualifier", string, false, "Joins nested definition names into a qualified name; default `.`.", {}},
    {"extraction.module_qualifier", string, false, "Joins what a `module` holds to its name, where that is another separator (PHP `\\`); default: `qualifier`.", {}},
    {"extraction.setter_suffix", string, false, "`x.level = v` calls the method `level` plus this (Ruby `=`); default: an assignment calls nothing.", {}},
    {"extraction.keywords", list, false, "Tokens before a definition's name that set its visibility or modifiers.", {}},
    {"extraction.keywords[]", record, false, "One token; give `visibility`, `modifiers` or both.", {}},
    {"extraction.keywords[].token", string, true, "The token as written, e.g. `pub`.", {}},
    {"extraction.keywords[].visibility", string, false, "The visibility it sets.", visibility_names},
    {"extraction.keywords[].modifiers", list, false, "The modifiers it sets.", {}},
    {"extraction.keywords[].modifiers[]", string, false, "A modifier.", modifier_names},
    {"extraction.wrappers", list, false, "Parent node types whose head tokens belong to the definition they wrap, e.g. `export_statement`.", {}},
    {"extraction.wrappers[]", string, false, "A node type.", {}},
    {"extraction.name_visibility", string, false, "Visibility implied by the name's spelling.", name_visibility_names},

    {"imports", record, false, "Tier 2: how an import's spec resolves to a file. What is an import, an `@import` capture in `facts` says.", {}},
    {"imports.wildcard", boolean, false, "An import brings every top-level name of its target into scope (Ruby `require`); default false.", {}},
    {"imports.resolvers", list, false, "Tried in order; the first that names an existing file wins. None: imports stay unresolved.", {}},
    {"imports.resolvers[]", record, false, "One resolution rule.", {}},
    {"imports.resolvers[].kind", string, true, "`relative`: from the importing file's dir. `rooted`: from each of `roots`. `module`: `separator` becomes `/`, then `roots`. `callback`: `fn` decides.", resolver_kind_names},
    {"imports.resolvers[].separator", string, false, "`module` (required), `relative`: the spec's path separator, e.g. `.`, replaced by `/`.", {}},
    {"imports.resolvers[].roots", list, false, "`rooted`/`module`: dirs relative to the workspace root; `\"\"` is the root. Default `{ \"\" }`.", {}},
    {"imports.resolvers[].roots[]", string, false, "A directory.", {}},
    {"imports.resolvers[].suffixes", list, false, "Candidates appended in order, e.g. `.lua`, `/init.lua`; one the spec already ends with is not appended again. The first root with any existing candidate wins, with all of its candidates. Default: the spec as written.", {}},
    {"imports.resolvers[].suffixes[]", string, false, "A suffix.", {}},
    {"imports.resolvers[].fn", function, false, "`callback`: `fn(spec, importing_file)` returns a workspace-relative path, a list of paths, or nil.", {}},

    {"autoload", record, false, "Where a constant is found that no file requires (Ruby's Zeitwerk): in the file its name spells, `Foo::BarBaz` in `foo/bar_baz` below a root, case and `_` aside. A `@literal.autoload_root` in `queries.facts` adds a root the project sets, `@literal.autoload_ignore` takes a directory below it out, `@literal.library` names a library whose module may hold any constant.", {}},
    {"autoload.suffix", string, true, "What such a file's name ends with, e.g. `.rb`.", {}},
    {"autoload.application", string, true, "A file, e.g. `config/application.rb`: the directory it is below is a program, whose constants no other sees.", {}},
    {"autoload.parts", list, false, "Files, e.g. `*.gemspec`: a directory with one is a part of the program around it, with roots of its own.", {}},
    {"autoload.parts[]", string, false, "A path below the part; `*` is any part of one name.", {}},
    {"autoload.roots", list, false, "Directories below an application or a part, e.g. `app/*`; the longest that a file is below counts.", {}},
    {"autoload.roots[]", string, false, "A directory; `*` is any part of one name.", {}},
    {"autoload.load_path", list, false, "Directories below the workspace where a `require` looks, e.g. `lib`: of several definitions the one there is meant, unless another has such a place too.", {}},
    {"autoload.load_path[]", string, false, "A directory; `\"\"` is the workspace.", {}},

    {"associations", record, false, "The class that an `@reference.association` names by a rule of its framework: Rails' `has_many :line_items` is of a `LineItem`.", {}},
    {"associations.models", list, false, "Classes whose subclasses have such calls, whole: `ActiveRecord::Base`. In any other class what one names is a guess.", {}},
    {"associations.models[]", string, false, "A class.", {}},
    {"associations.singular", list, false, "How a name of several (`@reference.association.many`) reads for one: the first ending it has is replaced.", {}},
    {"associations.singular[]", record, false, "One ending.", {}},
    {"associations.singular[].many", string, true, "The ending, e.g. `ies`.", {}},
    {"associations.singular[].one", string, true, "What takes its place, e.g. `y`.", {}},

    {"receivers", record, false, "Tier 2 (P1.5): the spellings that type `x` in `x.m()` without Tier 3. Absent: `.` access, `new Foo(`, `x: Foo`.", {}},
    {"receivers.member_access", list, false, "Member-access spellings beyond `.`, `?.` and `::`.", {}},
    {"receivers.member_access[]", string, false, "`arrow`: `obj->m` (C, C++, PHP). `colon`: `obj:m` (Lua).", member_access_names},
    {"receivers.constructions", list, false, "Constructor-shaped initializers beyond `new Foo(` that bind `x = ...` to a capitalized type.", {}},
    {"receivers.constructions[]", string, false, "`type_call`: `Foo(...)`. `literal`: `Foo{...}`. `any_case_literal`: a `literal` of any type name (needs `literal`). `new_method`: `Foo.new`, `Foo::new(`, `Foo:new(`.", construction_names},
    {"receivers.constructors", list, false, "Methods of a type that run when an instance of it is made, by name: `__init__`, `initialize`, `constructor`. `@type`: one named as its type (Java, C#, C++). What makes an instance then counts as a use of them.", {}},
    {"receivers.constructors[]", string, false, "A method's name, or `@type`.", {}},
    {"receivers.declarations", string, false, "A typed declaration beyond `x: Foo`: `type_name` is `Foo x` (Java, C#, C), `name_type` is `x Foo` (Go).", declaration_order_names},
    {"receivers.implicit_self", boolean, false, "A bare `m()` inside a class may call that class's own `m` (Java, C#, Ruby); default false.", {}},
    {"receivers.directory_package", boolean, false, "Files in one directory share a namespace without importing each other (Go, JVM packages); default false.", {}},
    {"receivers.members_only", boolean, false, "A value's member (`x.f()`, `x->f()`) is never a free function (C, C++); default false.", {}},
    {"receivers.unseen_names", string, false, "What a bare name that its file neither declares nor imports can mean in another file. `workspace`: any top-level definition, one load namespace (Ruby). `linker`: a function or variable with external linkage (C). `module`: nothing, another module's names need an import (Python, Go). `es_module`: the same, but a file with no import or export is a script everyone sees (TypeScript). `package`: the file's own declared package (Java). `namespace`: a definition outside every namespace (PHP). `candidates`: no telling, never a certain edge; default.", unseen_names_names},

    {"entrypoints", record, false, "Where execution starts: roots for dead-code and reachability answers.", {}},
    {"entrypoints.files", list, false, "Globs over workspace-relative paths, e.g. `bin/*`.", {}},
    {"entrypoints.files[]", string, false, "A glob.", {}},
    {"entrypoints.functions", list, false, "Function names that are entry points, e.g. `main`.", {}},
    {"entrypoints.functions[]", string, false, "A function name.", {}},

    {"completion", record, false, "Static completion sources.", {}},
    {"completion.keywords", list, false, "Language keywords.", {}},
    {"completion.keywords[]", string, false, "A keyword.", {}},
    {"completion.snippets", list, false, "Snippets in LSP snippet syntax (`$1`, `${2:name}`, `$0`).", {}},
    {"completion.snippets[]", record, false, "One snippet.", {}},
    {"completion.snippets[].label", string, true, "What the completion list shows.", {}},
    {"completion.snippets[].body", string, true, "The inserted text.", {}},
    {"completion.snippets[].detail", string, false, "One line of description.", {}},

    {"types", record, false, "Tier 3: type rules, one row per node type (docs/plugins/authoring.md, Tier 3). A construct no row describes is unknown, never guessed.", {}},
    {"types.style", string, true, "How hovers spell types.", type_style_names},
    {"types.nodes", list, true, "What each node type means to the type engine.", {}},
    {"types.nodes[]", record, false, "One node type.", {}},
    {"types.nodes[].node", string, true, "The node type. One row per node type, except: `operator` rows may share one (one row per result type), `literal` rows too (one per prefix set), and one `annotation` row may sit beside another (Python's `identifier` is a name read and, in an annotation, a type).", {}},
    {"types.nodes[].role", string, true, "What the node is; the other keys say where its parts are.", type_role_names},
    {"types.nodes[].form", string, false, "`annotation`: how to read the type node.", type_form_names},
    {"types.nodes[].type", string, false, "`literal`, `operator`: the primitive type produced, e.g. `number`. `annotation` `generic`: the type's name, every named child an argument (Swift's `[K: V]` is `Dictionary`).", {}},
    {"types.nodes[].name", string, false, "Field holding the name (`binding`, `parameter`, `function`, `class`, `field`; a `class` without one is the class side of the one around it, Ruby's `class << self`; `annotation` `generic`: the base name). `parameter`, `generic`: absent, the first named child.", {}},
    {"types.nodes[].annotation", string, false, "Field holding a type annotation.", {}},
    {"types.nodes[].value", string, false, "Field holding a value or default. `switch`: the selector. `branch`: the value when the first of `alternatives` is absent (PHP `$a ?: $b`); needs `alternatives`. `literal`: the greatest number the row's type holds, in decimal digits, at most 18446744073709551615; a literal past it takes a later row (C# `2147483648` is a `uint`).", {}},
    {"types.nodes[].names", string, false, "`switch`: the label node type; a bare name in a label is a member of the selector's type (Java `case RED:`). `binding`: child node type listing the names (Lua `variable_list`); `scope`: child node type whose `name` field names are declared before the rest is read (a comprehension's `for` clause); `sequence`: child node type that gives no value (Ruby `ensure`).", {}},
    {"types.nodes[].values", string, false, "`binding`: child node type listing the values (Lua `expression_list`).", {}},
    {"types.nodes[].assign", boolean, false, "`declares`: the names are written to, and declared only when new (Ruby `for x in all`). `binding`: an assignment to an existing name, not a declaration; a new name is declared in the current scope (Python), or with `local_under` is a global (Lua).", {}},
    {"types.nodes[].local_under", string, false, "`binding` with `assign`: a parent node type that makes it a declaration (Lua `variable_declaration`).", {}},
    {"types.nodes[].optional", boolean, false, "`parameter`: may be absent; its type includes the first `nullish` type. `cast`: gives that when the value is no such type (C# `x as Store`). `member`, `call`: gives that when the object is one of `nullish` (PHP `$a?->b`); needs `nullish`. With `operators`, only where one of them is a child's type (TypeScript `optional_chain`, Kotlin `?.`, in the child `field`). `branch`: gives that where one of `alternatives` is absent (Ruby `if` with no `else`). `field`: may be absent, so its type includes that; with `operators`, only where it has one of them (TypeScript `title?: string`).", {}},
    {"types.nodes[].parameters", string, false, "`function`: field holding the parameter list. `class`: the header's, each a member (Kotlin, with `names`: only one that has such a child; a C# record).", {}},
    {"types.nodes[].result", string, false, "`function`: field holding the return type annotation.", {}},
    {"types.nodes[].body", string, false, "`function`, `class`: field holding the body. A `class` whose body is a type an `annotation` row reads is an alias of it (`type A = B`); any other body lists members (an interface, an object type).", {}},
    {"types.nodes[].type_parameters", string, false, "`function`, `class`: field holding type parameters, each a variable (unknown when bounded); `construct`: field holding explicit type arguments.", {}},
    {"types.nodes[].object", string, false, "`member`, `index`: field holding the object; absent on a `member`, the node is a variable of `self` (Ruby `@store`). `function`: field holding what the method is defined on (Go's receiver, Ruby's `def self.build`). `declares`: field holding the array the name is given one element of (a loop's iterable), read before the name exists.", {}},
    {"types.nodes[].property", string, false, "`member`: field holding the member name. `parameter`: the parameter is a member of its method's class too, of this name (PHP `__construct(private Repo $repo)`).", {}},
    {"types.nodes[].method", boolean, false, "`member`: `a:b(...)` passes `a` first, and `function a:b()` binds `self`; `function`: in a class body, the first parameter is the instance (Python `self`).", {}},
    {"types.nodes[].callee", string, false, "`call`, `construct`: field holding the callee.", {}},
    {"types.nodes[].arguments", string, false, "`call`, `construct`: field holding the argument list; `class`: the header's parameter list when none is a member: its methods see them, after what the class and its bases have (C#); `return`: child node type holding the values, more than one of which is no single type (Ruby); `annotation` `generic`: the type arguments (absent: the last named child).", {}},
    {"types.nodes[].field", string, false, "`operator`: field holding the operator; `record`, `table`: child node type of one entry.", {}},
    {"types.nodes[].operators", list, false, "`operator`: the operators that produce `type`; absent, every operator does. `literal`: the prefixes (the text before the first quote, any case) that produce `type`, e.g. Python's `b`; absent, the default row. `annotation` `union`: accepted operator tokens in the `operator` field. `declares` with `alternatives`: the tokens of an include guard (C's `#ifndef`); absent, none is. `declares` with `object`: the operators in `field` that give an element (`of`, not `in`); absent, every one does.", {}},
    {"types.nodes[].operators[]", string, false, "An operator, e.g. `+` for an expression or `|` for a union annotation.", {}},
    {"types.nodes[].alternatives", list, false, "`branch`, `sequence`, `operator`: the fields or child node types whose values the node may have (an `if`'s branches, the sides of an `or`, a body's `rescue`). They must agree: a node whose alternatives differ has no type. `declares`: the other branches (C's `#else`); with one, or with none and no include guard (one of `operators` among its tokens, and a first child that defines what the `name` field names), what the node declares is unknown.", {}},
    {"types.nodes[].alternatives[]", string, false, "A field name, or a child node type.", {}},
    {"types.nodes[].isolated", boolean, false, "`function`, `class`: its body does not see the local names around it, only classes and constants (a Ruby `def`, a PHP function).", {}},
    {"types.nodes[].constant", boolean, false, "`identifier`: names a class or a constant: seen from `isolated` bodies, and the class of that name when the file declares none (Ruby `constant`).", {}},
    {"types.nodes[].mixin", boolean, false, "`class`: a module or trait other classes include: what `self` is in its methods is not known.", {}},
    {"types.nodes[].block", boolean, false, "`sequence`, `branch`: the names declared in it end with it (Kotlin).", {}},
    {"types.nodes[].key", string, false, "`record`, `table`: field of an entry holding its key.", {}},
    {"types.nodes[].shorthand", string, false, "`record`: child node type of a `{ a }` entry.", {}},
    {"types.nodes[].extends", string, false, "`class`: node type of the base-class clause.", {}},
    {"types.nodes[].modifier", string, false, "`function`, `field` in a class: the token that makes it static; `literal`: a suffix (any case) that gives this row's type, e.g. Python's `j`. `parameter`: the token that makes it a vararg, in it or in the child before it no row describes (Kotlin `vararg`): an array of its annotation. `declares`: field holding the word that gives the names a scope of their own (JavaScript's `const`; `var` does not); without it they are written to, as with `assign`.", {}},
    {"types.nodes[].present", string, false, "`operator`, `branch`: the one of `alternatives` whose value is the node's only when it is none of `nullish` (the left side of `a ?? b`). `transparent`: the operator token that makes the value never one of `nullish` (`x!!`); the node without it is its operand's value (`n++`).", {}},
    {"types.nodes[].absent", string, false, "`operator`, `branch`: the one of `alternatives` whose value is the node's only when it is one of `nullish`, or false (the left side of `a && b`).", {}},
    {"types.metatables", list, false, "Calls that make an instance of a class table, e.g. `setmetatable`.", {}},
    {"types.metatables[]", record, false, "One such call.", {}},
    {"types.metatables[].call", string, true, "The callee name.", {}},
    {"types.metatables[].argument", integer, false, "1-based argument naming the class; default 2.", {}},
    {"types.nullish", list, false, "Primitive types a member read looks through in a union, e.g. `nil`.", {}},
    {"types.nullish[]", string, false, "A primitive type name.", {}},
    {"types.opaque", list, false, "Annotation names that carry no information, e.g. `any`.", {}},
    {"types.opaque[]", string, false, "A type name.", {}},
    {"types.array_type", string, false, "The array type's name, e.g. `Array`. Where arrays have a spelling and no name (Java, Go, C#), `[]`: a class called `Array` is then another type.", {}},
    {"types.promise_type", string, false, "The promise type `await` unwraps, e.g. `Promise`.", {}},
    {"types.primitives", list, false, "Annotation names (`named` form) that are primitives, e.g. Python's `int`: the literal rows' types.", {}},
    {"types.primitives[]", string, false, "A primitive type name.", {}},
    {"types.optional_type", string, false, "Generic annotation meaning its argument or the first `nullish` type, e.g. `Optional`.", {}},
    {"types.union_type", string, false, "Generic annotation meaning a union of its arguments, e.g. `Union`.", {}},
    {"types.closed_classes", boolean, false, "A class declares all its instance members: reading one it and its bases lack is a diagnostic. Off for languages whose objects gain attributes at run time.", {}},
    {"types.object_members", list, false, "With `closed_classes`: members every instance has, e.g. `toString`.", {}},
    {"types.object_members[]", string, false, "A member name.", {}},
    {"types.strict_arity", boolean, false, "A call passes what the function declares: a count outside its required and optional parameters is a diagnostic. Off for Lua, where a missing argument is nil.", {}},
    {"types.nested_types", string, false, "What joins a nested type to the one around it (`::`, `.`): two nested types of one name are two types, and a type is looked up from the innermost class outwards. Outside a function's body, code runs as it is read (Ruby): only a type or constant declared before it counts. A function's body may run at any point after its definition: where one declared later would hide one declared before, what it names is unknown.", {}},
    {"types.open_classes", boolean, false, "A class's members may be in other files (a Ruby class opened twice, a C# partial class, a base): a member its file does not show is looked for across the workspace.", {}},
    {"types.agreeing_writes", boolean, false, "Nothing declares a name's type: a name, a field and a function's result have one only when every value the file gives them has it, or is one of `nullish`, which the type then includes (Ruby).", {}},
    {"types.self_calls", boolean, false, "A bare name no local binds is a call on `self` (Ruby).", {}},
    {"types.constructor", string, false, "The method that makes an instance of the class it is called on, e.g. Ruby's `new`.", {}},
    {"types.class_factories", list, false, "Calls whose result, given to a constant, is a class of that name, e.g. `Struct.new`.", {}},
    {"types.class_factories[]", string, false, "Receiver and method, as written.", {}},
    {"types.visibility_calls", list, false, "Calls in a class body around a definition that leave it as it is, e.g. `private def find`.", {}},
    {"types.visibility_calls[]", string, false, "A callee name.", {}},
    {"types.ancestor_calls", list, false, "Calls in a class body that give the class an ancestor whose constants its methods see, after its own and before the top level's (Ruby `include`). The type engine leaves a name read in such a class to the resolver, which looks in the ancestors the workspace shows; one outside it (a gem's class) is assumed to hold no constant (docs/analysis/README.md).", {}},
    {"types.ancestor_calls[]", string, false, "A callee name.", {}},
    {"types.attributes", list, false, "Calls in a class body whose symbols name methods that read a field, e.g. `attr_reader :store`.", {}},
    {"types.attributes[]", record, false, "One such call.", {}},
    {"types.attributes[].call", string, true, "The callee name.", {}},
    {"types.attributes[].prefix", string, false, "What the field's name has before the method's, e.g. `@`.", {}},
    {"types.attributes[].reads", boolean, false, "It declares a method of that name that returns the field.", {}},
    {"types.attributes[].writes", boolean, false, "It lets any file write the field, so nothing here proves the field's type.", {}},
    {"types.mutating", list, false, "Value types and their methods that change the value in place, e.g. Swift's `Array` and `append`: such a call on a property (`self.lines.append(l)`) writes the property, where the engine proves the receiver is of that type.", {}},
    {"types.mutating[]", record, false, "One value type.", {}},
    {"types.mutating[].type", string, true, "The type's name, as a receiver's type is named, e.g. `Array`.", {}},
    {"types.mutating[].methods", list, true, "Its methods that change it, e.g. `append`.", {}},
    {"types.mutating[].methods[]", string, false, "A method name.", {}},
    {"types.never", list, false, "Calls that do not return, e.g. `raise`: a branch ending in one gives no value.", {}},
    {"types.never[]", string, false, "A callee name.", {}},
    {"types.returns_receiver", list, false, "Members every object has that return the object itself, e.g. `freeze`, unless its type has one of that name.", {}},
    {"types.returns_receiver[]", string, false, "A method name, with no arguments but a block.", {}},
    {"types.rebinds_self", list, false, "Members whose block runs on another `self`, e.g. `instance_eval`.", {}},
    {"types.rebinds_self[]", string, false, "A method name.", {}},
    {"types.library_self", list, false, "Calls whose block runs on an object of a library, e.g. Kotlin `launch`: `this` is not known there, a bare name is still a member of the class around it.", {}},
    {"types.library_self[]", string, false, "A function name.", {}},
    {"types.implicit_parameters", list, false, "Names a block uses for its arguments without declaring them, e.g. Ruby `_1` and `it`: never a call when nothing binds them.", {}},
    {"types.implicit_parameters[]", string, false, "A name.", {}},
    {"types.static_receivers", boolean, false, "A receiver no name of the file is (`Repo.Create()`) may be a type of another file: what its static members return is looked for there.", {}},
    {"types.bare_members", boolean, false, "A class's methods read its fields and properties without `this` (C#, Kotlin).", {}},
    {"types.self_name", string, false, "How a variable that is the instance a method runs on is spelled (PHP `$this`). In a class `self` and `static` are then the class and the one called, and what a method returns of the instance is its receiver.", {}},
    {"types.properties_apart", boolean, false, "A class may have a property and a method of one name, each read its own way (PHP `$repo->store`, `$repo->store()`).", {}},
    {"types.doc_types", boolean, false, "A doc comment's `@type {T}`, `@param {T} name` and `@returns {T}` are read as annotations (JSDoc).", {}},
});

constexpr std::array provisional_rows = std::to_array<ProvisionalKey>({
    {"queries.folds", "compiled and checked; no answer reads it (folding ranges come from the syntax tree)"},
    {"queries.outline", "compiled and checked; no answer reads it (the outline comes from the definitions)"},
    {"autoload", "one autoloader has it, Zeitwerk; a second may need other keys"},
    {"associations", "one framework has it, Rails; a second may need other keys"},
    {"receivers", "how a receiver's type is read from its spelling still changes with each language it learns"},
    {"types", "the type rules still grow with every language that gets them"},
});

/// What 1.0 left out rather than promise. A plugin that had one of these lost nothing by it.
constexpr std::array removed_rows = std::to_array<RemovedKey>({
    {"grammar.path", "left the schema in 1.0: it described a grammar library of the plugin's own, and this engine loads none", "name a grammar the engine ships: grammar = { official = \"<id>\" }"},
    {"grammar.symbol", "left the schema in 1.0: it described a grammar library of the plugin's own, and this engine loads none", "name a grammar the engine ships: grammar = { official = \"<id>\" }"},
    {"grammar.abi", "left the schema in 1.0: it described a grammar library of the plugin's own, and this engine loads none", "name a grammar the engine ships: grammar = { official = \"<id>\" }"},
    {"queries.textobjects", "left the schema in 1.0: nothing read it", "remove it"},
    {"scopes", "left the schema in 1.0: nothing read it", "remove it; `queries.locals` says what the scopes are (@local.scope, @local.definition)"},
    {"imports.calls", "left the schema in 1.0: nothing read it", "remove it; an @import capture in `queries.facts` extracts an import"},
    {"imports.nodes", "left the schema in 1.0: nothing read it", "remove it; an @import capture in `queries.facts` extracts an import"},
    {"test_markers", "left the schema in 1.0: nothing read it", "remove it; a @test or @test.suite capture in `queries.facts` marks a test"},
    {"string_literals", "left the schema in 1.0: nothing read it", "remove it; a @literal.<kind> capture in `queries.facts` extracts the string"},
});
// clang-format on

} // namespace

std::span<const FieldSpec> schema() {
    return rows;
}

std::span<const ProvisionalKey> provisional_keys() {
    return provisional_rows;
}

std::span<const RemovedKey> removed_keys() {
    return removed_rows;
}

} // namespace ulsp::plugin
