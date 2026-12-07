; Extraction facts for Julia, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; include("file.jl") names a file. using / import name packages or modules
; and stay unresolved; each module of `using A, B` is its own import.
(call_expression
  .
  (identifier) @_f (#eq? @_f "include")
  (argument_list . (string_literal (content) @import.source))) @import
(using_statement
  (identifier) @import.source @import)
(import_statement
  (identifier) @import.source @import)
(selected_import
  .
  (identifier) @import.source) @import
(selected_import
  .
  (identifier)
  (identifier) @import.name) @import

; Test stdlib: @testset "name" begin ... end
(macrocall_expression
  (macro_identifier (identifier) @_m (#eq? @_m "testset"))
  (macro_argument_list . (string_literal (content) @name))) @test.suite

; Environment variables: ENV["X"], get(ENV, "X", default), haskey(ENV, "X").
; Neither is a call that names the variable first, so there is no
; string_literals row for them.
(index_expression
  .
  (identifier) @_e (#eq? @_e "ENV")
  (vector_expression . (string_literal) @literal.env_var))
(call_expression
  .
  (identifier) @_f (#any-of? @_f "get" "haskey")
  (argument_list
    .
    (identifier) @_e (#eq? @_e "ENV")
    .
    (string_literal) @literal.env_var))
