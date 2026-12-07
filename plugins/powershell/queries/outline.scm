; Document outline for PowerShell (Zed capture names: @item, @name, @context).
(function_statement
  [
    "function"
    "filter"
  ] @context
  (function_name) @name) @item

(class_statement
  (simple_name) @name) @item

(class_method_definition
  (simple_name) @name) @item

(class_property_definition
  (variable) @name) @item

(enum_statement
  (simple_name) @name) @item
