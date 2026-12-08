; From tree-sitter/tree-sitter-json (MIT, grammar-json in third_party/manifest.json): queries/highlights.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.

(pair
  key: (_) @string.special.key)

(string) @string

(number) @number

[
  (null)
  (true)
  (false)
] @constant.builtin

(escape_sequence) @escape

(comment) @comment
