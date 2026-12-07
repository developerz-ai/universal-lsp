; From tree-sitter/tree-sitter-embedded-template (MIT, third_party/grammars/erb/LICENSE): queries/highlights.scm.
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
