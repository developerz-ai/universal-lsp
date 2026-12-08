; Document outline for GDScript (Zed capture names: @item, @name, @context).
(class_name_statement
  "class_name" @context
  name: (name) @name) @item

(class_definition
  "class" @context
  name: (name) @name) @item

(function_definition
  "func" @context
  name: (name) @name) @item

(constructor_definition
  "func" @context
  "_init" @name) @item

(signal_statement
  "signal" @context
  name: (name) @name) @item

(enum_definition
  "enum" @context
  name: (name) @name) @item

(source
  (const_statement
    "const" @context
    name: (name) @name) @item)

(class_body
  (const_statement
    "const" @context
    name: (name) @name) @item)

(source
  (variable_statement
    "var" @context
    name: (name) @name) @item)

(class_body
  (variable_statement
    "var" @context
    name: (name) @name) @item)
