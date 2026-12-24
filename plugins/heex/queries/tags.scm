; Authored here: phoenixframework/tree-sitter-heex ships no tags.scm.
;
; A template defines elements with a static `id` (as plugins/html: the tag is the definition,
; kind section), and calls function components: `<.card>` one in scope, `<Layouts.app>` one of
; a module. The end tag calls nothing again. A component's `id` is an argument: as a
; definition it would be the caller of the component around it.
(start_tag
  (attribute
    (attribute_name) @_attr (#eq? @_attr "id")
    (quoted_attribute_value (attribute_value) @name))) @definition.section

(self_closing_tag
  (attribute
    (attribute_name) @_attr (#eq? @_attr "id")
    (quoted_attribute_value (attribute_value) @name))) @definition.section

(start_component (component_name (function) @name)) @reference.call

(self_closing_component (component_name (function) @name)) @reference.call
