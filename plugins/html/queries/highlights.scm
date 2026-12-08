; From tree-sitter/tree-sitter-html (MIT, grammar-html in third_party/manifest.json): queries/highlights.scm.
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
  "/>"
] @punctuation.bracket
