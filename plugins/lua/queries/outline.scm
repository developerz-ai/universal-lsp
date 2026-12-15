; Document outline for Lua (Zed capture names: @item, @name, @context).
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

(chunk
  (variable_declaration
    "local" @context
    (assignment_statement
      (variable_list
        .
        name: (identifier) @name)
      (expression_list
        .
        value: [(table_constructor) (string) (number) (true) (false)]))) @item)

; `LIMIT = 8` and `M.version = "1.0"` declare; `n = 1` after `local n = 0`
; writes a local and is no entry.
((chunk
  (assignment_statement
    (variable_list
      .
      name: (identifier) @name)
    (expression_list
      .
      value: [(table_constructor) (string) (number) (true) (false)])) @item)
  (#is-not? local))

(chunk
  (assignment_statement
    (variable_list
      .
      name: (dot_index_expression) @name)
    (expression_list
      .
      value: [(table_constructor) (string) (number) (true) (false)])) @item)
