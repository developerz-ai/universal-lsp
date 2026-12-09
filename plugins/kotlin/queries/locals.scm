; Scopes and local bindings for Kotlin.

[
  (source_file)
  (class_body)
  (function_declaration)
  (anonymous_function)
  (lambda_literal)
  (anonymous_initializer)
  (getter)
  (setter)
  (for_statement)
  (catch_block)
  (control_structure_body)
] @local.scope

(parameter (simple_identifier) @local.definition)
(lambda_parameters (variable_declaration (simple_identifier) @local.definition))
(for_statement (variable_declaration (simple_identifier) @local.definition))
(catch_block (simple_identifier) @local.definition)
; A property inside a body is a local, not a member.
(statements
  (property_declaration (variable_declaration (simple_identifier) @local.definition)))

(simple_identifier) @local.reference
