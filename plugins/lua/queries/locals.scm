; From tree-sitter-grammars/tree-sitter-lua (MIT, grammar-lua in third_party/manifest.json).
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.

; Scopes
[
  (chunk)
  (do_statement)
  (while_statement)
  (repeat_statement)
  (if_statement)
  (for_statement)
] @local.scope
[(function_declaration) (function_definition)] @local.scope.function

; Definitions
; `local x = x()` calls the outer `x`.
(variable_declaration
  (assignment_statement
    (variable_list
      (identifier) @local.definition))) @local.after

(variable_declaration
  (variable_list
    (identifier) @local.definition)) @local.after

(function_declaration
  name: (identifier) @local.definition)

(for_generic_clause
  (variable_list
    (identifier) @local.definition))

(for_numeric_clause
  name: (identifier) @local.definition)

(parameters
  (identifier) @local.definition)

; References
(identifier) @local.reference
