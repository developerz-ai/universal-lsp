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

; Macros, enumerators and the typedefs whose name is inside a declarator:
; `typedef int (*compare_fn)(int);`, `typedef void handler_t(int);`,
; `typedef struct node *node_ptr;`, `typedef int vec3[3];`.
(preproc_def name: (identifier) @name) @definition.macro
(preproc_function_def name: (identifier) @name) @definition.macro
(enumerator name: (identifier) @name) @definition.constant
(type_definition
  declarator: [
    (pointer_declarator declarator: (type_identifier) @name)
    (pointer_declarator declarator: (pointer_declarator declarator: (type_identifier) @name))
    (array_declarator declarator: (type_identifier) @name)
    (function_declarator declarator: (type_identifier) @name)
    (function_declarator
      declarator: (parenthesized_declarator
        (pointer_declarator declarator: (type_identifier) @name)))]) @definition.type

; Members: `double x, y;`, `struct point *next;`, `char name[32];`,
; `double (*area)(const struct shape *self);`.
(field_declaration
  declarator: [
    (field_identifier) @name
    (pointer_declarator declarator: (field_identifier) @name)
    (pointer_declarator declarator: (pointer_declarator declarator: (field_identifier) @name))
    (array_declarator declarator: (field_identifier) @name)
    (function_declarator
      declarator: (parenthesized_declarator
        (pointer_declarator declarator: (field_identifier) @name)))]) @definition.field

; File-level variables, declared (`extern int count;`) or defined, also under an
; include guard (`#ifndef`, and one conditional inside it) or `extern "C" { }`.
; A block's are locals, also under a conditional of its own.
(translation_unit
  (declaration
    declarator: [
      (identifier) @name
      (pointer_declarator declarator: (identifier) @name)
      (array_declarator declarator: (identifier) @name)
      (init_declarator
        declarator: [
          (identifier) @name
          (pointer_declarator declarator: (identifier) @name)
          (pointer_declarator declarator: (array_declarator declarator: (identifier) @name))
          (array_declarator declarator: (identifier) @name)])]) @definition.variable)
(translation_unit
  (preproc_ifdef
    (declaration
      declarator: [
        (identifier) @name
        (pointer_declarator declarator: (identifier) @name)
        (array_declarator declarator: (identifier) @name)
        (init_declarator
          declarator: [
            (identifier) @name
            (pointer_declarator declarator: (identifier) @name)
            (pointer_declarator declarator: (array_declarator declarator: (identifier) @name))
            (array_declarator declarator: (identifier) @name)])]) @definition.variable))
(translation_unit
  (preproc_ifdef
    (preproc_ifdef
      (declaration
        declarator: [
          (identifier) @name
          (pointer_declarator declarator: (identifier) @name)
          (array_declarator declarator: (identifier) @name)
          (init_declarator
            declarator: [
              (identifier) @name
              (pointer_declarator declarator: (identifier) @name)
              (pointer_declarator declarator: (array_declarator declarator: (identifier) @name))
              (array_declarator declarator: (identifier) @name)])]) @definition.variable)))
(declaration_list
  (declaration
    declarator: [
      (identifier) @name
      (pointer_declarator declarator: (identifier) @name)
      (array_declarator declarator: (identifier) @name)
      (init_declarator
        declarator: [
          (identifier) @name
          (pointer_declarator declarator: (identifier) @name)
          (pointer_declarator declarator: (array_declarator declarator: (identifier) @name))
          (array_declarator declarator: (identifier) @name)])]) @definition.variable)
; A `static` variable or prototype is this file's alone, as a function is.
(declaration (storage_class_specifier) @_static (#eq? @_static "static")) @scope.file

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
