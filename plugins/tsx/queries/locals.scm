; From tree-sitter/tree-sitter-javascript and tree-sitter/tree-sitter-typescript
; (MIT, grammar-{javascript,typescript} in third_party/manifest.json): JavaScript's
; locals plus TypeScript's parameters. Copied so the plugin is self-contained;
; keep in step with the vendored grammar pins. Shared with plugins/tsx.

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

(required_parameter (identifier) @local.definition)
(optional_parameter (identifier) @local.definition)
