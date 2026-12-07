; From tree-sitter/tree-sitter-javascript (MIT, third_party/grammars/javascript/LICENSE).
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.

[
  (statement_block)
  (function_expression)
  (arrow_function)
  (function_declaration)
  (method_definition)
] @local.scope

(pattern/identifier) @local.definition

(variable_declarator
  name: (identifier) @local.definition)

(identifier) @local.reference
