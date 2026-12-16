; Extraction facts for Kotlin, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

(package_header (identifier) @file.package)

; import kotlin.test.Test binds Test, `import a.b.C as D` binds D, and
; `import a.b.*` binds nothing by name.
(import_header (identifier) @import.source) @import
(import_header (identifier (simple_identifier) @import.name .) .) @import
(import_header (identifier) (import_alias (type_identifier) @import.name)) @import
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

; Routes. Spring: @GetMapping("/users/{id}"), @RequestMapping(path = ["/a", "/b"]);
; JAX-RS: @Path("/users").
(annotation
  (constructor_invocation
    (user_type
      (type_identifier) @_a
        (#any-of? @_a "GetMapping" "PostMapping" "PutMapping" "PatchMapping" "DeleteMapping"
                      "RequestMapping" "Path"))
    (value_arguments (value_argument . (string_literal) @literal.route))))
(annotation
  (constructor_invocation
    (user_type
      (type_identifier) @_a
        (#any-of? @_a "GetMapping" "PostMapping" "PutMapping" "PatchMapping" "DeleteMapping"
                      "RequestMapping"))
    (value_arguments
      (value_argument
        . (simple_identifier) @_k (#any-of? @_k "value" "path")
        . [
          (string_literal) @literal.route
          (collection_literal (string_literal) @literal.route)
        ]))))
; Ktor: get("/users/{id}") { ... } with a trailing lambda handler.
(call_expression
  (simple_identifier) @_v (#any-of? @_v "get" "post" "put" "patch" "delete" "route")
  (call_suffix
    (value_arguments . (value_argument (string_literal) @literal.route))
    (annotated_lambda)))

; SQL table names: JPA @Table(name = "users"); Exposed object Users : Table("users").
(annotation
  (constructor_invocation
    (user_type (type_identifier) @_t (#eq? @_t "Table"))
    (value_arguments
      (value_argument
        . (simple_identifier) @_k (#eq? @_k "name")
        . (string_literal) @literal.sql_table))))
(object_declaration
  (delegation_specifier
    (constructor_invocation
      (user_type
        (type_identifier) @_b
          (#any-of? @_b "Table" "IdTable" "IntIdTable" "LongIdTable" "UUIDTable"))
      (value_arguments . (value_argument . (string_literal) @literal.sql_table)))))

; `fun Store.twice()` at the top of a file is called on a Store: its receiver
; owns it. Still a function, which another extension calls bare. Left as they are: a generic one (`fun <T> List<T>.last()`, where the
; receiver may be a parameter), a qualified receiver, and one written in a class,
; which only that class sees.
(source_file
  (function_declaration
    "fun" . receiver: (receiver_type [
      (user_type . (type_identifier) @qualifier .)
      (nullable_type (user_type . (type_identifier) @qualifier .))])
    . (simple_identifier) @name) @definition.function)
