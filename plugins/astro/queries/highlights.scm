; From virchau13/tree-sitter-astro (MIT, grammar-astro in third_party/manifest.json): queries/highlights.scm.
; Copyright (c) 2022 Vir Chaudhury
; SPDX-License-Identifier: MIT
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.

(tag_name) @tag
(erroneous_end_tag_name) @tag.error
(doctype) @constant
(attribute_name) @attribute
(attribute_value) @string
(comment) @comment

[
  "<"
  ">"
  "</"
] @punctuation.bracket
