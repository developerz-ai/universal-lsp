; From tree-sitter-grammars/tree-sitter-svelte (MIT, grammar-svelte in third_party/manifest.json): queries/folds.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Upstream inherits the HTML folds; they are the first three here.

[
  (element)
  (script_element)
  (style_element)
  (if_statement)
  (else_if_block)
  (else_block)
  (each_statement)
  (await_statement)
  (then_block)
  (catch_block)
  (key_statement)
  (snippet_statement)
] @fold
