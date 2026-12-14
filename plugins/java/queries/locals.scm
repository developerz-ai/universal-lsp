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
(spread_parameter (variable_declarator name: (identifier) @local.definition))
(local_variable_declaration declarator: (variable_declarator name: (identifier) @local.definition))
(enhanced_for_statement name: (identifier) @local.definition)
(catch_formal_parameter name: (identifier) @local.definition)
(lambda_expression parameters: (identifier) @local.definition)
(inferred_parameters (identifier) @local.definition)
(resource name: (identifier) @local.definition)
; Patterns: `o instanceof Circle c`, `case Circle c ->`, `case Point(int x, int y)`.
(instanceof_expression name: (identifier) @local.definition)
(type_pattern (identifier) @local.definition .)
(record_pattern_component (identifier) @local.definition .)

(identifier) @local.reference
