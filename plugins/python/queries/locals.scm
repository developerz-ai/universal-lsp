; Scopes and local bindings for Python.

[
  (module)
  (function_definition)
  (class_definition)
  (lambda)
  (list_comprehension)
  (dictionary_comprehension)
  (set_comprehension)
  (generator_expression)
  (type_alias_statement)
] @local.scope

(parameters (identifier) @local.definition)
(default_parameter name: (identifier) @local.definition)
(typed_parameter (identifier) @local.definition)
(typed_default_parameter name: (identifier) @local.definition)
(list_splat_pattern (identifier) @local.definition)
(dictionary_splat_pattern (identifier) @local.definition)
(lambda_parameters (identifier) @local.definition)
(assignment left: (identifier) @local.definition)
(augmented_assignment left: (identifier) @local.definition)
(pattern_list (identifier) @local.definition)
(for_statement left: (identifier) @local.definition)
(for_in_clause left: (identifier) @local.definition)
(with_item value: (as_pattern alias: (as_pattern_target (identifier) @local.definition)))
; `except ValueError as error:` and `if (found := walk(child)) is not None:`
(except_clause (as_pattern alias: (as_pattern_target (identifier) @local.definition)))
(named_expression name: (identifier) @local.definition)
; `type Box[T] = list[T]`: the alias has its own `T`.
(type_alias_statement
  left: (type (generic_type (type_parameter (type (identifier) @local.definition)))))
(function_definition name: (identifier) @local.definition)
(class_definition name: (identifier) @local.definition)
(import_from_statement name: (dotted_name (identifier) @local.definition))
(aliased_import alias: (identifier) @local.definition)

(identifier) @local.reference

; Keyword argument names designate a parameter of the callee, not a local.
(keyword_argument name: (identifier) @local.reference)
