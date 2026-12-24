; From phoenixframework/tree-sitter-heex (MIT, grammar-heex in third_party/manifest.json): queries/highlights.scm.
; Copyright (c) 2022 Connor Lay
; SPDX-License-Identifier: MIT
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Changed: of a directive the delimiters alone are keywords, what is between them is Elixir's
; (queries/injections.scm); a syntax error has no colour.

[
  "<"
  "<!"
  "</"
  "<:"
  "</:"
  ">"
  "/>"
  "{"
  "}"
] @punctuation.bracket

[
  "<%"
  "<%="
  "<%%"
  "<%%="
  "%>"
] @keyword

(comment) @comment

"=" @operator

(entity) @string.special

(doctype) @constant

[
  (tag_name)
  (slot_name)
] @tag

(component_name
  [
    (module) @module
    (function) @function
    "." @punctuation.delimiter
  ])

(attribute_name) @attribute

(special_attribute_name) @keyword

[
  (attribute_value)
  (quoted_attribute_value)
] @string
