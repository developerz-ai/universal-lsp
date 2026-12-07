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
(call_expression function: (qualified_identifier name: (identifier) @name)) @reference.call
(new_expression type: (type_identifier) @name) @reference.instantiate
(base_class_clause (type_identifier) @name) @reference.inherit
(using_declaration (qualified_identifier) @import.source) @import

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
