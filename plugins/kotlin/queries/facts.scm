; Extraction facts for Kotlin, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; import kotlin.test.Test — a package member, never a file.
(import_header (identifier) @import.source) @import

; JUnit / kotlin.test: an annotated function is a test.
(function_declaration
  (modifiers
    (annotation (user_type (type_identifier) @_a (#any-of? @_a "Test" "ParameterizedTest"))))
  (simple_identifier) @name) @test

; Environment variables: System.getenv("X").
(call_expression
  (navigation_expression
    (simple_identifier) @_s (#eq? @_s "System")
    (navigation_suffix (simple_identifier) @_g (#eq? @_g "getenv")))
  (call_suffix
    (value_arguments . (value_argument (string_literal) @literal.env_var))))
