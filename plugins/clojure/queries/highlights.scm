; From sogaiu/tree-sitter-clojure (CC0-1.0, third_party/grammars/clojure/LICENSE): queries/highlights.scm.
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
