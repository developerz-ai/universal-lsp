; Extraction facts for R, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; source("R/helpers.R") names a file; library(pkg) / require(pkg) name an
; installed package and stay unresolved.
(call
  function: (identifier) @_f (#eq? @_f "source")
  arguments: (arguments
    .
    argument: (argument
      value: (string content: (string_content) @import.source)))) @import
(call
  function: (identifier) @_f (#any-of? @_f "library" "require" "requireNamespace")
  arguments: (arguments
    .
    argument: (argument
      value: [
        (identifier) @import.source
        (string content: (string_content) @import.source)
      ]))) @import

; testthat: describe("...", { ... }) / test_that("...", { ... }) / it("...", { ... })
(call
  function: (identifier) @_f (#eq? @_f "describe")
  arguments: (arguments
    .
    argument: (argument
      value: (string content: (string_content) @name)))) @test.suite
(call
  function: (identifier) @_f (#any-of? @_f "test_that" "it")
  arguments: (arguments
    .
    argument: (argument
      value: (string content: (string_content) @name)))) @test

; Environment variables: Sys.getenv("X").
(call
  function: (identifier) @_f (#eq? @_f "Sys.getenv")
  arguments: (arguments
    .
    argument: (argument
      value: (string) @literal.env_var)))
