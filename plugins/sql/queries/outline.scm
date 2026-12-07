; Document outline for SQL (Zed capture names: @item, @name, @context).
(create_table
  (keyword_create) @context
  (keyword_table) @context
  (object_reference) @name) @item

(create_view
  (keyword_create) @context
  (keyword_view) @context
  (object_reference) @name) @item

(create_function
  (keyword_create) @context
  (keyword_function) @context
  (object_reference) @name) @item

(create_index
  (keyword_create) @context
  (keyword_index) @context
  column: (identifier) @name) @item

(column_definition
  name: (identifier) @name) @item
