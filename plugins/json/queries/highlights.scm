; From tree-sitter/tree-sitter-json (MIT, grammar-json in third_party/manifest.json): queries/highlights.scm.
; Copyright (c) 2014 Max Brunsfeld
; SPDX-License-Identifier: MIT
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Changed: keys come after strings (the last pattern wins).

(string) @string

(pair
  key: (_) @string.special.key)

(number) @number

[
  (null)
  (true)
  (false)
] @constant.builtin

(escape_sequence) @escape

(comment) @comment
