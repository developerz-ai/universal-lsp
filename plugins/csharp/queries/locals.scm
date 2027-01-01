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

; `Sum(items: all)`: callers may spell a parameter too.
((parameter name: (identifier) @local.definition) (#set! local.labelled))
; `record Point(int X)`: a property of the record too.
((record_declaration (parameter_list (parameter name: (identifier) @local.definition)))
  (#set! local.member))
; `params Shape[] rest`: the grammar puts its name on the list itself.
((parameter_list name: (identifier) @local.definition) (#set! local.labelled))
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
; `case red:`, `n is red or blue`, `n switch { red => 1 }`, `goto case red;`: a constant. A
; member of an enum is spelled `Color.Red` there, so a bare name is the local where one is.
(constant_pattern (identifier) @local.reference)
; `{ X: 1 }` and `{ Home.X: 1 }` name a member of the value that is matched.
(subpattern . (identifier) @local.member)
(subpattern . (member_access_expression expression: (identifier) @local.member))
(assignment_expression left: (identifier) @local.reference.write)
(postfix_unary_expression (identifier) @local.reference.write ["++" "--"])
(prefix_unary_expression ["++" "--"] (identifier) @local.reference.write)
; `new Point { X = x }`, `point with { X = x }`.
(initializer_expression (assignment_expression left: (identifier) @local.member))
(with_initializer . (identifier) @local.member)
; `new { total }` and `var pair = (left, right)` name a member after the variable.
(anonymous_object_creation_expression (identifier) @local.member . (comment)* . "=")
; An explicit member's value (`new { Total = total }`) is not shorthand.
((anonymous_object_creation_expression
   ["{" ","] . (comment)* . (identifier) @local.reference . (comment)* . ["," "}"])
  (#set! local.rename "{old} = {new}"))
((variable_declarator
  name: (identifier) (tuple_expression (argument . (identifier) @local.reference .)))
  (#set! local.rename "{old}: {new}"))
(argument name: (identifier) @local.label)
