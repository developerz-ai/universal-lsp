; Extraction facts for Kotlin, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

(package_header (identifier) @file.package)

; import kotlin.test.Test binds Test. `import a.b.*` binds nothing by name, and
; `import a.b.C as D` binds D to what C is (left unbound: unknown, not wrong).
(import_header (identifier) @import.source) @import
(import_header (identifier (simple_identifier) @import.name .) .) @import
(import_header (identifier) (wildcard_import) @import.wildcard) @import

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

; Routes. Spring: @GetMapping("/users/{id}"), @RequestMapping("/users").
(annotation
  (constructor_invocation
    (user_type
      (type_identifier) @_a
        (#any-of? @_a "GetMapping" "PostMapping" "PutMapping" "PatchMapping" "DeleteMapping"
                      "RequestMapping"))
    (value_arguments . (value_argument (string_literal) @literal.route))))
; Ktor: get("/users/{id}") { ... } with a trailing lambda handler.
(call_expression
  (simple_identifier) @_v (#any-of? @_v "get" "post" "put" "patch" "delete" "route")
  (call_suffix
    (value_arguments . (value_argument (string_literal) @literal.route))
    (annotated_lambda)))
