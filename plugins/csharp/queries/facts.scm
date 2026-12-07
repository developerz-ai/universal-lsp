; Extraction facts for C#, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; using System.Collections.Generic; — a namespace, never a file.
(using_directive
  [(identifier) (qualified_name)] @import.source) @import

; xUnit / NUnit / MSTest: an attributed method is a test.
(method_declaration
  (attribute_list
    (attribute name: (identifier) @_a (#any-of? @_a "Fact" "Theory" "Test" "TestCase" "TestMethod")))
  name: (identifier) @name) @test

; Environment variables: Environment.GetEnvironmentVariable("X").
(invocation_expression
  function: (member_access_expression
    expression: (identifier) @_e (#eq? @_e "Environment")
    name: (identifier) @_g (#eq? @_g "GetEnvironmentVariable"))
  arguments: (argument_list . (argument (string_literal) @literal.env_var)))
