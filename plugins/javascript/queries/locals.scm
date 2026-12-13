; From tree-sitter/tree-sitter-javascript (MIT, grammar-javascript in third_party/manifest.json).
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Changed: a file's own top-level names are definitions, not locals; loops, `catch`
; and lower-case JSX tags are scopes.

[
  (statement_block)
  (function_expression)
  (arrow_function)
  (function_declaration)
  (generator_function)
  (generator_function_declaration)
  (method_definition)
  (for_statement)
  (for_in_statement)
  (catch_clause)
] @local.scope

(formal_parameters (pattern/identifier) @local.definition)
(arrow_function parameter: (identifier) @local.definition)
(catch_clause parameter: (identifier) @local.definition)
(for_in_statement left: (identifier) @local.definition)
(for_statement initializer: (_ (variable_declarator name: (identifier) @local.definition)))
(statement_block
  (_ (variable_declarator name: (identifier) @local.definition)))
(switch_case (_ (variable_declarator name: (identifier) @local.definition)))
(switch_default (_ (variable_declarator name: (identifier) @local.definition)))

; No definition lists a top-level `let`, so its uses stay unresolved.
(program (lexical_declaration "let" (variable_declarator name: (identifier) @local.definition)))
(program (export_statement
  (lexical_declaration "let" (variable_declarator name: (identifier) @local.definition))))
(export_specifier alias: (identifier) @local.definition) @local.scope
; `import { a as b }` and `export { a as b } from "x"`: `a` is the other module's.
(import_specifier name: (identifier) @local.definition alias: (_)) @local.scope
(export_statement
  (export_clause (export_specifier name: (identifier) @local.definition))
  source: (_)) @local.scope

; Destructuring: `{ a, b: c, ...d }`, `[e, f = 1]`.
(shorthand_property_identifier_pattern) @local.definition
(pair_pattern value: (identifier) @local.definition)
(array_pattern (identifier) @local.definition)
(rest_pattern (identifier) @local.definition)
(assignment_pattern left: (identifier) @local.definition)

; JSX only (plugins/tsx, plugins/javascript).
; `<style>` is an element, whatever this file imports as `style`.
((jsx_opening_element name: (identifier) @local.definition) @local.scope
  (#match? @local.definition "^[a-z]"))
((jsx_closing_element name: (identifier) @local.definition) @local.scope
  (#match? @local.definition "^[a-z]"))
((jsx_self_closing_element name: (identifier) @local.definition) @local.scope
  (#match? @local.definition "^[a-z]"))
