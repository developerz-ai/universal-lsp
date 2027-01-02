; Extraction facts for OCaml, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; open Foo names a module; which file defines it is dune's business, so the
; import is recorded and left unresolved.
(open_module
  module: (module_path) @import.source) @import

; Environment variables: Sys.getenv "X", Sys.getenv_opt "X".
(application_expression
  function: (value_path
    (module_path (module_name) @_m (#eq? @_m "Sys"))
    (value_name) @_f (#any-of? @_f "getenv" "getenv_opt"))
  .
  argument: (string) @literal.env_var)

; file#shut is a method of file, and no function of this file's own called `shut`.
(method_invocation (_) @qualifier "#" (method_name) @name) @reference.call
