; Extraction facts for JavaScript, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp). The ECMAScript part is shared
; with plugins/typescript and plugins/tsx: change all three together.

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

; JavaScript only.
(class_heritage (identifier) @name) @reference.inherit
(class_heritage (member_expression property: (property_identifier) @name)) @reference.inherit
