; Authored here: savetheclocktower/tree-sitter-scss ships no tags.scm.
;
; As in plugins/css: every rule that selects a class or an id is one of its
; definitions, and the definition node is the name itself. Class selector ->
; class, id selector -> constant, `$var:` and custom property -> variable,
; @mixin / @function -> function, %placeholder -> class, @keyframes -> constant.
;
; Only a rule's selectors define, up to three combinators deep (deeper ones
; are left out): `@extend .muted` is a reference. `&--paid` has no "." and
; spells no class name of its own, so it defines nothing, and nor does one that is put
; together when the sheet is compiled (`.gap-#{$size}`).
((selectors (class_selector "." (class_name) @name @definition.class))
  (#not-match? @name "[{]"))
((selectors (_ (class_selector "." (class_name) @name @definition.class)))
  (#not-match? @name "[{]"))
((selectors (_ (_ (class_selector "." (class_name) @name @definition.class))))
  (#not-match? @name "[{]"))
((selectors (_ (_ (_ (class_selector "." (class_name) @name @definition.class)))))
  (#not-match? @name "[{]"))

((selectors (id_selector (id_name) @name @definition.constant))
  (#not-match? @name "[{]"))
((selectors (_ (id_selector (id_name) @name @definition.constant)))
  (#not-match? @name "[{]"))
((selectors (_ (_ (id_selector (id_name) @name @definition.constant))))
  (#not-match? @name "[{]"))
((selectors (_ (_ (_ (id_selector (id_name) @name @definition.constant)))))
  (#not-match? @name "[{]"))

(declaration (variable_name) @name) @definition.variable

((declaration (property_name) @name) @definition.variable
  (#match? @name "^--"))

(mixin_statement (name) @name) @definition.function

(function_statement (name) @name) @definition.function

((placeholder (placeholder_selector (placeholder_name) @name)) @definition.class
  (#not-match? @name "[{]"))

((keyframes_statement (keyframes_name) @name) @definition.constant
  (#not-match? @name "[{]"))

(include_statement (mixin_name) @name) @reference.call

(call_expression (function_name) @name) @reference.call

(variable_value) @name @reference.read

(extend_statement (class_selector "." (class_name) @name)) @reference.inherit

(extend_statement (placeholder_selector (placeholder_name) @name)) @reference.inherit
