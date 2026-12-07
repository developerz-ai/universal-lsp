; Document outline for Elm (Zed capture names: @item, @name, @context).
(type_declaration
  (type) @context
  name: (upper_case_identifier) @name) @item

(type_alias_declaration
  (type) @context
  (alias) @context
  name: (upper_case_identifier) @name) @item

(type_declaration
  unionVariant: (union_variant
    name: (upper_case_identifier) @name) @item)

(port_annotation
  (port) @context
  name: (lower_case_identifier) @name) @item

(file
  (value_declaration
    (function_declaration_left
      .
      (lower_case_identifier) @name)) @item)
