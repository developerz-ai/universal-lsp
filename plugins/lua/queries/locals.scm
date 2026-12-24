; From tree-sitter-grammars/tree-sitter-lua (MIT, grammar-lua in third_party/manifest.json).
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.

; Scopes
[
  (chunk)
  (do_statement)
  (while_statement)
  (repeat_statement)
  (for_statement)
] @local.scope
; `else` does not see what `then` declares.
(if_statement consequence: (block) @local.scope)
(elseif_statement consequence: (block) @local.scope)
(else_statement body: (block) @local.scope)
[(function_declaration) (function_definition)] @local.scope.function

; Definitions
; `local x = x()` calls the outer `x`, and so does `for x in x:children()`.
(variable_declaration
  (assignment_statement
    (variable_list
      (identifier) @local.definition))) @local.after

(variable_declaration
  (variable_list
    (identifier) @local.definition)) @local.after

; The name of a function is the scope's around it.
(function_declaration
  name: (identifier) @local.definition.outside)

(for_generic_clause
  (variable_list
    (identifier) @local.definition)) @local.after.same

(for_numeric_clause
  name: (identifier) @local.definition) @local.after.same

(parameters
  (identifier) @local.definition)

; References
(identifier) @local.reference
(assignment_statement (variable_list name: (identifier) @local.reference.write))
(dot_index_expression field: (identifier) @local.member)
(method_index_expression method: (identifier) @local.member)
((field name: (identifier) @local.member) @_field (#not-match? @_field "^\\[")) ; not `[key] = 1`
(attribute (identifier) @local.member)
(goto_statement (identifier) @local.member)
(label_statement (identifier) @local.member)
