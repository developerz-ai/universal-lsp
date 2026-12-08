; Document outline for Luau (Zed capture names: @item, @name, @context).
(function_declaration
  "function" @context
  name: (_) @name) @item

(assignment_statement
  (variable_list
    .
    name: (_) @name)
  (expression_list
    .
    value: (function_definition))) @item

(type_definition
  "type" @context
  name: (identifier) @name) @item
