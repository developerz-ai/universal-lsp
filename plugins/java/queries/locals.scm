; Scopes and local bindings for Java.

[
  (program)
  (class_body)
  (interface_body)
  (enum_body)
  (record_declaration)
  (method_declaration)
  (constructor_declaration)
  (compact_constructor_declaration)
  (lambda_expression)
  (block)
  (for_statement)
  (enhanced_for_statement)
  (catch_clause)
  (switch_rule)
  (switch_block_statement_group)
] @local.scope
; `try (R r = open()) { }`: `catch` and `finally` do not see `r`.
(try_with_resources_statement
  resources: (_) @local.scope.from body: (_) @local.scope.to)
; `if (o instanceof String s) { }`: `else` does not see `s`. With a `!` in the
; condition what does is not read from its shape, and the block around has `s`:
; that can hide a field of the name, never show one a pattern hides.
((if_statement condition: (_) @local.scope.from consequence: (_) @local.scope.to)
  (#match? @local.scope.from "instanceof") (#not-match? @local.scope.from "![^=]"))
((ternary_expression condition: (_) @local.scope.from consequence: (_) @local.scope.to)
  (#match? @local.scope.from "instanceof") (#not-match? @local.scope.from "![^=]"))

(formal_parameter name: (identifier) @local.definition)
; `record Point(int x)`: its accessor `x()` too.
((record_declaration parameters: (formal_parameters
  (formal_parameter name: (identifier) @local.definition))) (#set! local.member))
(spread_parameter (variable_declarator name: (identifier) @local.definition))
(local_variable_declaration declarator: (variable_declarator name: (identifier) @local.definition))
(enhanced_for_statement
  name: (identifier) @local.definition value: (_) @local.after.same)
(catch_formal_parameter name: (identifier) @local.definition)
(lambda_expression parameters: (identifier) @local.definition)
(inferred_parameters (identifier) @local.definition)
(resource name: (identifier) @local.definition)
; Patterns: `o instanceof Circle c`, `case Circle c ->`, `case Point(int x, int y)`.
(instanceof_expression name: (identifier) @local.definition)
(type_pattern (identifier) @local.definition .)
(record_pattern_component (identifier) @local.definition .)

; A name is a use where a value can stand. The name after a dot (`this.repo`,
; `items.sum()`) and a called method's name are members, never locals, and the
; grammar gives them the node of any other name: the places are listed. A
; `case RED:` label may be one: in a switch over an enum it is the member, and
; only the selector's type tells that from a local constant `RED`.
(switch_label (identifier) @local.unsure)
[
  (argument_list (identifier) @local.reference)
  (array_initializer (identifier) @local.reference)
  (assert_statement (identifier) @local.reference)
  (dimensions_expr (identifier) @local.reference)
  (expression_statement (identifier) @local.reference)
  (guard (identifier) @local.reference)
  (parenthesized_expression (identifier) @local.reference)
  (return_statement (identifier) @local.reference)
  (string_interpolation (identifier) @local.reference)
  (throw_statement (identifier) @local.reference)
  (update_expression (identifier) @local.reference)
  (yield_statement (identifier) @local.reference)
  (method_reference . (identifier) @local.reference)
  (array_access array: (identifier) @local.reference)
  (array_access index: (identifier) @local.reference)
  (assignment_expression left: (identifier) @local.reference)
  (assignment_expression right: (identifier) @local.reference)
  (binary_expression left: (identifier) @local.reference)
  (binary_expression right: (identifier) @local.reference)
  (cast_expression value: (identifier) @local.reference)
  (element_value_pair value: (identifier) @local.reference)
  (enhanced_for_statement value: (identifier) @local.reference)
  (explicit_constructor_invocation object: (identifier) @local.reference)
  (field_access object: (identifier) @local.reference)
  (for_statement condition: (identifier) @local.reference)
  (instanceof_expression left: (identifier) @local.reference)
  (lambda_expression body: (identifier) @local.reference)
  (method_invocation object: (identifier) @local.reference)
  (resource value: (identifier) @local.reference)
  (resource . (identifier) @local.reference .)
  (ternary_expression condition: (identifier) @local.reference)
  (ternary_expression consequence: (identifier) @local.reference)
  (ternary_expression alternative: (identifier) @local.reference)
  (unary_expression operand: (identifier) @local.reference)
  (variable_declarator value: (identifier) @local.reference)
]
(assignment_expression left: (identifier) @local.reference.write)
(update_expression (identifier) @local.reference.write)
