; Authored here: virchau13/tree-sitter-astro ships no tags.scm.
;
; A page's own definitions come from its frontmatter and <script>, analysed by
; the TypeScript plugin (queries/injections.scm). The markup adds two things:
; elements with a static `id` (as plugins/html: the tag is the definition, kind
; section), and uses of components, which Astro spells with a capital first
; letter (`<Foo.Bar>` is left out: it names a member, not a binding).
(_
  (attribute
    (attribute_name) @_attr (#eq? @_attr "id")
    (quoted_attribute_value (attribute_value) @name))) @definition.section

((start_tag (tag_name) @name) @reference.call
  (#match? @name "^[A-Z][A-Za-z0-9_]*$"))

((self_closing_tag (tag_name) @name) @reference.call
  (#match? @name "^[A-Z][A-Za-z0-9_]*$"))
