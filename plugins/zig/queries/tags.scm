; Authored here: tree-sitter-grammars/tree-sitter-zig ships no tags.scm.

; Functions at file level; inside a container they are methods.
(source_file
  (function_declaration
    name: (identifier) @name) @definition.function)

(struct_declaration
  (function_declaration
    name: (identifier) @name) @definition.method)

(enum_declaration
  (function_declaration
    name: (identifier) @name) @definition.method)

(union_declaration
  (function_declaration
    name: (identifier) @name) @definition.method)

(opaque_declaration
  (function_declaration
    name: (identifier) @name) @definition.method)

; const Name = struct/enum/union/opaque/error { ... }.
(variable_declaration
  (identifier) @name
  [
    (struct_declaration)
    (union_declaration)
  ]) @definition.struct
(variable_declaration
  (identifier) @name
  (enum_declaration)) @definition.enum
(variable_declaration
  (identifier) @name
  [
    (opaque_declaration)
    (error_set_declaration)
  ]) @definition.type

(struct_declaration
  (container_field
    name: (identifier) @name) @definition.field)

(union_declaration
  (container_field
    name: (identifier) @name) @definition.field)

(enum_declaration
  (container_field
    name: (identifier) @name) @definition.enum_member)

; File-level constants with a literal value. A constant bound to a container
; is the type above; one bound to @import is an import (facts.scm).
(source_file
  (variable_declaration
    "const"
    (identifier) @name
    [
      (string)
      (multiline_string)
      (integer)
      (float)
      (boolean)
      (character)
    ]) @definition.constant)

(call_expression
  function: (identifier) @name) @reference.call

(call_expression
  function: (field_expression
    member: (identifier) @name)) @reference.call

(parameter
  type: (identifier) @name) @reference.type

(function_declaration
  type: (identifier) @name) @reference.type
