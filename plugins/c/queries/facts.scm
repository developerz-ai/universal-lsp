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

; A `static` function has internal linkage: no other file can mean it.
(function_definition (storage_class_specifier) @_static (#eq? @_static "static")) @scope.file

; Environment variables: getenv("X"). No test pattern: a test_ prefix alone
; also names production functions (test_and_set); test_markers pairs the
; prefix with test file globs instead.
(call_expression
  function: (identifier) @_g (#any-of? @_g "getenv" "secure_getenv")
  arguments: (argument_list . (string_literal) @literal.env_var))

; `API status create(handle** out);` with an unexpanded `API` can parse as the
; variable `API status`, a missing `;` and the call `create(handle * *out)`.
; Nothing is called at file level: it is the prototype.
([
  (translation_unit
    (declaration (MISSING ";")) .
    (expression_statement (call_expression function: (identifier) @name)) @definition.function)
  (declaration_list
    (declaration (MISSING ";")) .
    (expression_statement (call_expression function: (identifier) @name)) @definition.function)
])
