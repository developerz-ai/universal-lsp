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

; `Base.getindex(t::Till, i) = ...` and `function Base.getindex(...)` of a function of Base:
; `till[1]` runs it. `Base.:+(a::Till, b::Till) = ...` is an operator. It is every function of Base and
; no list of them: which its own code calls, as `print` does `show`, no query knows, and by another
; name it is none of Base's.
(function_definition
  (signature [
    (call_expression . [
      (operator) @name @definition.implicit
      (field_expression (quote_expression (operator) @name @definition.implicit) .)])
    (typed_expression . (call_expression . [
      (operator) @name @definition.implicit
      (field_expression (quote_expression (operator) @name @definition.implicit) .)]))
    (where_expression . (call_expression . [
      (operator) @name @definition.implicit
      (field_expression (quote_expression (operator) @name @definition.implicit) .)]))
    (where_expression . (typed_expression . (call_expression . [
      (operator) @name @definition.implicit
      (field_expression (quote_expression (operator) @name @definition.implicit) .)])))
  ])) @definition.function
(assignment
  . [
    (call_expression . [
      (operator) @name @definition.implicit
      (field_expression (quote_expression (operator) @name @definition.implicit) .)])
    (typed_expression . (call_expression . [
      (operator) @name @definition.implicit
      (field_expression (quote_expression (operator) @name @definition.implicit) .)]))
    (where_expression . (call_expression . [
      (operator) @name @definition.implicit
      (field_expression (quote_expression (operator) @name @definition.implicit) .)]))
    (where_expression . (typed_expression . (call_expression . [
      (operator) @name @definition.implicit
      (field_expression (quote_expression (operator) @name @definition.implicit) .)])))
  ]) @definition.function
(call_expression
  . (field_expression value: (identifier) @_base (identifier) @definition.implicit .)
  (#eq? @_base "Base"))

; A module that is loaded runs its `__init__`.
((function_definition
  (signature (call_expression . (identifier) @definition.implicit)))
  (#eq? @definition.implicit "__init__"))
