; Authored here: tree-sitter/tree-sitter-julia ships no tags.scm.

(module_definition
  name: (identifier) @name) @definition.module

; function f(x) ... end and f(x) = ..., with a return type, a where clause or both. Of Base.show(...)
; the name is the last.
(function_definition
  (signature [
    (call_expression . [(identifier) @name (field_expression (identifier) @name .)])
    (typed_expression . (call_expression . [(identifier) @name (field_expression (identifier) @name .)]))
    (where_expression . (call_expression . [(identifier) @name (field_expression (identifier) @name .)]))
    (where_expression . (typed_expression . (call_expression . [(identifier) @name (field_expression (identifier) @name .)])))
  ])) @definition.function
(assignment
  . [
    (call_expression . [(identifier) @name (field_expression (identifier) @name .)])
    (typed_expression . (call_expression . [(identifier) @name (field_expression (identifier) @name .)]))
    (where_expression . (call_expression . [(identifier) @name (field_expression (identifier) @name .)]))
    (where_expression . (typed_expression . (call_expression . [(identifier) @name (field_expression (identifier) @name .)])))
  ]) @definition.function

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
      (parametrized_type_expression . (identifier) @name)
      (binary_expression . (identifier) @name)
      (binary_expression . (parametrized_type_expression . (identifier) @name))
    ])) @definition.type

(type_head
  (binary_expression
    (operator) @_op
    .
    [
      (identifier) @name
      (parametrized_type_expression . (identifier) @name)
    ]
    (#eq? @_op "<:"))) @reference.inherit

; n, n::Int, const n::Int, and of @kwdef n::Int = 1.
(struct_definition
  (block [
    (identifier) @name @definition.field
    (typed_expression . (identifier) @name) @definition.field
    (const_statement [(identifier) @name (typed_expression . (identifier) @name)]) @definition.field
    (assignment . [(identifier) @name (typed_expression . (identifier) @name)]) @definition.field
  ]))

(const_statement
  (assignment
    . [(identifier) @name (typed_expression . (identifier) @name)])) @definition.constant

(call_expression
  .
  (identifier) @name) @reference.call

(call_expression
  .
  (field_expression (identifier) @name .)) @reference.call

(macrocall_expression
  (macro_identifier (identifier) @name)) @reference.call

; x::Till, ::Till, Vector{Till}, where {T<:Till}.
(typed_expression
  (identifier) @name .) @reference.type
(unary_typed_expression
  (identifier) @name .) @reference.type
(parametrized_type_expression . (identifier) @name) @reference.type
(curly_expression [
  (identifier) @name
  (binary_expression (operator) . (identifier) @name .)
]) @reference.type
(where_expression (binary_expression (operator) . (identifier) @name .)) @reference.type
