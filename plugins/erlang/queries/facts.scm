; Extraction facts for Erlang, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; -include("x.hrl"). resolves to a file; -include_lib names an OTP
; application, not a path, and stays out.
(pp_include
  file: (string) @import.source) @import

; EUnit: name_test() and the generator form name_test_().
((fun_decl
  .
  clause: (function_clause
    name: (atom) @name)) @test
  (#match? @name "_test_?$"))

; Environment variables: os:getenv("X").
(remote
  module: (remote_module
    module: (atom) @_m (#eq? @_m "os"))
  fun: (call
    expr: (atom) @_f (#eq? @_f "getenv")
    args: (expr_args . (string) @literal.env_var)))
