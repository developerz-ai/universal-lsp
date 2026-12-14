; Document outline for Kotlin (Zed capture names: @item, @name, @context).
(class_declaration
  ["class" "interface"] @context
  (type_identifier) @name) @item

(object_declaration
  "object" @context
  (type_identifier) @name) @item

(type_alias
  "typealias" @context
  (type_identifier) @name) @item

(enum_entry
  (simple_identifier) @name) @item

(source_file
  (function_declaration
    "fun" @context
    (simple_identifier) @name) @item)

(class_body
  (function_declaration
    "fun" @context
    (simple_identifier) @name) @item)

(enum_class_body
  (function_declaration
    "fun" @context
    (simple_identifier) @name) @item)

(secondary_constructor
  "constructor" @name) @item

; `class Line(val sku: String)` declares the property sku.
(class_parameter
  (binding_pattern_kind) @context
  (simple_identifier) @name) @item

(source_file
  (property_declaration
    (binding_pattern_kind) @context
    (variable_declaration (simple_identifier) @name)) @item)

(class_body
  (property_declaration
    (binding_pattern_kind) @context
    (variable_declaration (simple_identifier) @name)) @item)

(enum_class_body
  (property_declaration
    (binding_pattern_kind) @context
    (variable_declaration (simple_identifier) @name)) @item)
