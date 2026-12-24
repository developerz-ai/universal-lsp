; Scopes and local bindings for Go.

[
  (source_file)
  (function_declaration)
  (method_declaration)
  (func_literal)
  (for_statement)
  (if_statement)
  (expression_switch_statement)
  (type_switch_statement)
  (expression_case)
  (type_case)
  (communication_case)
  (default_case)
  ; The parameters a signature names are its own.
  (function_type)
  (method_elem)
] @local.scope
; A function's body is no scope inside its own: `n, err := f()` at its top writes
; the result named `err`.
(statement_list (block) @local.scope)
(if_statement (block) @local.scope)
(for_statement body: (block) @local.scope)

(parameter_declaration name: (identifier) @local.definition)
(variadic_parameter_declaration name: (identifier) @local.definition)
((short_var_declaration left: (expression_list (identifier) @local.definition))
  (#not-eq? @local.definition "_"))
((var_spec name: (identifier) @local.definition) (#not-eq? @local.definition "_"))
((const_spec name: (identifier) @local.definition) (#not-eq? @local.definition "_"))
; `for i = range all` assigns an `i` there is.
((range_clause left: (expression_list (identifier) @local.definition) ":=")
  (#not-eq? @local.definition "_"))
(receive_statement left: (expression_list (identifier) @local.definition) ":=")
; `total := total + 1` reads the outer `total`; a second `:=` in one block writes
; the first one's variable.
[
  (short_var_declaration)
  (var_spec)
  (const_spec)
  (range_clause)
  (receive_statement)
] @local.after.same
; `switch v := v.(type) {`
(type_switch_statement
  alias: (expression_list (identifier) @local.definition) value: (_) @local.after.same)

(identifier) @local.reference
(assignment_statement left: (expression_list (identifier) @local.reference.write))
(inc_statement (identifier) @local.reference.write)
(dec_statement (identifier) @local.reference.write)
; `point{x: 1}`: a field, but `sizes{x: 1}` with `type sizes map[string]int` reads `x`.
(composite_literal
  type: [(type_identifier) (qualified_type) (generic_type)]
  body: (literal_value (keyed_element key: (literal_element (identifier) @local.unsure))))
(literal_element
  (literal_value (keyed_element key: (literal_element (identifier) @local.unsure))))
