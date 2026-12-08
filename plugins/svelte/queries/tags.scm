; Authored here: tree-sitter-grammars/tree-sitter-svelte ships no tags.scm.
;
; A component's own definitions come from its <script>, analysed by the
; JavaScript/TypeScript plugin (queries/injections.scm). The markup adds two
; things: elements with a static `id` (as plugins/html: the tag is the
; definition, kind section), and uses of components, which Svelte spells with
; a capital first letter.
((_
  (attribute
    (attribute_name) @_attr (#eq? @_attr "id")
    (quoted_attribute_value (attribute_value) @name))) @definition.section
  (#not-match? @name "[{]"))

((start_tag (tag_name) @name) @reference.call
  (#match? @name "^[A-Z][A-Za-z0-9_]*$"))

((self_closing_tag (tag_name) @name) @reference.call
  (#match? @name "^[A-Z][A-Za-z0-9_]*$"))
