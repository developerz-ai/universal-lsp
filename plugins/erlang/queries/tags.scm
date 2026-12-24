; Authored here: WhatsApp/tree-sitter-erlang ships no tags.scm.

(module_attribute
  name: (atom) @name) @definition.module

(behaviour_attribute
  name: (atom) @name) @reference.implementation

; One definition per clause group; clauses of one function are siblings.
(fun_decl
  .
  clause: (function_clause
    name: (atom) @name)) @definition.function

(record_decl
  name: (atom) @name) @definition.struct

(record_decl
  fields: (record_field
    name: (atom) @name) @definition.field)

(type_alias
  name: (type_name
    name: (atom) @name)) @definition.type

(opaque
  name: (type_name
    name: (atom) @name)) @definition.type

(callback
  fun: (atom) @name) @definition.function

(pp_define
  lhs: (macro_lhs
    name: (_) @name)) @definition.macro

; Calls, local and remote (mod:fun(...) holds a call under `fun`). The grammar
; parses a type application in a -spec or -type as a call too, so `name()`
; there is reported as a call to `name`.
(call
  expr: (atom) @name) @reference.call

(macro_call_expr
  name: (_) @name) @reference.call

(record_name
  name: (atom) @name) @reference.type
