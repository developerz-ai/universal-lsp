; Document outline for Erlang (Zed capture names: @item, @name, @context).
(module_attribute
  "module" @context
  name: (atom) @name) @item

(record_decl
  "record" @context
  name: (atom) @name) @item

(type_alias
  "type" @context
  name: (type_name
    name: (atom) @name)) @item

(opaque
  "opaque" @context
  name: (type_name
    name: (atom) @name)) @item

(pp_define
  "define" @context
  lhs: (macro_lhs
    name: (_) @name)) @item

(fun_decl
  .
  clause: (function_clause
    name: (atom) @name)) @item
