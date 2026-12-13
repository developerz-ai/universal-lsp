; From tree-sitter/tree-sitter-embedded-template (MIT, grammar-erb in third_party/manifest.json): queries/highlights.scm.
; Copyright (c) 2018 Max Brunsfeld
; SPDX-License-Identifier: MIT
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

; Changed: a comment is a comment, its delimiters too.
(comment_directive ["<%#" "%>"] @comment)
