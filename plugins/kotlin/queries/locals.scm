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
  (function_type)
] @local.scope
; `val total = total + 1` and `for (item in item.items)` read the outer name.
(statements (property_declaration) @local.after.same)
(for_statement
  [(variable_declaration) (multi_variable_declaration)] @local.declared . (_) @local.after.same)
(when_subject (variable_declaration) @local.declared . (_) @local.after.same)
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

((parameter (simple_identifier) @local.definition) (#set! local.labelled))
(setter (parameter_with_optional_type (simple_identifier) @local.definition))
; `class C(n: Int)`: initializers see `n`; `class C(val n: Int)`: members too, and
; it is a property for everyone else.
((class_parameter . (simple_identifier) @local.definition.initializer)
  (#set! local.labelled))
((class_parameter (modifiers) . (simple_identifier) @local.definition.initializer)
  (#set! local.labelled))
((class_parameter (binding_pattern_kind) . (simple_identifier) @local.definition)
  (#set! local.member))
(lambda_parameters (variable_declaration (simple_identifier) @local.definition))
(for_statement (variable_declaration (simple_identifier) @local.definition))
(catch_block . (simple_identifier) @local.definition)
(when_subject (variable_declaration (simple_identifier) @local.definition))
; Destructuring: `val (a, b) = pair`, `for ((k, v) in map)`, `{ (a, b) -> ... }`.
(multi_variable_declaration
  (variable_declaration (simple_identifier) @local.definition))
; A function in a function.
(statements (function_declaration (simple_identifier) @local.definition.outside))
; A property inside a body is a local, not a member.
(statements
  (property_declaration (variable_declaration (simple_identifier) @local.definition)))

[(simple_identifier) (interpolated_identifier)] @local.reference
(assignment (directly_assignable_expression . (simple_identifier) @local.reference.write .))
(postfix_expression (simple_identifier) @local.reference.write ["++" "--"])
(prefix_expression ["++" "--"] (simple_identifier) @local.reference.write)
(navigation_suffix (simple_identifier) @local.member)
(function_declaration (simple_identifier) @local.member)
(enum_entry (simple_identifier) @local.member)
(callable_reference (simple_identifier) @local.member)
(identifier (simple_identifier) @local.member)
(value_argument (simple_identifier) @local.label . "=")
