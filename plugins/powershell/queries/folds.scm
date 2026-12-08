; Folding ranges for PowerShell. The block-comment pattern is from
; airbus-cert/tree-sitter-powershell (MIT, grammar-powershell in third_party/manifest.json):
; queries/folds.scm; its `#region` marker pairs need start/end captures the
; engine does not fold on.
[
  (function_statement)
  (class_statement)
  (class_method_definition)
  (enum_statement)
  (param_block)
  (script_block_expression)
  (statement_block)
  (hash_literal_expression)
  (array_expression)
  (switch_statement)
  (try_statement)
] @fold

((comment) @fold
  (#match? @fold "^<#"))
