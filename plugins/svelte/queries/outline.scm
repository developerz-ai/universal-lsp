; Document outline for Svelte components (Zed capture names: @item, @name,
; @context): the script and style blocks, and elements with an id.
(script_element (start_tag (tag_name) @name)) @item

(style_element (start_tag (tag_name) @name)) @item

(element
  . (_
    (tag_name) @context
    (attribute
      (attribute_name) @_attr (#eq? @_attr "id")
      (quoted_attribute_value (attribute_value) @name)))) @item
