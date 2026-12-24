; Authored here: tree-sitter/tree-sitter-julia ships no tags.scm.

(module_definition
  name: (identifier) @name) @definition.module

; function f(x) ... end, with a return type or a where clause, and the
; qualified form function Base.show(...) (the name is its last segment).
(function_definition
  (signature
    [
      (call_expression . (identifier) @name)
      (call_expression . (field_expression (identifier) @name .))
      (typed_expression . (call_expression . (identifier) @name))
      (where_expression . (call_expression . (identifier) @name))
    ])) @definition.function

; f(x) = ...
(assignment
  .
  (call_expression . (identifier) @name)) @definition.function

(macro_definition
  (signature
    (call_expression . (identifier) @name))) @definition.macro

; struct Name, struct Name <: Super, struct Name{T} <: Super.
(struct_definition
  (type_head
    [
      (identifier) @name
      (parametrized_type_expression . (identifier) @name)
      (binary_expression . (identifier) @name)
      (binary_expression . (parametrized_type_expression . (identifier) @name))
    ])) @definition.struct

(abstract_definition
  (type_head
    [
      (identifier) @name
      (binary_expression . (identifier) @name)
    ])) @definition.type

(type_head
  (binary_expression
    (operator) @_op
    .
    (identifier) @name
    (#eq? @_op "<:"))) @reference.inherit

(struct_definition
  (block
    (typed_expression . (identifier) @name) @definition.field))

(const_statement
  (assignment . (identifier) @name)) @definition.constant

(call_expression
  .
  (identifier) @name) @reference.call

(call_expression
  .
  (field_expression (identifier) @name .)) @reference.call

(macrocall_expression
  (macro_identifier (identifier) @name)) @reference.call

(typed_expression
  (identifier) @name .) @reference.type
