; Scopes and local bindings for C#.

[
  (compilation_unit)
  (namespace_declaration)
  (declaration_list)
  (method_declaration)
  (constructor_declaration)
  (local_function_statement)
  (accessor_declaration)
  (lambda_expression)
  (block)
  (for_statement)
  (foreach_statement)
  (catch_clause)
  (using_statement)
  (switch_section)
] @local.scope

(parameter name: (identifier) @local.definition)
(local_declaration_statement
  (variable_declaration (variable_declarator name: (identifier) @local.definition)))
(foreach_statement left: (identifier) @local.definition)
(catch_declaration name: (identifier) @local.definition)
(lambda_expression parameters: (identifier) @local.definition)

(identifier) @local.reference
