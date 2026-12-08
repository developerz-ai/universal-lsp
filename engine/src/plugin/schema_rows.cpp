// The plugin manifest schema's rows: ONE table that drives load validation
// (schema.cpp) and the generated docs/plugins/schema.md.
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
    {"engine", string, true, "Minimum engine version, `>=MAJOR.MINOR`. A plugin needing a newer engine refuses to load.", {}},
    {"description", string, false, "One line for `ulsp status` and `ulsp plugin check`.", {}},

    {"languages", list, true, "The languages this plugin serves; at least one.", {}},
    {"languages[]", record, false, "One language.", {}},
    {"languages[].id", string, true, "Language id, e.g. `lua` (the LSP `languageId`). Unique among loaded plugins.", {}},
    {"languages[].extensions", list, false, "File extensions with the dot, e.g. `.lua`. The longest match wins (`.d.ts` before `.ts`).", {}},
    {"languages[].extensions[]", string, false, "An extension.", {}},
    {"languages[].filenames", list, false, "Exact file names, e.g. `Makefile`.", {}},
    {"languages[].filenames[]", string, false, "A file name.", {}},
    {"languages[].shebangs", list, false, "Interpreter names for a `#!` first line; `lua` matches `#!/usr/bin/env lua5.4`.", {}},
    {"languages[].shebangs[]", string, false, "An interpreter name.", {}},
    {"languages[].aliases", list, false, "Other names for the language: editor modelines (`ft=py`), Markdown fence info strings.", {}},
    {"languages[].aliases[]", string, false, "An alias.", {}},

    {"grammar", record, true, "The tree-sitter grammar: exactly one of `official` or `path`.", {}},
    {"grammar.official", string, false, "Id of a grammar compiled into the engine (`ulsp status` lists them).", {}},
    {"grammar.path", string, false, "Community grammar library (`.so`/`.dylib`/`.dll`) relative to the plugin dir. Not loadable yet: the plugin is refused with a message saying so.", {}},
    {"grammar.symbol", string, false, "With `path`: the exported entry point, `tree_sitter_<name>`.", {}},
    {"grammar.abi", record, false, "With `path`: the tree-sitter ABI range the library was generated for.", {}},
    {"grammar.abi.min", integer, true, "Lowest ABI version.", {}},
    {"grammar.abi.max", integer, true, "Highest ABI version.", {}},

    {"queries", record, false, "Tree-sitter queries by kind (Zed/Helix capture names). Each value is a `.scm` path relative to the plugin dir, or inline query text.", {}},
    {"queries.tags", string, false, "Definitions and references (`@definition.*`, `@reference.*`, `@name`).", {}},
    {"queries.locals", string, false, "Scopes, local definitions and references (`@local.scope`, `@local.definition`, `@local.reference`).", {}},
    {"queries.highlights", string, false, "Syntax highlighting captures.", {}},
    {"queries.folds", string, false, "Folding ranges (`@fold`).", {}},
    {"queries.outline", string, false, "Document outline (`@item`, `@name`, `@context`).", {}},
    {"queries.injections", string, false, "Embedded languages (`@injection.content`, `@injection.language`).", {}},
    {"queries.textobjects", string, false, "Function/class/parameter text objects (`@function.outer`, ...).", {}},
    {"queries.facts", string, false, "Extraction patterns run after `tags`, in the FileFacts capture vocabulary (`@definition.*`, `@reference.*`, `@import`, `@test`, `@literal.<kind>`; analysis/extract/rules.hpp).", {}},

    {"extraction", record, false, "How definitions read: name qualification, head keywords, visibility by spelling.", {}},
    {"extraction.qualifier", string, false, "Joins nested definition names into a qualified name; default `.`.", {}},
    {"extraction.keywords", list, false, "Tokens before a definition's name that set its visibility or modifiers.", {}},
    {"extraction.keywords[]", record, false, "One token; give `visibility`, `modifiers` or both.", {}},
    {"extraction.keywords[].token", string, true, "The token as written, e.g. `pub`.", {}},
    {"extraction.keywords[].visibility", string, false, "The visibility it sets.", visibility_names},
    {"extraction.keywords[].modifiers", list, false, "The modifiers it sets.", {}},
    {"extraction.keywords[].modifiers[]", string, false, "A modifier.", modifier_names},
    {"extraction.wrappers", list, false, "Parent node types whose head tokens belong to the definition they wrap, e.g. `export_statement`.", {}},
    {"extraction.wrappers[]", string, false, "A node type.", {}},
    {"extraction.name_visibility", string, false, "Visibility implied by the name's spelling.", name_visibility_names},

    {"scopes", record, false, "Tier 2: lexical scopes and bindings by node type.", {}},
    {"scopes.scopes", list, false, "Node types that open a lexical scope.", {}},
    {"scopes.scopes[]", string, false, "A node type.", {}},
    {"scopes.definitions", list, false, "Node types that bind a name.", {}},
    {"scopes.definitions[]", record, false, "One binding form.", {}},
    {"scopes.definitions[].node", string, true, "The binding node type.", {}},
    {"scopes.definitions[].name", string, false, "Field holding the bound name; default `name`.", {}},
    {"scopes.definitions[].kind", string, true, "What the binding defines.", definition_kind_names},
    {"scopes.references", list, false, "Node types that are name references, usually `identifier`.", {}},
    {"scopes.references[]", string, false, "A node type.", {}},

    {"imports", record, false, "Tier 2: import forms and how a spec resolves to a file.", {}},
    {"imports.calls", list, false, "Callee names whose first string argument is an import spec, e.g. `require`.", {}},
    {"imports.calls[]", string, false, "A callee name.", {}},
    {"imports.nodes", list, false, "Node types holding an import spec in a string child, e.g. `import_statement`.", {}},
    {"imports.nodes[]", string, false, "A node type.", {}},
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

    {"test_markers", record, false, "What makes a file or function a test.", {}},
    {"test_markers.files", list, false, "Globs over workspace-relative paths, e.g. `spec/**/*_spec.lua`.", {}},
    {"test_markers.files[]", string, false, "A glob.", {}},
    {"test_markers.calls", list, false, "Callee names that declare a test, e.g. `describe`, `it`.", {}},
    {"test_markers.calls[]", string, false, "A callee name.", {}},
    {"test_markers.function_prefixes", list, false, "Function name prefixes that mark a test, e.g. `test_`.", {}},
    {"test_markers.function_prefixes[]", string, false, "A prefix.", {}},
    {"test_markers.annotations", list, false, "Decorators/annotations that mark a test, e.g. `Test`.", {}},
    {"test_markers.annotations[]", string, false, "An annotation name.", {}},

    {"entrypoints", record, false, "Where execution starts: roots for dead-code and reachability answers.", {}},
    {"entrypoints.files", list, false, "Globs over workspace-relative paths, e.g. `bin/*`.", {}},
    {"entrypoints.files[]", string, false, "A glob.", {}},
    {"entrypoints.functions", list, false, "Function names that are entry points, e.g. `main`.", {}},
    {"entrypoints.functions[]", string, false, "A function name.", {}},

    {"frameworks", list, false, "Framework conventions that synthesize edges, e.g. route string to handler.", {}},
    {"frameworks[]", record, false, "One framework.", {}},
    {"frameworks[].name", string, true, "Framework name, e.g. `lapis`.", {}},
    {"frameworks[].detect", list, false, "File names at the workspace root that switch it on; empty: always on.", {}},
    {"frameworks[].detect[]", string, false, "A file name.", {}},
    {"frameworks[].routes", list, false, "Calls that register a route.", {}},
    {"frameworks[].routes[]", record, false, "One route-registering call.", {}},
    {"frameworks[].routes[].calls", list, true, "Callee names, e.g. `app:get`.", {}},
    {"frameworks[].routes[].calls[]", string, false, "A callee name.", {}},
    {"frameworks[].routes[].method", string, false, "HTTP method the call registers; default `ANY`.", {}},
    {"frameworks[].routes[].path_argument", integer, false, "1-based argument holding the route string; default 1.", {}},
    {"frameworks[].routes[].handler_argument", integer, false, "1-based argument holding the handler; default 2.", {}},

    {"completion", record, false, "Static completion sources.", {}},
    {"completion.keywords", list, false, "Language keywords.", {}},
    {"completion.keywords[]", string, false, "A keyword.", {}},
    {"completion.snippets", list, false, "Snippets in LSP snippet syntax (`$1`, `${2:name}`, `$0`).", {}},
    {"completion.snippets[]", record, false, "One snippet.", {}},
    {"completion.snippets[].label", string, true, "What the completion list shows.", {}},
    {"completion.snippets[].body", string, true, "The inserted text.", {}},
    {"completion.snippets[].detail", string, false, "One line of description.", {}},

    {"string_literals", list, false, "String arguments worth linking across files and languages (`mentions` edges).", {}},
    {"string_literals[]", record, false, "One literal source.", {}},
    {"string_literals[].kind", string, true, "What the string names.", literal_kind_names},
    {"string_literals[].calls", list, true, "Callee names, e.g. `os.getenv`.", {}},
    {"string_literals[].calls[]", string, false, "A callee name.", {}},
    {"string_literals[].argument", integer, false, "1-based argument holding the string; default 1.", {}},

    {"types", record, false, "Tier 3: type rules, one row per node type (docs/plugins/authoring.md, Tier 3). A construct no row describes is unknown, never guessed.", {}},
    {"types.style", string, true, "How hovers spell types.", type_style_names},
    {"types.nodes", list, true, "What each node type means to the type engine.", {}},
    {"types.nodes[]", record, false, "One node type.", {}},
    {"types.nodes[].node", string, true, "The node type. At most one row per node type.", {}},
    {"types.nodes[].role", string, true, "What the node is; the other keys say where its parts are.", type_role_names},
    {"types.nodes[].form", string, false, "`annotation`: how to read the type node.", type_form_names},
    {"types.nodes[].type", string, false, "`literal`, `operator`: the primitive type produced, e.g. `number`.", {}},
    {"types.nodes[].name", string, false, "Field holding the name (`binding`, `parameter`, `function`, `class`, `field`; `annotation` `generic`: the base name).", {}},
    {"types.nodes[].annotation", string, false, "Field holding a type annotation.", {}},
    {"types.nodes[].value", string, false, "Field holding a value or default.", {}},
    {"types.nodes[].names", string, false, "`binding`: child node type listing the names (Lua `variable_list`).", {}},
    {"types.nodes[].values", string, false, "`binding`: child node type listing the values (Lua `expression_list`).", {}},
    {"types.nodes[].assign", boolean, false, "`binding`: an assignment to an existing name, not a declaration.", {}},
    {"types.nodes[].local_under", string, false, "`binding` with `assign`: a parent node type that makes it a declaration (Lua `variable_declaration`).", {}},
    {"types.nodes[].optional", boolean, false, "`parameter`: may be absent; its type includes the first `nullish` type.", {}},
    {"types.nodes[].parameters", string, false, "`function`: field holding the parameter list.", {}},
    {"types.nodes[].result", string, false, "`function`: field holding the return type annotation.", {}},
    {"types.nodes[].body", string, false, "`function`, `class`: field holding the body.", {}},
    {"types.nodes[].type_parameters", string, false, "`function`, `class`: field holding type parameters; they are unknown inside.", {}},
    {"types.nodes[].object", string, false, "`member`, `index`: field holding the object.", {}},
    {"types.nodes[].property", string, false, "`member`: field holding the member name.", {}},
    {"types.nodes[].method", boolean, false, "`member`: `a:b(...)` passes `a` first, and `function a:b()` binds `self`.", {}},
    {"types.nodes[].callee", string, false, "`call`, `construct`: field holding the callee.", {}},
    {"types.nodes[].arguments", string, false, "`call`, `construct`: field holding the argument list; `annotation` `generic`: the type arguments.", {}},
    {"types.nodes[].field", string, false, "`operator`: field holding the operator; `record`, `table`: child node type of one entry.", {}},
    {"types.nodes[].operators", list, false, "`operator`: the operators that produce `type`.", {}},
    {"types.nodes[].operators[]", string, false, "An operator, e.g. `+`.", {}},
    {"types.nodes[].key", string, false, "`record`, `table`: field of an entry holding its key.", {}},
    {"types.nodes[].shorthand", string, false, "`record`: child node type of a `{ a }` entry.", {}},
    {"types.nodes[].extends", string, false, "`class`: node type of the base-class clause.", {}},
    {"types.nodes[].modifier", string, false, "`function`, `field` in a class: the token that makes it static.", {}},
    {"types.metatables", list, false, "Calls that make an instance of a class table, e.g. `setmetatable`.", {}},
    {"types.metatables[]", record, false, "One such call.", {}},
    {"types.metatables[].call", string, true, "The callee name.", {}},
    {"types.metatables[].argument", integer, false, "1-based argument naming the class; default 2.", {}},
    {"types.nullish", list, false, "Primitive types a member read looks through in a union, e.g. `nil`.", {}},
    {"types.nullish[]", string, false, "A primitive type name.", {}},
    {"types.opaque", list, false, "Annotation names that carry no information, e.g. `any`.", {}},
    {"types.opaque[]", string, false, "A type name.", {}},
    {"types.array_type", string, false, "The array type's name, e.g. `Array`.", {}},
    {"types.promise_type", string, false, "The promise type `await` unwraps, e.g. `Promise`.", {}},
});
// clang-format on

} // namespace

std::span<const FieldSpec> schema() {
    return rows;
}

} // namespace ulsp::plugin
