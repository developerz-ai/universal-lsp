; Document outline for Objective-C (Zed capture names: @item, @name, @context).
(class_interface
  "@interface" @context
  .
  (identifier) @name) @item

(class_implementation
  "@implementation" @context
  .
  (identifier) @name) @item

(protocol_declaration
  "@protocol" @context
  .
  (identifier) @name) @item

(method_declaration
  (method_type)
  .
  (identifier) @name) @item

(method_definition
  (method_type)
  .
  (identifier) @name) @item

(property_declaration
  "@property" @context
  (struct_declaration
    (struct_declarator
      [
        (identifier) @name
        (pointer_declarator declarator: (identifier) @name)
      ]))) @item

(function_definition
  declarator: (function_declarator declarator: (identifier) @name)) @item

(function_definition
  declarator: (pointer_declarator
    declarator: (function_declarator declarator: (identifier) @name))) @item

(type_definition
  "typedef" @context
  declarator: (type_identifier) @name) @item
