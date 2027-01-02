; Extraction facts for Clojure, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; (ns x (:require [a.b :as b] a.c)): one import per libspec.
(list_lit
  .
  value: (kwd_lit name: (kwd_name) @_r (#eq? @_r "require"))
  value: (vec_lit
    .
    value: (sym_lit) @import.source) @import)
(list_lit
  .
  value: (kwd_lit name: (kwd_name) @_r (#eq? @_r "require"))
  value: (vec_lit
    .
    value: (sym_lit)
    .
    value: (kwd_lit name: (kwd_name) @_as (#eq? @_as "as"))
    .
    value: (sym_lit) @import.name) @import)
(list_lit
  .
  value: (kwd_lit name: (kwd_name) @_r (#eq? @_r "require"))
  value: (sym_lit) @import.source @import)

; clojure.test: (deftest name ...).
(list_lit
  .
  value: (sym_lit name: (sym_name) @_k (#eq? @_k "deftest"))
  .
  value: (sym_lit name: (sym_name) @name)) @test

; Environment variables: (System/getenv "X").
(list_lit
  .
  value: (sym_lit
    namespace: (sym_ns) @_ns (#eq? @_ns "System")
    name: (sym_name) @_f (#eq? @_f "getenv"))
  .
  value: (str_lit) @literal.env_var)

; (repo/open x) calls the `open` of repo, not this file's own.
(list_lit
  . value: (sym_lit namespace: (sym_ns) @qualifier name: (sym_name) @name)) @reference.call
