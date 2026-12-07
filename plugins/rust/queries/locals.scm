; Scopes and local bindings for Rust.

[
  (source_file)
  (mod_item)
  (impl_item)
  (trait_item)
  (function_item)
  (closure_expression)
  (block)
  (for_expression)
  (match_arm)
] @local.scope

(parameter pattern: (identifier) @local.definition)
(closure_parameters (identifier) @local.definition)
(let_declaration pattern: (identifier) @local.definition)
(tuple_pattern (identifier) @local.definition)
(for_expression pattern: (identifier) @local.definition)
(match_pattern (identifier) @local.definition)
(let_condition pattern: (identifier) @local.definition)

(identifier) @local.reference
