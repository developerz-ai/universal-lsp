; Extraction facts for Swift, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; import Foundation — a module, never a file.
(import_declaration (identifier) @import.source) @import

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

; Routes. Vapor: app.get("health") { req in ... }, one path segment only.
(call_expression
  (navigation_expression
    target: (simple_identifier) @_r (#any-of? @_r "app" "routes" "router")
    suffix: (navigation_suffix
      suffix: (simple_identifier) @_v (#any-of? @_v "get" "post" "put" "patch" "delete")))
  (call_suffix
    (value_arguments "(" . (value_argument value: (line_string_literal) @literal.route) .)))

; Environment variables: ProcessInfo.processInfo.environment["X"], getenv("X").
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
