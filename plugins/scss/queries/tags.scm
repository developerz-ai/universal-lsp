; Authored here: serenadeai/tree-sitter-scss ships no tags.scm.
;
; As in plugins/css: every rule that selects a class or an id is one of its
; definitions, and the definition node is the name itself. Class selector ->
; class, id selector -> constant, `$var:` and custom property -> variable,
; @mixin / @function -> function, %placeholder -> class, @keyframes -> constant.
;
; Only a rule's selectors define, up to three combinators deep (deeper ones
; are left out): `@extend .muted` is a reference. `&--paid` has no "." and
; spells no class name of its own, so it defines nothing.
(selectors (class_selector "." (class_name) @name @definition.class))
(selectors (_ (class_selector "." (class_name) @name @definition.class)))
(selectors (_ (_ (class_selector "." (class_name) @name @definition.class))))
(selectors (_ (_ (_ (class_selector "." (class_name) @name @definition.class)))))

(selectors (id_selector (id_name) @name @definition.constant))
(selectors (_ (id_selector (id_name) @name @definition.constant)))
(selectors (_ (_ (id_selector (id_name) @name @definition.constant))))
(selectors (_ (_ (_ (id_selector (id_name) @name @definition.constant)))))

(declaration (variable_name) @name) @definition.variable

((declaration (property_name) @name) @definition.variable
  (#match? @name "^--"))

(mixin_statement (name) @name) @definition.function

(function_statement (name) @name) @definition.function

(placeholder (name) @name) @definition.class

(keyframes_statement (keyframes_name) @name) @definition.constant

(include_statement (identifier) @name) @reference.call

(call_expression (function_name) @name) @reference.call

(variable_value) @name @reference.read

(extend_statement (class_selector "." (class_name) @name)) @reference.inherit
