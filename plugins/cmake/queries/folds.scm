; From uyha/tree-sitter-cmake (MIT, grammar-cmake in third_party/manifest.json): queries/folds.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.

[
  (if_condition)
  (foreach_loop)
  (while_loop)
  (function_def)
  (macro_def)
  (block_def)
] @fold
