; Document outline for Swift (Zed capture names: @item, @name, @context).
; Authored here: the grammar's outline.scm captures whole signatures as @name.
(protocol_declaration
  "protocol" @context
  name: (type_identifier) @name) @item

(class_declaration
  declaration_kind: _ @context
  name: (_) @name) @item

(typealias_declaration
  "typealias" @context
  name: (type_identifier) @name) @item

(enum_entry
  "case" @context
  name: (simple_identifier) @name) @item

(source_file
  (function_declaration
    "func" @context
    name: (simple_identifier) @name) @item)

(class_body
  (function_declaration
    "func" @context
    name: (simple_identifier) @name) @item)

(enum_class_body
  (function_declaration
    "func" @context
    name: (simple_identifier) @name) @item)

(protocol_function_declaration
  "func" @context
  name: (simple_identifier) @name) @item

(init_declaration
  "init" @name) @item

(deinit_declaration
  "deinit" @name) @item

(subscript_declaration
  "subscript" @name) @item

(class_body
  (property_declaration
    (value_binding_pattern) @context
    name: (pattern) @name) @item)

(source_file
  (property_declaration
    (value_binding_pattern) @context
    name: (pattern) @name) @item)

(enum_class_body
  (property_declaration
    (value_binding_pattern) @context
    name: (pattern) @name) @item)

(protocol_property_declaration
  name: (pattern
    (value_binding_pattern) @context
    bound_identifier: (simple_identifier) @name)) @item

(associatedtype_declaration
  "associatedtype" @context
  name: (type_identifier) @name) @item
