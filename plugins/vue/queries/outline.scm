; Document outline for Vue single-file components (Zed capture names: @item,
; @name, @context): the three blocks, and template elements with an id.
(script_element (start_tag (tag_name) @name)) @item

(template_element (start_tag (tag_name) @name)) @item

(style_element (start_tag (tag_name) @name)) @item

(element
  . (_
    (tag_name) @context
    (attribute
      (attribute_name) @_attr (#eq? @_attr "id")
      (quoted_attribute_value (attribute_value) @name)))) @item
