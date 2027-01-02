; Document outline for Julia (Zed capture names: @item, @name, @context).
(module_definition
  "module" @context
  name: (identifier) @name) @item

(function_definition
  "function" @context
  (signature) @name) @item

(assignment
  . [
    (call_expression) @name
    (typed_expression . (call_expression)) @name
    (where_expression) @name
  ]) @item

(macro_definition
  "macro" @context
  (signature) @name) @item

(struct_definition
  "mutable"? @context
  "struct" @context
  (type_head) @name) @item

(abstract_definition
  "abstract" @context
  "type" @context
  (type_head) @name) @item

(const_statement
  "const" @context
  (assignment . (identifier) @name)) @item
