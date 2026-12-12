; Extraction facts for C++, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; Shared with C.
(call_expression function: (identifier) @name) @reference.call
(call_expression function: (field_expression field: (field_identifier) @name)) @reference.call
(preproc_include path: (_) @import.source) @import
(assignment_expression left: (identifier) @name) @reference.write
(type_identifier) @name @reference.type

(function_definition
  declarator: (function_declarator declarator: [(identifier) (field_identifier)] @name)) @definition.function
(function_definition
  declarator: (function_declarator
    declarator: (qualified_identifier scope: (_) @qualifier name: (_) @name))) @definition.method
(field_declaration_list
  (function_definition
    declarator: (function_declarator declarator: (field_identifier) @name)) @definition.method)
(namespace_definition name: (namespace_identifier) @name) @definition.module
; C++17 `namespace a::b::c {`: a module per segment, each nested in the one before.
(namespace_definition name: (nested_namespace_specifier) @name.path) @definition.module
; `f()`, `ns::f()`, `a::b::f()`, `a::b::c::f()` (the grammar nests a path to the right).
(call_expression function: (qualified_identifier name: (identifier) @name)) @reference.call
(call_expression function: (qualified_identifier
  name: (qualified_identifier name: (identifier) @name))) @reference.call
(call_expression function: (qualified_identifier
  name: (qualified_identifier name: (qualified_identifier name: (identifier) @name)))) @reference.call
(new_expression type: (type_identifier) @name) @reference.instantiate
(base_class_clause (type_identifier) @name) @reference.inherit
(using_declaration (qualified_identifier) @import.source) @import
(using_declaration "enum" [(identifier) (qualified_identifier)] @import.source) @import
(enumerator name: (identifier) @name) @definition.constant
(init_declarator value: (identifier) @name) @reference.read
(return_statement (identifier) @name) @reference.read
(using_declaration "namespace" [(identifier) (qualified_identifier)] @import.source)
  @import.namespace
(namespace_alias_definition name: (namespace_identifier) @import.name
  (namespace_identifier) @import.source) @import
(namespace_alias_definition name: (namespace_identifier) @import.name
  (nested_namespace_specifier) @import.source) @import

; Internal linkage: an anonymous namespace, a `static` function at namespace
; scope. What they define is seen by this file alone.
(namespace_definition !name body: (declaration_list) @scope.file)
; The collector checks lexical scope, ignoring enclosing preprocessor branches.
(function_definition (storage_class_specifier) @_s (#eq? @_s "static")) @scope.file

; GoogleTest: TEST(Suite, Name) parses as a function definition named TEST.
(function_definition
  declarator: (function_declarator
    declarator: (identifier) @_m (#any-of? @_m "TEST" "TEST_F" "TEST_P")
    parameters: (parameter_list) @name)) @test

; Environment variables: getenv("X"), std::getenv("X").
(call_expression
  function: [(identifier) (qualified_identifier)] @_g
    (#any-of? @_g "getenv" "std::getenv" "secure_getenv")
  arguments: (argument_list . (string_literal) @literal.env_var))
