; Extraction facts for C, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

(call_expression function: (identifier) @name) @reference.call
(call_expression function: (field_expression field: (field_identifier) @name)) @reference.call
(preproc_include path: (_) @import.source) @import
(assignment_expression left: (identifier) @name) @reference.write
(type_identifier) @name @reference.type

(function_definition
  declarator: (function_declarator declarator: (identifier) @name)) @definition.function
(function_definition
  declarator: (pointer_declarator declarator: (function_declarator declarator: (identifier) @name))) @definition.function

; Environment variables: getenv("X"). No test pattern: a test_ prefix alone
; also names production functions (test_and_set); test_markers pairs the
; prefix with test file globs instead.
(call_expression
  function: (identifier) @_g (#any-of? @_g "getenv" "secure_getenv")
  arguments: (argument_list . (string_literal) @literal.env_var))
