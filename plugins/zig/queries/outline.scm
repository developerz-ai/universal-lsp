; Document outline for Zig (Zed capture names: @item, @name, @context).
(function_declaration
  "pub"? @context
  "fn" @context
  name: (identifier) @name) @item

(variable_declaration
  "pub"? @context
  "const" @context
  (identifier) @name
  [
    (struct_declaration)
    (enum_declaration)
    (union_declaration)
    (opaque_declaration)
    (error_set_declaration)
  ]) @item

(container_field
  name: (identifier) @name) @item

(test_declaration
  "test" @context
  (string) @name) @item
