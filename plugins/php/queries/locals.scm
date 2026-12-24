; Scopes and local bindings for PHP. Only functions open a scope: blocks do not.

(program) @local.scope.whole
(declaration_list) @local.scope
(arrow_function) @local.scope.whole
; A function sees no variable around it but those it names.
[
  (function_definition)
  (method_declaration)
  (anonymous_function)
] @local.scope.whole @local.scope.closed
(anonymous_function_use_clause [
  (variable_name) @local.definition @local.outer
  (by_ref (variable_name) @local.definition @local.outer)])
(global_declaration (variable_name) @local.definition @local.file)

((simple_parameter name: (variable_name) @local.definition) (#set! local.labelled))
; `__construct(private Store $store)`: a property of the class too.
((property_promotion_parameter name: (variable_name) @local.definition) (#set! local.member))
(variadic_parameter name: (variable_name) @local.definition)
(catch_clause name: (variable_name) @local.definition)
(assignment_expression left: (variable_name) @local.definition)
(reference_assignment_expression left: (variable_name) @local.definition)
; `[$head, $tail] = pair();`, `['a' => $a] = row();`, `[[$x]] = grid();`: a
; target ends its entry. In `[$key => $value] = $row` the key is read.
(list_literal (variable_name) @local.definition . ["," "]" ")"])
; `static $calls = 0;`
(static_variable_declaration name: (variable_name) @local.definition)
(foreach_statement (pair (variable_name) @local.definition))
(foreach_statement (pair (by_ref (variable_name) @local.definition)))
; `foreach (items() as $item)`: the target follows the iterable, whatever it is.
(foreach_statement (_) . (variable_name) @local.definition)
(foreach_statement (_) . (by_ref (variable_name) @local.definition))

(variable_name) @local.reference
(augmented_assignment_expression left: (variable_name) @local.reference.write)
(update_expression argument: (variable_name) @local.reference.write)
((variable_name) @local.member (#eq? @local.member "$this"))
(property_element name: (variable_name) @local.member)
(scoped_property_access_expression name: (variable_name) @local.member)
(argument name: (name) @local.label)
; `compact('total')`, `"${total}"`.
((function_call_expression
  function: (name) @_f
  arguments: (arguments (argument (string (string_content) @local.unsure))))
  (#any-of? @_f "compact" "extract"))
(dynamic_variable_name (name) @local.unsure)
