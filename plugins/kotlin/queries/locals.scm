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
; The members of a class, which its constructor's plain parameters do not reach.
(class_declaration
  (_ [
    (function_declaration)
    (secondary_constructor)
    (getter)
    (setter)
    (enum_entry)
    (class_declaration)
    (object_declaration)
    (companion_object)
  ] @local.scope.member))
(class_declaration (_ (property_declaration [(getter) (setter)] @local.scope.member)))

(parameter (simple_identifier) @local.definition)
; `class C(n: Int)`: initializers see `n`; `class C(val n: Int)`: members too.
(class_parameter (simple_identifier) @local.definition.initializer)
(class_parameter (binding_pattern_kind) (simple_identifier) @local.definition)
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
