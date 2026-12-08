; From tree-sitter-grammars/tree-sitter-luau (MIT, grammar-luau in third_party/manifest.json): queries/folds.scm.
; Upstream is `(object_type) @fold` on top of an inherited Lua query; the Lua
; part (plugins/lua/queries/folds.scm) is written out here.
[
  (do_statement)
  (while_statement)
  (repeat_statement)
  (if_statement)
  (for_statement)
  (function_declaration)
  (function_definition)
  (table_constructor)
  (object_type)
] @fold
