; From tree-sitter/tree-sitter-javascript (MIT, grammar-javascript in third_party/manifest.json).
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
