; Extraction facts for TypeScript, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp). The ECMAScript part is shared
; with plugins/javascript and plugins/tsx: change all three together.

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
(import_alias . (identifier) @import.name . [(identifier) (nested_identifier)] @import.source) @import
; Re-exports (`export * from`, `export { a, b as c } from`, `export * as ns from`):
; the names a barrel file exports from another module. No names: all of them.
(export_statement source: (string) @import.source) @import.reexport
(export_statement
  (export_clause [
    (export_specifier alias: (_) @import.name)
    (export_specifier name: (_) @import.name !alias)])
  source: (_)) @import.reexport
(export_statement (namespace_export (_) @import.name) source: (_)) @import.reexport
(lexical_declaration
  (variable_declarator
    name: (identifier) @import.name
    value: (call_expression
      function: (identifier) @_req (#eq? @_req "require")
      arguments: (arguments . (string) @import.source)))) @import
(assignment_expression left: (identifier) @name) @reference.write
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

; Routes. Express/Koa: app.get("/users/:id", handler) — a router-named
; receiver and a path starting with "/", or it is not a route. NestJS:
; @Get(":id") / @Controller("users") decorators.
(call_expression
  function: (member_expression
    object: (identifier) @_app (#any-of? @_app "app" "router" "server" "api")
    property: (property_identifier) @_verb
      (#any-of? @_verb "get" "post" "put" "patch" "delete" "all" "use" "options" "head"))
  arguments: (arguments . (string (string_fragment) @literal.route (#match? @literal.route "^/"))))
(decorator
  (call_expression
    function: (identifier) @_d
      (#any-of? @_d "Get" "Post" "Put" "Patch" "Delete" "All" "Options" "Head" "Controller")
    arguments: (arguments . (string (string_fragment) @literal.route))))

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

; TypeScript only (plugins/typescript, plugins/tsx).
((comment)* @doc
  .
  (export_statement declaration: (abstract_class_declaration name: (_) @name) @definition.class)
  (#select-adjacent! @doc @definition.class))
(class_heritage (extends_clause value: (identifier) @name)) @reference.inherit
(class_heritage (implements_clause (type_identifier) @name)) @reference.inherit
(extends_type_clause (type_identifier) @name) @reference.inherit
(type_alias_declaration name: (type_identifier) @name) @definition.type
(enum_declaration name: (identifier) @name) @definition.type
(public_field_definition name: (property_identifier) @name) @definition.field
(property_signature name: (property_identifier) @name) @definition.field
(type_annotation (type_identifier) @name) @reference.type
(type_annotation (nested_type_identifier) @name) @reference.type
(internal_module name: (identifier) @name) @definition.module
