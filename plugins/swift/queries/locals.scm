; Scopes and local bindings for Swift.

[
  (source_file)
  (class_body)
  (enum_class_body)
  (protocol_body)
  (function_declaration)
  (init_declaration)
  (function_body)
  (lambda_literal)
  (computed_property)
  (for_statement)
  (if_statement)
  (while_statement)
  (repeat_while_statement)
  (do_statement)
  (catch_block)
] @local.scope

(parameter name: (simple_identifier) @local.definition)
(lambda_parameter name: (simple_identifier) @local.definition)
(for_statement item: (pattern bound_identifier: (simple_identifier) @local.definition))
(if_statement bound_identifier: (simple_identifier) @local.definition)
; A guard's binding outlives the guard: it is defined in the enclosing scope.
(guard_statement bound_identifier: (simple_identifier) @local.definition)
; A property inside a body is a local, not a member.
(statements
  (property_declaration name: (pattern bound_identifier: (simple_identifier) @local.definition)))

(simple_identifier) @local.reference
