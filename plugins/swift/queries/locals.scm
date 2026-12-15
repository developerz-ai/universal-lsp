; Scopes and local bindings for Swift.

[
  (source_file)
  (class_body)
  (enum_class_body)
  (protocol_body)
  (function_declaration)
  (init_declaration)
  (deinit_declaration)
  (subscript_declaration)
  (function_body)
  (lambda_literal)
  (computed_property)
  (for_statement)
  (if_statement)
  (while_statement)
  (repeat_while_statement)
  (do_statement)
  (catch_block)
  (switch_entry)
] @local.scope

(parameter name: (simple_identifier) @local.definition)
(lambda_parameter name: (simple_identifier) @local.definition)
(for_statement item: (pattern bound_identifier: (simple_identifier) @local.definition))
(if_statement bound_identifier: (simple_identifier) @local.definition)
(while_statement bound_identifier: (simple_identifier) @local.definition)
; A guard's binding outlives the guard: it is defined in the enclosing scope.
(guard_statement bound_identifier: (simple_identifier) @local.definition)
; Patterns: `case .paid(let amount)`, `case let (a, b)`, `catch let error as E`.
((pattern
  (value_binding_pattern)
  bound_identifier: (simple_identifier) @local.definition)
  (#not-has-ancestor? @local.definition protocol_property_declaration))
(pattern
  (value_binding_pattern)
  (pattern . (simple_identifier) @local.definition .))
; Tuples: `let (a, b) = pair`, `for (key, value) in map`.
(for_statement item: (pattern (pattern . (simple_identifier) @local.definition .)))
(statements
  (property_declaration
    name: (pattern (pattern . (simple_identifier) @local.definition .))))
; A property inside a body is a local, not a member.
(statements
  (property_declaration name: (pattern bound_identifier: (simple_identifier) @local.definition)))

; In `self.ratio = ratio` the name after the dot is a member, never a local.
((simple_identifier) @local.reference
  (#not-has-ancestor? @local.reference navigation_suffix))
