; Document outline for HTML (Zed capture names: @item, @name, @context):
; elements with an id, and the script and style blocks.
(element
  . (_
    (tag_name) @context
    (attribute
      (attribute_name) @_attr (#eq? @_attr "id")
      (quoted_attribute_value (attribute_value) @name)))) @item

(script_element (start_tag (tag_name) @name)) @item

(style_element (start_tag (tag_name) @name)) @item
