; Scopes and local bindings for C#.

[
  (compilation_unit)
  (namespace_declaration)
  (declaration_list)
  (class_declaration)
  (struct_declaration)
  (record_declaration)
  (delegate_declaration)
  (operator_declaration)
  (indexer_declaration)
  (method_declaration)
  (constructor_declaration)
  (local_function_statement)
  (accessor_declaration)
  (lambda_expression)
  (anonymous_method_expression)
  (block)
  (for_statement)
  (foreach_statement)
  (catch_clause)
  (using_statement)
  (switch_section)
  (switch_expression_arm)
  (query_expression)
] @local.scope

(parameter name: (identifier) @local.definition)
; `params Shape[] rest`: the grammar puts its name on the list itself.
(parameter_list name: (identifier) @local.definition)
; `var (side, name) = square;`
(tuple_pattern name: (identifier) @local.definition)
(local_declaration_statement
  (variable_declaration (variable_declarator name: (identifier) @local.definition)))
(for_statement
  initializer: (variable_declaration (variable_declarator name: (identifier) @local.definition)))
(using_statement
  (variable_declaration (variable_declarator name: (identifier) @local.definition)))
(foreach_statement left: (identifier) @local.definition)
(catch_declaration name: (identifier) @local.definition)
(implicit_parameter) @local.definition
(declaration_expression name: (identifier) @local.definition)
(declaration_pattern name: (identifier) @local.definition)
(recursive_pattern name: (identifier) @local.definition)
(from_clause name: (identifier) @local.definition)
(let_clause . (identifier) @local.definition)
(join_clause (identifier) @local.definition . "in")
(join_into_clause (identifier) @local.definition)
(query_expression "into" . (identifier) @local.definition)
(var_pattern name: (identifier) @local.definition)
(parenthesized_variable_designation name: (identifier) @local.definition)

; A name used as a value: never a member's (`user.Id`), a type's or a label's.
(lvalue_expression) @local.reference
