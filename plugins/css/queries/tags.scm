; Authored here: tree-sitter/tree-sitter-css ships no tags.scm.
;
; CSS has no single definition site: every rule that selects a class or an id
; is one of its definitions, so each selector occurrence is one (ctags does the
; same). Class selector -> class, id selector -> constant (one element), custom
; property -> variable, @keyframes -> constant. The definition node is the name
; itself, so `.a, .b { }` and `.a.b { }` never nest one name under another.
(class_selector "." (class_name) @name @definition.class)

(id_selector (id_name) @name @definition.constant)

((declaration (property_name) @name) @definition.variable
  (#match? @name "^--"))

(keyframes_statement (keyframes_name) @name) @definition.constant

; var(--gap)
(call_expression
  (function_name) @_f (#eq? @_f "var")
  (arguments . (plain_value) @name)) @reference.read
