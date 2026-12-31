; Extraction facts for TSX, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp). The ECMAScript part is shared
; with plugins/javascript and plugins/typescript: change all three together.

((comment)* @doc
  .
  (export_statement declaration: (function_declaration name: (identifier) @name) @definition.function)
  (#select-adjacent! @doc @definition.function))
((comment)* @doc
  .
  (export_statement declaration: (class_declaration name: (_) @name) @definition.class)
  (#select-adjacent! @doc @definition.class))
(import_statement source: (string) @import.source) @import
(import_statement (import_clause (identifier) @import.name)) @import
(import_statement (import_clause (namespace_import (identifier) @import.name))) @import
(import_statement
  (import_clause (named_imports [
    (import_specifier alias: (identifier) @import.name)
    (import_specifier name: (identifier) @import.name !alias)]))) @import
; Re-exports (`export * from`, `export { a, b as c } from`, `export * as ns from`):
; the names a barrel file exports from another module. No names: all of them.
(export_statement source: (string) @import.source) @import.reexport
; Without a source, `export { a, b as c }`: names of the module's own (exported_aliases).
; `default` there is a word in the grammar of JavaScript and a name in that of TypeScript: `_`.
(export_statement
  (export_clause [
    (export_specifier alias: _ @import.name)
    (export_specifier name: _ @import.name !alias)])) @import.reexport
; `export default till`, `export default class Till {}`: what the module calls its default.
(export_statement "default" @import.name value: (identifier)) @import.reexport
(export_statement "default" @import.name declaration: (_ name: (_))) @import.reexport
; `export default new Till()`, `module.exports = new kit.Till()`: what is made there has no name.
(export_statement "default" @import.name
  value: (new_expression constructor: [(identifier) (member_expression)])) @import.reexport
((assignment_expression
  left: (member_expression property: (property_identifier) @import.name) @_exports
  right: (new_expression constructor: [(identifier) (member_expression)])) @import.reexport
  (#eq? @_exports "module.exports"))
(export_statement
  (namespace_export "as" . _ @import.name) source: (_)) @import.reexport
; `const`, `let` and `var` alike; where each holds is import_scopes.cpp's.
([(lexical_declaration
   (variable_declarator
     name: (identifier) @import.name
     value: (call_expression
       function: (identifier) @_req
       arguments: (arguments . (comment)* . [(string) @import.source (template_string . (string_fragment) @import.source .)]))))
  (variable_declaration
   (variable_declarator
     name: (identifier) @import.name
     value: (call_expression
       function: (identifier) @_req
       arguments: (arguments . (comment)* . [(string) @import.source (template_string . (string_fragment) @import.source .)]))))] @import
  (#eq? @_req "require") (#is-not? local @_req))
(assignment_expression left: (identifier) @name) @reference.write
; `count = 2` with a parameter or local `count` around it writes that, not an outer `count`.
(assignment_expression left: (identifier) @reference.local)
; `({ count } = all)`, `({ count: n } = all)`, `[count] = all` write what there is, too.
(assignment_expression left: (object_pattern [
  (shorthand_property_identifier_pattern) @name @reference.write @reference.local
  (object_assignment_pattern
    left: (shorthand_property_identifier_pattern) @name @reference.write @reference.local)
  (pair_pattern value: (identifier) @name @reference.write @reference.local)
  (rest_pattern (identifier) @name @reference.write @reference.local)]))
(assignment_expression left: (array_pattern [
  (identifier) @name @reference.write @reference.local
  (assignment_pattern left: (identifier) @name @reference.write @reference.local)
  (rest_pattern (identifier) @name @reference.write @reference.local)]))
; `const { load } = deps`, `({ base: { url }, load = none }: Deps)`: a key is a member of what is
; taken apart, whose type Tier 3 says. Of a module it says none: the name is the import's.
(object_pattern [
  (shorthand_property_identifier_pattern) @name
  (object_assignment_pattern left: (shorthand_property_identifier_pattern) @name)
  (pair_pattern key: (property_identifier) @name)]) @reference.read.key
; `const real: Deps = { load, size: 1 }`: and of what the object is written for.
(pair key: (property_identifier) @name) @reference.write.key
(shorthand_property_identifier) @name @reference.write.key
; A bare name that no parameter or local of a function declares.
([(identifier) (shorthand_property_identifier)] @name @reference.read @reference.local)

; Constants of a module: `const` at its top level, exported or not. Functions
; are functions (tags.scm). What starts at `(program ...)` is run apart from the rest, and only as
; deep as it reaches (parse/rooted_patterns.hpp).
(program [
  (lexical_declaration "const" (variable_declarator name: (identifier) @name value: [
    (string) (template_string) (number) (true) (false) (null) (regex) (object) (array)
    (identifier) (undefined) (member_expression) (subscript_expression) (new_expression)
    (binary_expression) (unary_expression) (ternary_expression) (await_expression)
    (parenthesized_expression) (call_expression)]) @definition.constant)
  (export_statement (lexical_declaration "const" (variable_declarator name: (identifier) @name value: [
    (string) (template_string) (number) (true) (false) (null) (regex) (object) (array)
    (identifier) (undefined) (member_expression) (subscript_expression) (new_expression)
    (binary_expression) (unary_expression) (ternary_expression) (await_expression)
    (parenthesized_expression) (call_expression)]) @definition.constant))])
; What `require("./api")` gives is an import, by the pattern above, and no constant or variable of the
; file. What `require(path)` gives is one, and in a TypeScript namespace it is both: `N.fs`.
((program [
  (lexical_declaration (variable_declarator name: (identifier)
    value: (call_expression function: (identifier) @_req arguments: (arguments . (comment)* . [(string) (template_string . (string_fragment) .)]))) @definition.skip)
  (variable_declaration (variable_declarator name: (identifier)
    value: (call_expression function: (identifier) @_req arguments: (arguments . (comment)* . [(string) (template_string . (string_fragment) .)]))) @definition.skip)
  (export_statement (lexical_declaration (variable_declarator name: (identifier)
    value: (call_expression function: (identifier) @_req arguments: (arguments . (comment)* . [(string) (template_string . (string_fragment) .)]))) @definition.skip))
  (export_statement (variable_declaration (variable_declarator name: (identifier)
    value: (call_expression function: (identifier) @_req arguments: (arguments . (comment)* . [(string) (template_string . (string_fragment) .)]))) @definition.skip))])
  (#eq? @_req "require") (#is-not? local @_req))

; `const Square = class extends Shape { ... }` declares a class.
(program [
  (lexical_declaration "const" (variable_declarator name: (identifier) @name
    value: (class)) @definition.class)
  (export_statement (lexical_declaration "const" (variable_declarator name: (identifier) @name
    value: (class)) @definition.class))])
; `module.exports = { load() {}, save: () => {} }`: the module's functions, imported by
; name; those of any other object are methods, reached through it.
((assignment_expression
  left: (member_expression) @_exports
  right: (object [
    (method_definition name: (property_identifier) @name)
    (pair
      key: (property_identifier) @name
      value: [(arrow_function) (function_expression) (generator_function)])] @definition.function))
  (#eq? @_exports "module.exports"))
; `this.#run()`: a private member keeps its `#`.
(method_definition name: (private_property_identifier) @name) @definition.method
(call_expression function: (member_expression
  property: (private_property_identifier) @name)) @reference.call
; `super(1)`: a constructor of the base.
(call_expression function: (super) @name) @reference.call

(decorator (identifier) @name) @reference.decorate
(decorator (call_expression function: (identifier) @name)) @reference.decorate
(call_expression
  function: (identifier) @_f (#any-of? @_f "describe" "suite" "context")
  arguments: (arguments . (string) @name)) @test.suite
(call_expression
  function: (identifier) @_f (#any-of? @_f "it" "test" "specify")
  arguments: (arguments . (string) @name)) @test
(call_expression
  function: (member_expression
    object: (identifier) @_f (#any-of? @_f "describe" "suite" "context")
    property: (property_identifier) @_m (#any-of? @_m "only" "skip" "concurrent" "sequential"))
  arguments: (arguments . (string) @name)) @test.suite
(call_expression
  function: (member_expression
    object: (identifier) @_f (#any-of? @_f "it" "test" "specify")
    property: (property_identifier) @_m (#any-of? @_m "only" "skip" "concurrent" "todo" "failing"))
  arguments: (arguments . (string) @name)) @test
(call_expression
  function: (member_expression
    object: (identifier) @_d (#eq? @_d "Deno")
    property: (property_identifier) @_t (#eq? @_t "test"))
  arguments: (arguments . (string) @name)) @test

; Environment variables: process.env.X, process.env["X"], Deno.env.get("X").
(member_expression
  object: (member_expression
    object: (identifier) @_p (#eq? @_p "process")
    property: (property_identifier) @_e (#eq? @_e "env"))
  property: (property_identifier) @literal.env_var)
(subscript_expression
  object: (member_expression
    object: (identifier) @_p (#eq? @_p "process")
    property: (property_identifier) @_e (#eq? @_e "env"))
  index: (string (string_fragment) @literal.env_var))
(call_expression
  function: (member_expression
    object: (member_expression
      object: (identifier) @_d (#eq? @_d "Deno")
      property: (property_identifier) @_e (#eq? @_e "env"))
    property: (property_identifier) @_g (#eq? @_g "get"))
  arguments: (arguments . (string (string_fragment) @literal.env_var)))

; SQL table names: knex("users"), supabase.from("users"), TypeORM @Entity("users").
(call_expression
  function: (identifier) @_k (#eq? @_k "knex")
  arguments: (arguments . (string (string_fragment) @literal.sql_table)))
(call_expression
  function: (member_expression
    object: (identifier) @_s (#eq? @_s "supabase")
    property: (property_identifier) @_f (#eq? @_f "from"))
  arguments: (arguments . (string (string_fragment) @literal.sql_table)))
(decorator
  (call_expression
    function: (identifier) @_e (#eq? @_e "Entity")
    arguments: (arguments . (string (string_fragment) @literal.sql_table))))
; Variables of a module: `let` and `var` at its top level, with a value that is
; no function (tags.scm has those) or with none.
(program [
  (lexical_declaration "let" (variable_declarator name: (identifier) @name value: [
    (string) (template_string) (number) (true) (false) (null) (regex) (object) (array)
    (identifier) (undefined) (member_expression) (subscript_expression) (new_expression)
    (binary_expression) (unary_expression) (ternary_expression) (await_expression)
    (parenthesized_expression) (call_expression)]) @definition.variable)
  (lexical_declaration "let" (variable_declarator name: (identifier) @name !value) @definition.variable)
  (variable_declaration (variable_declarator name: (identifier) @name value: [
    (string) (template_string) (number) (true) (false) (null) (regex) (object) (array)
    (identifier) (undefined) (member_expression) (subscript_expression) (new_expression)
    (binary_expression) (unary_expression) (ternary_expression) (await_expression)
    (parenthesized_expression) (call_expression)]) @definition.variable)
  (variable_declaration (variable_declarator name: (identifier) @name !value) @definition.variable)
  (export_statement (lexical_declaration "let" (variable_declarator name: (identifier) @name value: [
    (string) (template_string) (number) (true) (false) (null) (regex) (object) (array)
    (identifier) (undefined) (member_expression) (subscript_expression) (new_expression)
    (binary_expression) (unary_expression) (ternary_expression) (await_expression)
    (parenthesized_expression) (call_expression)]) @definition.variable))
  (export_statement (lexical_declaration "let" (variable_declarator name: (identifier) @name !value) @definition.variable))
  (export_statement (variable_declaration (variable_declarator name: (identifier) @name value: [
    (string) (template_string) (number) (true) (false) (null) (regex) (object) (array)
    (identifier) (undefined) (member_expression) (subscript_expression) (new_expression)
    (binary_expression) (unary_expression) (ternary_expression) (await_expression)
    (parenthesized_expression) (call_expression)]) @definition.variable))
  (export_statement (variable_declaration (variable_declarator name: (identifier) @name !value) @definition.variable))])
; `const { a, b: c, ...rest } = load()`, `const [x, ...ys] = pair` at the top
; level: each name it binds. Those of `require("./api")` and `await import("./api")` are imports
; instead, by the patterns below that take them as that and no others (`@definition.skip`): not of
; `require(path)`, `import(`./${name}`)` or `require("path").posix`. The value stands after the
; names: no pattern goes through the names and waits for it.
((program [
  (lexical_declaration "const" (variable_declarator
    name: [
      (object_pattern [
        (shorthand_property_identifier_pattern) @name
        (pair_pattern value: (identifier) @name)
        (rest_pattern (identifier) @name)])
      (array_pattern [(identifier) @name (rest_pattern (identifier) @name)])]) @definition.constant)
  (export_statement (lexical_declaration "const" (variable_declarator
    name: [
      (object_pattern [
        (shorthand_property_identifier_pattern) @name
        (pair_pattern value: (identifier) @name)
        (rest_pattern (identifier) @name)])
      (array_pattern [(identifier) @name (rest_pattern (identifier) @name)])]) @definition.constant))])
  (#has-field? @definition.constant value))
((program [
  (lexical_declaration (variable_declarator
    name: [
      (object_pattern [
        (shorthand_property_identifier_pattern) @name
        (pair_pattern value: (identifier) @name)
        (rest_pattern (identifier) @name)])
      (array_pattern [(identifier) @name (rest_pattern (identifier) @name)])]) @definition.variable)
  (export_statement (lexical_declaration (variable_declarator
    name: [
      (object_pattern [
        (shorthand_property_identifier_pattern) @name
        (pair_pattern value: (identifier) @name)
        (rest_pattern (identifier) @name)])
      (array_pattern [(identifier) @name (rest_pattern (identifier) @name)])]) @definition.variable))])
  (#has-field? @definition.variable value))
([(lexical_declaration
   (variable_declarator
     name: (object_pattern)
     value: (call_expression
       function: (identifier) @_req
       arguments: (arguments . (comment)* . [(string) @import.source (template_string . (string_fragment) @import.source .)]))) @import.part @definition.skip)
  (variable_declaration
   (variable_declarator
     name: (object_pattern)
     value: (call_expression
       function: (identifier) @_req
       arguments: (arguments . (comment)* . [(string) @import.source (template_string . (string_fragment) @import.source .)]))) @import.part @definition.skip)] @import
  (#eq? @_req "require") (#is-not? local @_req))
(variable_declarator name: (object_pattern [
  (shorthand_property_identifier_pattern) @import.name
  (pair_pattern value: (identifier) @import.name)])) @import.part
; `const { load } = await import("./api")`; what `const api = await ...` holds, Tier 3 says.
([(lexical_declaration
   (variable_declarator
     name: (object_pattern)
     value: (await_expression (call_expression
       function: (import)
       arguments: (arguments . (comment)* . [(string) @import.source (template_string . (string_fragment) @import.source .)])))) @import.part @definition.skip)
  (variable_declaration
   (variable_declarator
     name: (object_pattern)
     value: (await_expression (call_expression
       function: (import)
       arguments: (arguments . (comment)* . [(string) @import.source (template_string . (string_fragment) @import.source .)])))) @import.part @definition.skip)] @import)
; `import("./lazy")`: the module is loaded when the call runs.
(call_expression function: (import) arguments: (arguments . (comment)* . [(string) @import.source (template_string . (string_fragment) @import.source .)])) @import
; `require("./till")(1)`, `app.use(require("./till"))`, and `require("./till");`, which runs the
; module: it has no name here. A declarator's is above, but for one of `module.require`.
((call_expression
  function: (identifier) @_req
  arguments: (arguments . (comment)* . [(string) @import.source (template_string . (string_fragment) @import.source .)])) @import
  (#eq? @_req "require") (#is-not? local @_req)
  (#not-has-parent? @import variable_declarator))
; `const [a, b] = require("./pair")`: they are what the module's value has first and second, no names
; that it exports.
((variable_declarator name: (array_pattern) value: (call_expression
  function: (identifier) @_req
  arguments: (arguments . (comment)* . [(string) @import.source (template_string . (string_fragment) @import.source .)])) @import)
  (#eq? @_req "require") (#is-not? local @_req))
((call_expression
  function: (member_expression
    object: (identifier) @_module
    property: (property_identifier) @_req)
  arguments: (arguments . (comment)* . [(string) @import.source (template_string . (string_fragment) @import.source .)])) @import
  (#eq? @_module "module") (#is-not? local @_module) (#eq? @_req "require"))

; Routes. Express, Koa, Fastify, Hono: app.get("/users/:id", auth, show), on
; what is called an app or a router, or on what this block makes one
; (`const api = express.Router()`); router.route("/x").get(h).post(h), six
; links at most; an app.use("/api", router) of this file goes before the
; router's paths. What a call returns (`wrap(show)`) serves no named function.
(call_expression
  function: (member_expression
    object: [
      (identifier) @route.on
      (member_expression property: (property_identifier) @route.on)
    ]
      (#match? @route.on "([aA]pp|[rR]outer|[rR]outes?|server|fastify)$")
    property: (property_identifier) @route.method (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "del" "all"))
  arguments: (arguments
    . (comment)* . (string . (string_fragment) @route.path (#match? @route.path "^/"))
    [
      (identifier) @route.handler
      (member_expression property: (property_identifier) @route.handler)
      (arrow_function)
      (function_expression)
      (call_expression)
      (array) ; `[auth, show]`: its names are the handlers (below)
    ]) @definition.route
  (#set! route.text "~app|~App|~outer|~route|~routes|~Route|~Routes|~server|~fastify .get('/ .get(\"/ .post('/ .post(\"/ .put('/ .put(\"/ .patch('/ .patch(\"/ .delete('/ .delete(\"/ .head('/ .head(\"/ .options('/ .options(\"/ .del('/ .del(\"/ .all('/ .all(\"/"))
; A router by what makes it, whatever its name: the routes of its block after it.
((_
  [
  (lexical_declaration (variable_declarator
    name: (identifier) @route.router
    value: [
      (call_expression function: [(identifier) @_f (member_expression property: (property_identifier) @_f)])
      (new_expression constructor: [(identifier) @_f (member_expression property: (property_identifier) @_f)])
    ]))
  (variable_declaration (variable_declarator
    name: (identifier) @route.router
    value: [
      (call_expression function: [(identifier) @_f (member_expression property: (property_identifier) @_f)])
      (new_expression constructor: [(identifier) @_f (member_expression property: (property_identifier) @_f)])
    ]))
  ]) @route.block
  (#any-of? @_f "Router" "express" "fastify" "Fastify" "Hono" "Koa" "Elysia"))
((_
  (expression_statement (call_expression
    function: (member_expression
      object: (identifier) @route.on
      property: (property_identifier) @route.method (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "del" "all"))
    arguments: (arguments
      . (comment)* . (string . (string_fragment) @route.path (#match? @route.path "^/"))
      [
        (identifier) @route.handler
        (member_expression property: (property_identifier) @route.handler)
        (arrow_function)
        (function_expression)
        (call_expression)
        (array)
      ]) @definition.route))) @route.block
  (#set! route.text "Router|express|fastify|Fastify|Hono|Koa|Elysia ("))
(call_expression
  function: (member_expression
    object: (call_expression
      function: (member_expression
        object: [(identifier) (member_expression)] @route.on
        property: (property_identifier) @_route (#eq? @_route "route"))
      arguments: (arguments . (comment)* . (string . (string_fragment) @route.path (#match? @route.path "^/"))))
    property: (property_identifier) @route.method (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "del" "all"))
  arguments: (arguments
    [
      (identifier) @route.handler
      (member_expression property: (property_identifier) @route.handler)
      (arrow_function)
      (function_expression)
      (call_expression)
      (array) ; `[auth, show]`: its names are the handlers (below)
    ]) @definition.route
  (#set! route.text "route ('/ (\"/"))
(call_expression
  function: (member_expression
    object: (call_expression function: (member_expression object: (call_expression
      function: (member_expression
        object: [(identifier) (member_expression)] @route.on
        property: (property_identifier) @_route (#eq? @_route "route"))
      arguments: (arguments . (comment)* . (string . (string_fragment) @route.path (#match? @route.path "^/"))))))
    property: (property_identifier) @route.method (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "del" "all"))
  arguments: (arguments
    [
      (identifier) @route.handler
      (member_expression property: (property_identifier) @route.handler)
      (arrow_function)
      (function_expression)
      (call_expression)
      (array) ; `[auth, show]`: its names are the handlers (below)
    ]) @definition.route
  (#set! route.text "route ('/ (\"/"))
(call_expression
  function: (member_expression
    object: (call_expression function: (member_expression object: (call_expression function: (member_expression object: (call_expression
      function: (member_expression
        object: [(identifier) (member_expression)] @route.on
        property: (property_identifier) @_route (#eq? @_route "route"))
      arguments: (arguments . (comment)* . (string . (string_fragment) @route.path (#match? @route.path "^/"))))))))
    property: (property_identifier) @route.method (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "del" "all"))
  arguments: (arguments
    [
      (identifier) @route.handler
      (member_expression property: (property_identifier) @route.handler)
      (arrow_function)
      (function_expression)
      (call_expression)
      (array) ; `[auth, show]`: its names are the handlers (below)
    ]) @definition.route
  (#set! route.text "route ('/ (\"/"))
(call_expression
  function: (member_expression
    object: (call_expression function: (member_expression object: (call_expression function: (member_expression object: (call_expression function: (member_expression object: (call_expression
      function: (member_expression
        object: [(identifier) (member_expression)] @route.on
        property: (property_identifier) @_route (#eq? @_route "route"))
      arguments: (arguments . (comment)* . (string . (string_fragment) @route.path (#match? @route.path "^/"))))))))))
    property: (property_identifier) @route.method (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "del" "all"))
  arguments: (arguments
    [
      (identifier) @route.handler
      (member_expression property: (property_identifier) @route.handler)
      (arrow_function)
      (function_expression)
      (call_expression)
      (array) ; `[auth, show]`: its names are the handlers (below)
    ]) @definition.route
  (#set! route.text "route ('/ (\"/"))
(call_expression
  function: (member_expression
    object: (call_expression function: (member_expression object: (call_expression function: (member_expression object: (call_expression function: (member_expression object: (call_expression function: (member_expression object: (call_expression
      function: (member_expression
        object: [(identifier) (member_expression)] @route.on
        property: (property_identifier) @_route (#eq? @_route "route"))
      arguments: (arguments . (comment)* . (string . (string_fragment) @route.path (#match? @route.path "^/"))))))))))))
    property: (property_identifier) @route.method (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "del" "all"))
  arguments: (arguments
    [
      (identifier) @route.handler
      (member_expression property: (property_identifier) @route.handler)
      (arrow_function)
      (function_expression)
      (call_expression)
      (array) ; `[auth, show]`: its names are the handlers (below)
    ]) @definition.route
  (#set! route.text "route ('/ (\"/"))
(call_expression
  function: (member_expression
    object: (call_expression function: (member_expression object: (call_expression function: (member_expression object: (call_expression function: (member_expression object: (call_expression function: (member_expression object: (call_expression function: (member_expression object: (call_expression
      function: (member_expression
        object: [(identifier) (member_expression)] @route.on
        property: (property_identifier) @_route (#eq? @_route "route"))
      arguments: (arguments . (comment)* . (string . (string_fragment) @route.path (#match? @route.path "^/"))))))))))))))
    property: (property_identifier) @route.method (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "del" "all"))
  arguments: (arguments
    [
      (identifier) @route.handler
      (member_expression property: (property_identifier) @route.handler)
      (arrow_function)
      (function_expression)
      (call_expression)
      (array) ; `[auth, show]`: its names are the handlers (below)
    ]) @definition.route
  (#set! route.text "route ('/ (\"/"))
(call_expression
  function: (member_expression
    object: [(identifier) (member_expression)] @route.on
    property: (property_identifier) @_use (#eq? @_use "use"))
  arguments: (arguments
    . (comment)* . (string . (string_fragment) @route.path (#match? @route.path "^/"))
    (identifier) @route.mounts .)) @route.prefix
; app.get('/x', [auth, show]): Express runs an array's functions in order.
(call_expression
  function: (member_expression
    property: (property_identifier) @_m (#any-of? @_m "get" "post" "put" "patch" "delete" "head" "options" "del" "all"))
  arguments: (arguments
    (array [
      (identifier) @route.handler
      (member_expression property: (property_identifier) @route.handler)
    ])) @route.part)

; `new shop.Till()`, as `new Till()` (tags.scm).
(new_expression constructor: (member_expression
  property: [(property_identifier) (private_property_identifier)] @name)) @reference.class

; Property reads: `order.total`, `this.#total`, `order?.total`, and writes:
; `order.total = 1`. A call of the name is the more specific reference.
(member_expression property: [(property_identifier) (private_property_identifier)] @name) @reference.read
(assignment_expression
  left: (member_expression
    property: [(property_identifier) (private_property_identifier)] @name)) @reference.write
(augmented_assignment_expression
  left: (member_expression
    property: [(property_identifier) (private_property_identifier)] @name)) @reference.write
; `[box.total] = all`, `({ sum: box.total } = all)`, `for (box.total of all)`.
(array_pattern (member_expression
  property: [(property_identifier) (private_property_identifier)] @name)) @reference.write
(pair_pattern value: (member_expression
  property: [(property_identifier) (private_property_identifier)] @name)) @reference.write
(for_in_statement left: (member_expression
  property: [(property_identifier) (private_property_identifier)] @name)) @reference.write

; `"" + till` and `JSON.stringify(till)` run these.
((method_definition name: (property_identifier) @definition.implicit)
  (#any-of? @definition.implicit "toString" "valueOf" "toJSON"))

; TypeScript only (plugins/typescript, plugins/tsx).
; `import data = require("./data.json")`.
(import_statement
  (import_require_clause (identifier) @import.name source: (string) @import.source)) @import
; Enum members, and the properties a constructor's parameters declare:
; `constructor(private readonly repo: Repo, public kind: Kind)`.
(enum_body name: (property_identifier) @name @definition.enum_member)
(enum_body (enum_assignment name: (property_identifier) @name) @definition.enum_member)
(required_parameter (accessibility_modifier) pattern: (identifier) @name) @definition.field.member
(required_parameter "readonly" pattern: (identifier) @name) @definition.field.member
(optional_parameter (accessibility_modifier) pattern: (identifier) @name) @definition.field.member
(optional_parameter "readonly" pattern: (identifier) @name) @definition.field.member
; What a namespace declares that is no function: `export const PI = 3.14`, `const NAME: string`.
(internal_module
  body: (statement_block [
    (lexical_declaration "const" (variable_declarator name: (identifier) @name value: [
      (string) (template_string) (number) (true) (false) (null) (regex) (object) (array)
      (identifier) (undefined) (member_expression) (subscript_expression) (new_expression)
      (binary_expression) (unary_expression) (ternary_expression) (await_expression)
      (parenthesized_expression) (call_expression) (as_expression) (satisfies_expression)
      (non_null_expression)]) @definition.constant)
    (lexical_declaration "const" (variable_declarator name: (identifier) @name !value) @definition.constant)
    (export_statement (lexical_declaration "const" (variable_declarator name: (identifier) @name value: [
      (string) (template_string) (number) (true) (false) (null) (regex) (object) (array)
      (identifier) (undefined) (member_expression) (subscript_expression) (new_expression)
      (binary_expression) (unary_expression) (ternary_expression) (await_expression)
      (parenthesized_expression) (call_expression) (as_expression) (satisfies_expression)
      (non_null_expression)]) @definition.constant))
    (export_statement (lexical_declaration "const" (variable_declarator name: (identifier) @name !value) @definition.constant))]))
(internal_module
  body: (statement_block [
    (lexical_declaration "let" (variable_declarator name: (identifier) @name value: [
      (string) (template_string) (number) (true) (false) (null) (regex) (object) (array)
      (identifier) (undefined) (member_expression) (subscript_expression) (new_expression)
      (binary_expression) (unary_expression) (ternary_expression) (await_expression)
      (parenthesized_expression) (call_expression) (as_expression) (satisfies_expression)
      (non_null_expression)]) @definition.variable)
    (lexical_declaration "let" (variable_declarator name: (identifier) @name !value) @definition.variable)
    (variable_declaration (variable_declarator name: (identifier) @name value: [
      (string) (template_string) (number) (true) (false) (null) (regex) (object) (array)
      (identifier) (undefined) (member_expression) (subscript_expression) (new_expression)
      (binary_expression) (unary_expression) (ternary_expression) (await_expression)
      (parenthesized_expression) (call_expression) (as_expression) (satisfies_expression)
      (non_null_expression)]) @definition.variable)
    (variable_declaration (variable_declarator name: (identifier) @name !value) @definition.variable)
    (export_statement (lexical_declaration "let" (variable_declarator name: (identifier) @name value: [
      (string) (template_string) (number) (true) (false) (null) (regex) (object) (array)
      (identifier) (undefined) (member_expression) (subscript_expression) (new_expression)
      (binary_expression) (unary_expression) (ternary_expression) (await_expression)
      (parenthesized_expression) (call_expression) (as_expression) (satisfies_expression)
      (non_null_expression)]) @definition.variable))
    (export_statement (lexical_declaration "let" (variable_declarator name: (identifier) @name !value) @definition.variable))
    (export_statement (variable_declaration (variable_declarator name: (identifier) @name value: [
      (string) (template_string) (number) (true) (false) (null) (regex) (object) (array)
      (identifier) (undefined) (member_expression) (subscript_expression) (new_expression)
      (binary_expression) (unary_expression) (ternary_expression) (await_expression)
      (parenthesized_expression) (call_expression) (as_expression) (satisfies_expression)
      (non_null_expression)]) @definition.variable))
    (export_statement (variable_declaration (variable_declarator name: (identifier) @name !value) @definition.variable))]))
; `declare module "db" { export const repo: Repo; }`: a file cannot say what they hold.
(module name: (string)
  body: (statement_block [
    (lexical_declaration "const" (variable_declarator name: (identifier) @name) @definition.constant)
    (export_statement (lexical_declaration "const" (variable_declarator name: (identifier) @name) @definition.constant))]))
(module name: (string)
  body: (statement_block [
    (lexical_declaration "let" (variable_declarator name: (identifier) @name) @definition.variable)
    (variable_declaration (variable_declarator name: (identifier) @name) @definition.variable)
    (export_statement (lexical_declaration "let" (variable_declarator name: (identifier) @name) @definition.variable))
    (export_statement (variable_declaration (variable_declarator name: (identifier) @name) @definition.variable))]))
(import_alias . (identifier) @import.name . [(identifier) (nested_identifier)] @import.source) @import
((comment)* @doc
  .
  (export_statement declaration: (abstract_class_declaration name: (_) @name) @definition.class)
  (#select-adjacent! @doc @definition.class))
; A base another module has (`extends api.Base`) is found through the import.
(class_heritage (extends_clause value: [
  (identifier) @name
  (member_expression property: (property_identifier) @name)])) @reference.inherit
(class_heritage (implements_clause [
  (type_identifier) @name
  (nested_type_identifier name: (type_identifier) @name)
  (generic_type name: [
    (type_identifier) @name
    (nested_type_identifier name: (type_identifier) @name)])])) @reference.inherit
((extends_type_clause [
  (type_identifier) @name
  (nested_type_identifier name: (type_identifier) @name)
  (generic_type name: [
    (type_identifier) @name
    (nested_type_identifier name: (type_identifier) @name)])]) @reference.inherit
  (#not-any-of? @name "NonNullable" "Omit" "Partial" "Pick" "Readonly" "Required"))
; `type Both = Named & Timed & { at: Date }`, `type Fake = Partial<Deps>`, `extends Omit<Deps, "at">`:
; the members of what it is made of are its own. Any other type worked out of one is not read.
; The grammar nests an intersection to the left, two at a time: the last eight of one are read.
((type_alias_declaration value: [
  (type_identifier) @name
  (nested_type_identifier name: (type_identifier) @name)
  (generic_type name: [
    (type_identifier) @name
    (nested_type_identifier name: (type_identifier) @name)])
  (intersection_type [
    (type_identifier) @name
    (nested_type_identifier name: (type_identifier) @name)
    (generic_type name: [
      (type_identifier) @name
      (nested_type_identifier name: (type_identifier) @name)])
    (intersection_type [
      (type_identifier) @name
      (nested_type_identifier name: (type_identifier) @name)
      (generic_type name: [
        (type_identifier) @name
        (nested_type_identifier name: (type_identifier) @name)])
      (intersection_type [
        (type_identifier) @name
        (nested_type_identifier name: (type_identifier) @name)
        (generic_type name: [
          (type_identifier) @name
          (nested_type_identifier name: (type_identifier) @name)])
        (intersection_type [
          (type_identifier) @name
          (nested_type_identifier name: (type_identifier) @name)
          (generic_type name: [
            (type_identifier) @name
            (nested_type_identifier name: (type_identifier) @name)])
          (intersection_type [
            (type_identifier) @name
            (nested_type_identifier name: (type_identifier) @name)
            (generic_type name: [
              (type_identifier) @name
              (nested_type_identifier name: (type_identifier) @name)])
            (intersection_type [
              (type_identifier) @name
              (nested_type_identifier name: (type_identifier) @name)
              (generic_type name: [
                (type_identifier) @name
                (nested_type_identifier name: (type_identifier) @name)])
              (intersection_type [
                (type_identifier) @name
                (nested_type_identifier name: (type_identifier) @name)
                (generic_type name: [
                  (type_identifier) @name
                  (nested_type_identifier name: (type_identifier) @name)])])])])])])])])]) @reference.inherit
  (#not-any-of? @name "Awaited" "Exclude" "Extract" "InstanceType" "NoInfer" "NonNullable" "Omit" "Partial" "Pick" "Readonly" "Required" "Record" "ReturnType"))
((type_alias_declaration value: [
  (generic_type name: (type_identifier) @_same type_arguments: (type_arguments . [
    (type_identifier) @name
    (nested_type_identifier name: (type_identifier) @name)
    (generic_type name: (type_identifier) @name)]))
  (intersection_type [
    (generic_type name: (type_identifier) @_same type_arguments: (type_arguments . [
      (type_identifier) @name
      (nested_type_identifier name: (type_identifier) @name)
      (generic_type name: (type_identifier) @name)]))
    (intersection_type [
      (generic_type name: (type_identifier) @_same type_arguments: (type_arguments . [
        (type_identifier) @name
        (nested_type_identifier name: (type_identifier) @name)
        (generic_type name: (type_identifier) @name)]))
      (intersection_type [
        (generic_type name: (type_identifier) @_same type_arguments: (type_arguments . [
          (type_identifier) @name
          (nested_type_identifier name: (type_identifier) @name)
          (generic_type name: (type_identifier) @name)]))
        (intersection_type [
          (generic_type name: (type_identifier) @_same type_arguments: (type_arguments . [
            (type_identifier) @name
            (nested_type_identifier name: (type_identifier) @name)
            (generic_type name: (type_identifier) @name)]))
          (intersection_type [
            (generic_type name: (type_identifier) @_same type_arguments: (type_arguments . [
              (type_identifier) @name
              (nested_type_identifier name: (type_identifier) @name)
              (generic_type name: (type_identifier) @name)]))
            (intersection_type [
              (generic_type name: (type_identifier) @_same type_arguments: (type_arguments . [
                (type_identifier) @name
                (nested_type_identifier name: (type_identifier) @name)
                (generic_type name: (type_identifier) @name)]))
              (intersection_type [
                (generic_type name: (type_identifier) @_same type_arguments: (type_arguments . [
                  (type_identifier) @name
                  (nested_type_identifier name: (type_identifier) @name)
                  (generic_type name: (type_identifier) @name)]))])])])])])])])]) @reference.inherit
  (#any-of? @_same "NonNullable" "Omit" "Partial" "Pick" "Readonly" "Required")
  (#not-any-of? @name "Awaited" "Exclude" "Extract" "InstanceType" "NoInfer" "NonNullable" "Omit" "Partial" "Pick" "Readonly" "Required" "Record" "ReturnType"))
((extends_type_clause (generic_type name: (type_identifier) @_same type_arguments: (type_arguments . [
  (type_identifier) @name
  (nested_type_identifier name: (type_identifier) @name)
  (generic_type name: (type_identifier) @name)]))) @reference.inherit
  (#any-of? @_same "NonNullable" "Omit" "Partial" "Pick" "Readonly" "Required")
  (#not-any-of? @name "Awaited" "Exclude" "Extract" "InstanceType" "NoInfer" "NonNullable" "Omit" "Partial" "Pick" "Readonly" "Required" "Record" "ReturnType"))
(type_alias_declaration name: (type_identifier) @name) @definition.type
(enum_declaration name: (identifier) @name) @definition.enum
(program [
  (lexical_declaration "const" (variable_declarator name: (identifier) @name value: [
    (as_expression) (satisfies_expression) (non_null_expression)]) @definition.constant)
  (export_statement (lexical_declaration "const" (variable_declarator name: (identifier) @name value: [
    (as_expression) (satisfies_expression) (non_null_expression)]) @definition.constant))])
(program [
  (lexical_declaration "let" (variable_declarator name: (identifier) @name value: [
    (as_expression) (satisfies_expression) (non_null_expression)]) @definition.variable)
  (variable_declaration (variable_declarator name: (identifier) @name value: [
    (as_expression) (satisfies_expression) (non_null_expression)]) @definition.variable)
  (export_statement (lexical_declaration "let" (variable_declarator name: (identifier) @name value: [
    (as_expression) (satisfies_expression) (non_null_expression)]) @definition.variable))
  (export_statement (variable_declaration (variable_declarator name: (identifier) @name value: [
    (as_expression) (satisfies_expression) (non_null_expression)]) @definition.variable))])
(public_field_definition
  name: [(property_identifier) (private_property_identifier)] @name) @definition.field
; `static readonly LIMIT = 8`: one value, the class's.
(public_field_definition
  "static" "readonly"
  name: [(property_identifier) (private_property_identifier)] @name) @definition.constant
(property_signature name: (property_identifier) @name) @definition.field
; Every use of a type: an annotation, a type argument, a union member, `as T`. `x: ns.Store` names
; `Store`, of the receiver `ns`, as `ns.Store[]` does.
(type_identifier) @name @reference.type
(internal_module name: (identifier) @name) @definition.module
; `declare module "bun" { }`: what an import takes from "bun", in as many files as say so.
(module name: (string (string_fragment) @name)) @definition.module
; `declare global { ... }`: every file sees these names without an import.
(ambient_declaration "global" (statement_block) @scope.global)
(ambient_declaration "global" (statement_block
  (lexical_declaration "const" (variable_declarator name: (identifier) @name) @definition.constant)))
(ambient_declaration "global" (statement_block [
  (lexical_declaration (variable_declarator name: (identifier) @name) @definition.variable)
  (variable_declaration (variable_declarator name: (identifier) @name) @definition.variable)]))
; `declare const NAME: string`, which another tool puts there, and what a `.d.ts` says of its file:
; `export const repo: Repo;`, `export declare let open: Repo;`.
(program [
  (lexical_declaration "const" (variable_declarator name: (identifier) @name !value) @definition.constant)
  (ambient_declaration . "declare" . (lexical_declaration "const" (variable_declarator name: (identifier) @name) @definition.constant))
  (export_statement (lexical_declaration "const" (variable_declarator name: (identifier) @name !value) @definition.constant))
  (export_statement (ambient_declaration . "declare" . (lexical_declaration "const" (variable_declarator name: (identifier) @name) @definition.constant)))])
(program [
  (ambient_declaration . "declare" . (lexical_declaration "let" (variable_declarator name: (identifier) @name) @definition.variable))
  (ambient_declaration . "declare" . (variable_declaration (variable_declarator name: (identifier) @name) @definition.variable))
  (export_statement (ambient_declaration . "declare" . (lexical_declaration "let" (variable_declarator name: (identifier) @name) @definition.variable)))
  (export_statement (ambient_declaration . "declare" . (variable_declaration (variable_declarator name: (identifier) @name) @definition.variable)))])

; A local of the name is what is called, not a function elsewhere.
[
  (call_expression function: (identifier) @reference.local)
  (new_expression constructor: (identifier) @reference.local)
]

; NestJS: @Get(":id") on a method, @Controller("users") on its class.
(class_body
  (decorator
    (call_expression
      function: (identifier) @route.method (#any-of? @route.method "Get" "Post" "Put" "Patch" "Delete" "Options" "Head" "All")
      arguments: (arguments
        . [
          (string (string_fragment) @route.path)
          (array (string (string_fragment) @route.path))
        ]?))) @definition.route
  . (decorator)* . (method_definition) @route.handler
  (#set! route.text "@Get|@Post|@Put|@Patch|@Delete|@Options|@Head|@All ("))
(class_declaration
  (decorator
    (call_expression
      function: (identifier) @_c (#eq? @_c "Controller")
      arguments: (arguments
        . (comment)* . [
          (string (string_fragment) @route.path)
          (array (string (string_fragment) @route.path)) ; each one a path of it
          (object
            (pair
              key: (property_identifier) @_k (#eq? @_k "path")
              value: [
                (string (string_fragment) @route.path)
                (array (string (string_fragment) @route.path))
              ]))
        ])))) @route.prefix
(export_statement
  (decorator
    (call_expression
      function: (identifier) @_c (#eq? @_c "Controller")
      arguments: (arguments
        . (comment)* . [
          (string (string_fragment) @route.path)
          (array (string (string_fragment) @route.path)) ; each one a path of it
          (object
            (pair
              key: (property_identifier) @_k (#eq? @_k "path")
              value: [
                (string (string_fragment) @route.path)
                (array (string (string_fragment) @route.path))
              ]))
        ])))
  declaration: (class_declaration) @route.prefix)

; JSX only (plugins/tsx, plugins/javascript). `<Page />` and `<ui.Page />` call
; the component, `<_Page />` too; `<div>` is an element.
((jsx_opening_element name: (identifier) @name) @reference.call (#not-match? @name "^[a-z]"))
((jsx_self_closing_element name: (identifier) @name) @reference.call (#not-match? @name "^[a-z]"))
(jsx_opening_element name: (member_expression property: (property_identifier) @name)) @reference.call
(jsx_self_closing_element name: (member_expression property: (property_identifier) @name)) @reference.call
(jsx_opening_element name: (identifier) @reference.local)
(jsx_self_closing_element name: (identifier) @reference.local)
