; From sogaiu/tree-sitter-clojure (CC0-1.0, grammar-clojure in third_party/manifest.json): queries/highlights.scm.
; SPDX-License-Identifier: CC0-1.0
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.

;; Literals

(num_lit) @number

[
  (char_lit)
  (str_lit)
] @string

[
 (bool_lit)
 (nil_lit)
] @constant.builtin

(kwd_lit) @constant

;; Comments

(comment) @comment

;; Treat quasiquotation as operators for the purpose of highlighting.

[
 "'"
 "`"
 "~"
 "@"
 "~@"
] @operator
