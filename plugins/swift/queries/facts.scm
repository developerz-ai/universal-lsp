; Extraction facts for Swift, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; import Foundation — a module, never a file.
(import_declaration (identifier) @import.source) @import
; @testable import App — it shows what is internal too, which the module as the
; import's name says (no other Swift import has a name).
(import_declaration
  (modifiers (attribute (user_type (type_identifier) @_a (#eq? @_a "testable"))))
  (identifier) @import.source @import.name) @import

; XCTest: a test* method of an XCTestCase subclass.
(class_declaration
  (inheritance_specifier
    inherits_from: (user_type (type_identifier) @_b (#eq? @_b "XCTestCase")))
  body: (class_body
    (function_declaration
      name: (simple_identifier) @name (#match? @name "^test")) @test))

; Swift Testing: @Test func.
(function_declaration
  (modifiers (attribute (user_type (type_identifier) @_a (#eq? @_a "Test"))))
  name: (simple_identifier) @name) @test

; Vapor accepts one path segment with a trailing closure or a final use: handler.
(call_expression
  (navigation_expression
    target: (simple_identifier) @_r (#any-of? @_r "app" "routes" "router")
    suffix: (navigation_suffix
      suffix: (simple_identifier) @_v (#any-of? @_v "get" "post" "put" "patch" "delete")))
  (call_suffix
    [
      (value_arguments "(" . (value_argument value: (line_string_literal) @literal.route) .)
      (value_arguments
        "(" . (value_argument value: (line_string_literal) @literal.route)
        . (value_argument
            name: (value_argument_label (simple_identifier) @_use (#eq? @_use "use")))
        .)
    ]))

; Environment variables: ProcessInfo.processInfo.environment["X"], getenv("X"),
; Vapor's Environment.get("X").
(call_expression
  (navigation_expression
    target: (simple_identifier) @_v (#eq? @_v "Environment")
    suffix: (navigation_suffix suffix: (simple_identifier) @_g (#eq? @_g "get")))
  (call_suffix
    (value_arguments . (value_argument value: (line_string_literal) @literal.env_var))))
(call_expression
  (navigation_expression
    target: (navigation_expression
      suffix: (navigation_suffix suffix: (simple_identifier) @_p (#eq? @_p "processInfo")))
    suffix: (navigation_suffix suffix: (simple_identifier) @_e (#eq? @_e "environment")))
  (call_suffix
    (value_arguments . (value_argument value: (line_string_literal) @literal.env_var))))
(call_expression
  (simple_identifier) @_g (#eq? @_g "getenv")
  (call_suffix
    (value_arguments . (value_argument value: (line_string_literal) @literal.env_var))))
