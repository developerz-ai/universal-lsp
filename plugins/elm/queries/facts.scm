; Extraction facts for Elm, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

(import_clause
  moduleName: (upper_case_qid) @import.source) @import
(import_clause
  asClause: (as_clause
    name: (upper_case_identifier) @import.name)) @import
(import_clause
  exposing: (exposing_list
    [
      (exposed_value (lower_case_identifier) @import.name)
      (exposed_type (upper_case_identifier) @import.name)
    ])) @import

; elm-test: describe "..." [ ... ] / test "..." <| \_ -> ...
(function_call_expr
  target: (value_expr
    name: (value_qid (lower_case_identifier) @_f) (#eq? @_f "describe"))
  .
  arg: (string_constant_expr) @name) @test.suite
(function_call_expr
  target: (value_expr
    name: (value_qid (lower_case_identifier) @_f) (#any-of? @_f "test" "fuzz" "todo"))
  .
  arg: (string_constant_expr) @name) @test

; A program starts with it.
(file
  (value_declaration
    (function_declaration_left . (lower_case_identifier) @definition.implicit))
  (#eq? @definition.implicit "main"))
