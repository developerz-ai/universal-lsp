; Authored here: tree-sitter-grammars/tree-sitter-vue ships no tags.scm.
;
; A single-file component's own definitions come from its <script>, analysed
; by the JavaScript/TypeScript plugin (queries/injections.scm). The template
; adds two things: elements with a static `id` (as plugins/html: the tag is
; the definition, kind section), and uses of components. A PascalCase tag is a
; component by Vue's convention; a kebab-case one may equally be a custom
; element, so it is left out.
(_
  (attribute
    (attribute_name) @_attr (#eq? @_attr "id")
    (quoted_attribute_value (attribute_value) @name))) @definition.section

((start_tag (tag_name) @name) @reference.call
  (#match? @name "^[A-Z][A-Za-z0-9_]*$"))

((self_closing_tag (tag_name) @name) @reference.call
  (#match? @name "^[A-Z][A-Za-z0-9_]*$"))
