; Document outline for HEEx (Zed capture names: @item, @name, @context): the components a
; template is made of, its slots, and elements with an id.
(component (start_component (component_name) @name)) @item

(self_closing_component (component_name) @name) @item

(slot (start_slot (slot_name) @name)) @item

(self_closing_slot (slot_name) @name) @item

(tag
  . (_
    (tag_name) @context
    (attribute
      (attribute_name) @_attr (#eq? @_attr "id")
      (quoted_attribute_value (attribute_value) @name)))) @item
