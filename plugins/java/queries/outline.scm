; Document outline for Java (Zed capture names: @item, @name, @context).
(class_declaration
  "class" @context
  name: (_) @name) @item

(interface_declaration
  "interface" @context
  name: (_) @name) @item

(enum_declaration
  "enum" @context
  name: (_) @name) @item

(record_declaration
  "record" @context
  name: (_) @name) @item

(annotation_type_declaration
  "@interface" @context
  name: (_) @name) @item

(enum_constant
  name: (_) @name) @item

(method_declaration
  type: (_) @context
  name: (_) @name) @item

(constructor_declaration
  name: (_) @name) @item

(compact_constructor_declaration
  name: (_) @name) @item

(record_declaration
  parameters: (formal_parameters
    (formal_parameter
      type: (_) @context
      name: (_) @name) @item))
(record_declaration
  parameters: (formal_parameters
    (spread_parameter
      "..." @context
      (variable_declarator
        name: (_) @name)) @item))

(annotation_type_element_declaration
  type: (_) @context
  name: (_) @name) @item

(constant_declaration
  type: (_) @context
  declarator: (variable_declarator
    name: (_) @name)) @item

(field_declaration
  type: (_) @context
  declarator: (variable_declarator
    name: (_) @name)) @item
