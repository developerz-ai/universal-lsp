; From tree-sitter-grammars/tree-sitter-toml (MIT, grammar-toml in third_party/manifest.json): queries/highlights.scm.
; Copyright (c) Ika <ikatyang@gmail.com> (https://github.com/ikatyang)
; SPDX-License-Identifier: MIT
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Changed: a key is a property, on the key alone (an inner node wins).

; Properties
;-----------

[
  (bare_key)
  (quoted_key)
] @property

; Literals
;---------

(boolean) @boolean

(comment) @comment

(string) @string

[
  (integer)
  (float)
] @number

[
  (offset_date_time)
  (local_date_time)
  (local_date)
  (local_time)
] @string.special

; Punctuation
;------------

[
  "."
  ","
] @punctuation.delimiter

"=" @operator

[
  "["
  "]"
  "[["
  "]]"
  "{"
  "}"
] @punctuation.bracket
