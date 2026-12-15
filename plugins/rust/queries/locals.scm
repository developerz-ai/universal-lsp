; Scopes and local bindings for Rust.

[
  (source_file)
  (mod_item)
  (impl_item)
  (trait_item)
  (function_item)
  (function_signature_item)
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
; A pattern's lowercase names are bindings; `None` and `Empty` name a variant
; or a constant (the grammar gives both the same node).
((match_pattern (identifier) @local.definition) (#match? @local.definition "^[a-z_]"))
((tuple_struct_pattern (identifier) @local.definition) (#match? @local.definition "^[a-z_]"))
(field_pattern name: (shorthand_field_identifier) @local.definition)
(field_pattern pattern: (identifier) @local.definition)
(mut_pattern (identifier) @local.definition)
(ref_pattern (identifier) @local.definition)
(reference_pattern (identifier) @local.definition)
(captured_pattern . (identifier) @local.definition)
(slice_pattern (identifier) @local.definition)
((or_pattern (identifier) @local.definition) (#match? @local.definition "^[a-z_]"))
(let_condition pattern: (identifier) @local.definition)

(identifier) @local.reference
