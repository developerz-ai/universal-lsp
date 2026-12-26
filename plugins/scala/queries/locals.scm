; Scopes and local bindings for Scala.

[
  (function_definition)
  (function_declaration)
  (lambda_expression)
  (block)
  (indented_block)
  (case_clause)
  (for_expression)
  (template_body)
] @local.scope

((parameter name: (identifier) @local.definition) (#set! local.labelled))
(binding name: (identifier) @local.definition)
(lambda_expression parameters: (identifier) @local.definition)
; `for (row <- row)` reads the outer one.
(enumerator . (_) @local.declared ["<-" "="] . (_) @local.after.same)
(enumerator . (identifier) @local.definition)

; What a body declares. In a class it is a member, which hides a local of the function around it.
(block [
  (val_definition pattern: [(identifier) @local.definition (identifiers (identifier) @local.definition)])
  (var_definition pattern: [(identifier) @local.definition (identifiers (identifier) @local.definition)])
  (function_definition name: (identifier) @local.definition.outside)
])
(indented_block [
  (val_definition pattern: [(identifier) @local.definition (identifiers (identifier) @local.definition)])
  (var_definition pattern: [(identifier) @local.definition (identifiers (identifier) @local.definition)])
  (function_definition name: (identifier) @local.definition.outside)
])
(case_clause [
  (val_definition pattern: [(identifier) @local.definition (identifiers (identifier) @local.definition)])
  (var_definition pattern: [(identifier) @local.definition (identifiers (identifier) @local.definition)])
  (function_definition name: (identifier) @local.definition.outside)
])
((template_body
  [
    (val_definition pattern: (identifier) @local.definition)
    (var_definition pattern: (identifier) @local.definition)
  ]) (#set! local.member))
; `val (a, b) = pair` there: members that no definition stands for.
(template_body
  (val_definition pattern: [
    (tuple_pattern (identifier) @local.unsure)
    (case_class_pattern pattern: (identifier) @local.unsure)
  ]))

; A pattern binds the names that begin with a small letter: `case Till(lane, Open)`.
([
  (case_clause pattern: (identifier) @local.definition)
  (tuple_pattern (identifier) @local.definition)
  (case_class_pattern pattern: (identifier) @local.definition)
  (typed_pattern pattern: (identifier) @local.definition)
  (capture_pattern name: (identifier) @local.definition)
  (infix_pattern left: (identifier) @local.definition)
  (infix_pattern right: (identifier) @local.definition)
] (#not-match? @local.definition "^[A-Z`]"))

(identifier) @local.reference
(assignment_expression left: (identifier) @local.reference.write)
; A name after a dot, a method between two values and an argument's label are no locals.
(field_expression field: (identifier) @local.member)
(infix_expression operator: (identifier) @local.member)
(arguments (assignment_expression left: (identifier) @local.label))
(function_definition name: (identifier) @local.member)
(function_declaration name: (identifier) @local.member)
(class_definition name: (identifier) @local.member)
(object_definition name: (identifier) @local.member)
(trait_definition name: (identifier) @local.member)
(import_declaration path: (identifier) @local.member)
(namespace_selectors (identifier) @local.member)
(stable_identifier (identifier) @local.member)
(interpolated_string_expression interpolator: (identifier) @local.member)
