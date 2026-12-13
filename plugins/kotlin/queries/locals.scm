; Scopes and local bindings for Kotlin.

[
  (source_file)
  (class_declaration)
  (class_body)
  (enum_class_body)
  (secondary_constructor)
  (function_declaration)
  (anonymous_function)
  (lambda_literal)
  (anonymous_initializer)
  (getter)
  (setter)
  (for_statement)
  (catch_block)
  (when_expression)
  (control_structure_body)
] @local.scope

(parameter (simple_identifier) @local.definition)
(class_parameter (simple_identifier) @local.definition)
(lambda_parameters (variable_declaration (simple_identifier) @local.definition))
(for_statement (variable_declaration (simple_identifier) @local.definition))
(catch_block . (simple_identifier) @local.definition)
(when_subject (variable_declaration (simple_identifier) @local.definition))
; Destructuring: `val (a, b) = pair`, `for ((k, v) in map)`, `{ (a, b) -> ... }`.
(multi_variable_declaration
  (variable_declaration (simple_identifier) @local.definition))
; A property inside a body is a local, not a member.
(statements
  (property_declaration (variable_declaration (simple_identifier) @local.definition)))

(simple_identifier) @local.reference
