; Extraction facts for Scala, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

(package_clause name: (package_identifier) @file.package !body)
; Its paths are read from the statement: no node spans one.
(import_declaration) @import

; `extends shop.Till`, `extends shop.Rack[Int]`: tags.scm has the names nothing is before.
(extends_clause
  [
    (stable_type_identifier (type_identifier) @name .)
    (generic_type . (stable_type_identifier (type_identifier) @name .))
  ]) @reference.inherit

; `functions.pick(1)` and `functions(1)` of a variable: no object or method of its name.
(field_expression value: (identifier) @reference.local)
(call_expression function: (identifier) @reference.local)

; ScalaTest / MUnit: test("name") { ... }, it("name") { ... },
; describe("name") { ... }.
(call_expression
  function: (call_expression
    function: (identifier) @_f (#any-of? @_f "test" "it")
    arguments: (arguments . (string) @name))
  arguments: (block)) @test
(call_expression
  function: (call_expression
    function: (identifier) @_f (#eq? @_f "describe")
    arguments: (arguments . (string) @name))
  arguments: (block)) @test.suite

; Environment variables: sys.env("X"), sys.env.get("X"),
; sys.env.getOrElse("X", d), System.getenv("X").
(call_expression
  function: (field_expression
    value: (identifier) @_s (#eq? @_s "sys")
    field: (identifier) @_e (#eq? @_e "env"))
  arguments: (arguments . (string) @literal.env_var))
(call_expression
  function: (field_expression
    value: (field_expression
      value: (identifier) @_s (#eq? @_s "sys")
      field: (identifier) @_e (#eq? @_e "env"))
    field: (identifier) @_g (#any-of? @_g "get" "getOrElse"))
  arguments: (arguments . (string) @literal.env_var))
(call_expression
  function: (field_expression
    value: (identifier) @_s (#eq? @_s "System")
    field: (identifier) @_g (#eq? @_g "getenv"))
  arguments: (arguments . (string) @literal.env_var))

; `a + b`, `till(0)`, `till(0) = 1`, `case Till(n)` and `-till` name none of these.
([(function_definition name: (operator_identifier) @definition.implicit)
  (function_declaration name: (operator_identifier) @definition.implicit)])
([(function_definition name: (identifier) @definition.implicit)
  (function_declaration name: (identifier) @definition.implicit)]
  (#match? @definition.implicit "^(apply|unapply|unapplySeq|update|unary_.*)$"))

; What starts a program: `def main(args: Array[String])` of an object or of no class, and of a trait
; or an abstract class, from which an object has it.
([
  (compilation_unit (function_definition
    name: (identifier) @definition.implicit
    parameters: (parameters) @_takes))
  (object_definition body: (template_body (function_definition
    name: (identifier) @definition.implicit
    parameters: (parameters) @_takes)))
  (trait_definition body: (template_body (function_definition
    name: (identifier) @definition.implicit
    parameters: (parameters) @_takes)))
  (class_definition (modifiers "abstract") body: (template_body (function_definition
    name: (identifier) @definition.implicit
    parameters: (parameters) @_takes)))
  ]
  (#eq? @definition.implicit "main")
  (#match? @_takes "^\\(\\s*[^\\s:]+\\s*:\\s*Array\\s*\\[\\s*(java\\.lang\\.)?String\\s*\\]\\s*\\)$"))
