; Scopes and local bindings for C.

[
  (translation_unit)
  (function_definition)
  (compound_statement)
  (for_statement)
] @local.scope

(parameter_declaration declarator: (identifier) @local.definition)
(parameter_declaration declarator: (pointer_declarator declarator: (identifier) @local.definition))
(declaration declarator: (identifier) @local.definition)
(declaration declarator: (init_declarator declarator: (identifier) @local.definition))
(declaration
  declarator: (init_declarator declarator: (pointer_declarator declarator: (identifier) @local.definition)))

(identifier) @local.reference
