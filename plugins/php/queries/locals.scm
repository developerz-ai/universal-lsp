; Scopes and local bindings for PHP. Only functions open a scope: blocks do not.

[
  (program)
  (declaration_list)
  (function_definition)
  (method_declaration)
  (anonymous_function)
  (arrow_function)
] @local.scope

(simple_parameter name: (variable_name) @local.definition)
(property_promotion_parameter name: (variable_name) @local.definition)
(variadic_parameter name: (variable_name) @local.definition)
(catch_clause name: (variable_name) @local.definition)
(assignment_expression left: (variable_name) @local.definition)
; `[$head, $tail] = pair();`, `['a' => $a] = row();`, `[[$x]] = grid();`: a
; target ends its entry. In `[$key => $value] = $row` the key is read.
(list_literal (variable_name) @local.definition . ["," "]" ")"])
; `static $calls = 0;`
(static_variable_declaration name: (variable_name) @local.definition)
(foreach_statement (pair (variable_name) @local.definition))
; `foreach (items() as $item)`: the target follows the iterable, whatever it is.
(foreach_statement (_) . (variable_name) @local.definition)

(variable_name) @local.reference
