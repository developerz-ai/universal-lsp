; From tree-sitter/tree-sitter-json (MIT, third_party/grammars/json/LICENSE): queries/highlights.scm.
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
