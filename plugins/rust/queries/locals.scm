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
; A name in a pattern is a binding unless it starts with a capital: `None` and
; `Empty` name a variant or a constant, and the grammar gives both the same
; node. `élément` is a binding.
((match_pattern (identifier) @local.definition) (#not-match? @local.definition "^[A-Z]"))
((tuple_struct_pattern (identifier) @local.definition) (#not-match? @local.definition "^[A-Z]"))
(field_pattern name: (shorthand_field_identifier) @local.definition)
(field_pattern pattern: (identifier) @local.definition)
(mut_pattern (identifier) @local.definition)
(ref_pattern (identifier) @local.definition)
(reference_pattern (identifier) @local.definition)
(captured_pattern . (identifier) @local.definition)
(slice_pattern (identifier) @local.definition)
((or_pattern (identifier) @local.definition) (#not-match? @local.definition "^[A-Z]"))
(let_condition pattern: (identifier) @local.definition)

(identifier) @local.reference
