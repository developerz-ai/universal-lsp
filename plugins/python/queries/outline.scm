; Document outline for Python (Zed capture names: @item, @name, @context).
(class_definition
  "class" @context
  name: (identifier) @name) @item

(function_definition
  "async"? @context
  "def" @context
  name: (_) @name) @item

(module
  (expression_statement
    (assignment
      left: (identifier) @name) @item))
