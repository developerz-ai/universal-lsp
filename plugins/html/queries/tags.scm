; Authored here: tree-sitter/tree-sitter-html ships no tags.scm.
;
; An element with an `id` is the one name an HTML document defines: the target
; of `#id` links, `getElementById` and `#id` selectors. Kind: section. The
; definition is the tag, not the element: ids are one flat namespace, and an
; element inside another must not read as `outer.inner`.
(_
  (attribute
    (attribute_name) @_attr (#eq? @_attr "id")
    [
      (quoted_attribute_value (attribute_value) @name)
      (attribute_value) @name
    ])) @definition.section
