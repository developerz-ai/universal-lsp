; From tree-sitter-grammars/tree-sitter-objc (MIT, grammar-objc in third_party/manifest.json): queries/folds.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Upstream inherits the C folds; they are written out here
; (plugins/c/queries/folds.scm), ahead of upstream's own list.

[
  (function_definition)
  (struct_specifier)
  (union_specifier)
  (enum_specifier)
  (compound_statement)
  (initializer_list)
  (preproc_if)
  (preproc_ifdef)
  (comment)
]  @fold

[
  (class_declaration)
  (class_interface)
  (class_implementation)
  (protocol_declaration)
  (property_declaration)
  (method_declaration)
  (struct_declaration)
  (struct_declarator)
  (try_statement)
  (catch_clause)
  (finally_clause)
  (throw_statement)
  (block_literal)
  (ms_asm_block)
  (dictionary_literal)
  (array_literal)
] @fold
