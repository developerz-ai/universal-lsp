; Scopes and local bindings for C++.

[
  (translation_unit)
  (namespace_definition)
  (class_specifier)
  (struct_specifier)
  (function_definition)
  (lambda_expression)
  (compound_statement)
  (for_statement)
  (for_range_loop)
] @local.scope

(parameter_declaration declarator: (identifier) @local.definition)
(parameter_declaration declarator: (reference_declarator (identifier) @local.definition))
(parameter_declaration declarator: (pointer_declarator declarator: (identifier) @local.definition))
(optional_parameter_declaration declarator: (identifier) @local.definition)
(declaration declarator: (identifier) @local.definition)
(declaration declarator: (init_declarator declarator: (identifier) @local.definition))
(for_range_loop declarator: (identifier) @local.definition)

(identifier) @local.reference
