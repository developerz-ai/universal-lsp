; From tree-sitter/tree-sitter-javascript and tree-sitter/tree-sitter-typescript
; (MIT, grammar-{javascript,typescript} in third_party/manifest.json): JavaScript's
; locals plus TypeScript's parameters. Copied so the plugin is self-contained;
; keep in step with the vendored grammar pins. Shared with plugins/tsx.
; Changed: a file's own top-level names are definitions, not locals; loops, `catch`
; and lower-case JSX tags are scopes; a `var` belongs to its function.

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
  (switch_body)
] @local.scope
; What a `var` in them belongs to.
[
  (arrow_function) @local.scope.function ; `() => run()` has no block
  (function_expression body: (statement_block) @local.scope.function)
  (arrow_function body: (statement_block) @local.scope.function)
  (function_declaration body: (statement_block) @local.scope.function)
  (generator_function body: (statement_block) @local.scope.function)
  (generator_function_declaration body: (statement_block) @local.scope.function)
  (method_definition body: (statement_block) @local.scope.function)
  (class_static_block body: (statement_block) @local.scope.function)
  (internal_module body: (statement_block) @local.scope.function)
  (module body: (statement_block) @local.scope.function)
]

(arrow_function parameter: (identifier) @local.definition)
(catch_clause parameter: (identifier) @local.definition)
; `for (x of all)` assigns an `x` there is.
(for_in_statement kind: _ left: (identifier) @local.definition)
(for_statement initializer: (_ (variable_declarator name: (identifier) @local.definition)))
(statement_block
  (_ (variable_declarator name: (identifier) @local.definition)))
(switch_case (_ (variable_declarator name: (identifier) @local.definition)))
(switch_default (_ (variable_declarator name: (identifier) @local.definition)))
; `if (ok) { var run = pick(); }`: the whole function has `run`, not the block.
(if_statement (variable_declaration (variable_declarator name: (identifier) @local.definition)))
(else_clause (variable_declaration (variable_declarator name: (identifier) @local.definition)))
(while_statement (variable_declaration (variable_declarator name: (identifier) @local.definition)))
(do_statement (variable_declaration (variable_declarator name: (identifier) @local.definition)))
(for_statement (variable_declaration (variable_declarator name: (identifier) @local.definition)))
(for_in_statement (variable_declaration (variable_declarator name: (identifier) @local.definition)))
(variable_declaration (variable_declarator name: (_) @local.hoisted))
(for_in_statement kind: "var" left: (_) @local.hoisted)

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

; TypeScript: a signature's parameters are its own.
[
  (function_type)
  (constructor_type)
  (function_signature)
  (method_signature)
  (abstract_method_signature)
  (call_signature)
  (construct_signature)
] @local.scope
(required_parameter pattern: (identifier) @local.definition)
(optional_parameter pattern: (identifier) @local.definition)
(index_signature name: (identifier) @local.definition) @local.scope

; JSX only (plugins/tsx, plugins/javascript).
; `<style>` is an element, whatever this file imports as `style`.
((jsx_opening_element name: (identifier) @local.definition) @local.scope
  (#match? @local.definition "^[a-z]"))
((jsx_closing_element name: (identifier) @local.definition) @local.scope
  (#match? @local.definition "^[a-z]"))
((jsx_self_closing_element name: (identifier) @local.definition) @local.scope
  (#match? @local.definition "^[a-z]"))
