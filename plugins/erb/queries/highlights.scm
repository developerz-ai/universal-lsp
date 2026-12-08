; From tree-sitter/tree-sitter-embedded-template (MIT, grammar-erb in third_party/manifest.json): queries/highlights.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.

(comment_directive) @comment

[
  "<%#"
  "<%"
  "<%="
  "<%_"
  "<%-"
  "%>"
  "-%>"
  "_%>"
] @keyword
