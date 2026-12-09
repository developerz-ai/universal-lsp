; Extraction facts for Java, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

(constructor_declaration name: (identifier) @name) @definition.method
(enum_declaration name: (identifier) @name) @definition.class
(field_declaration declarator: (variable_declarator name: (identifier) @name)) @definition.field
(import_declaration (scoped_identifier) @import.source) @import
(import_declaration (scoped_identifier name: (identifier) @import.name) .) @import
(import_declaration [(scoped_identifier) (identifier)] @import.source
                    (asterisk) @import.wildcard) @import
(marker_annotation name: (identifier) @name) @reference.decorate
(annotation name: (identifier) @name) @reference.decorate
(assignment_expression left: (identifier) @name) @reference.write
(type_identifier) @name @reference.type

; JUnit.
(method_declaration
  (modifiers (marker_annotation name: (identifier) @_a (#eq? @_a "Test")))
  name: (identifier) @name) @test

; More JUnit 5 test annotations, and @Test with arguments.
(method_declaration
  (modifiers
    (marker_annotation
      name: (identifier) @_a
        (#any-of? @_a "ParameterizedTest" "RepeatedTest" "TestFactory" "TestTemplate")))
  name: (identifier) @name) @test
(method_declaration
  (modifiers
    (annotation name: (identifier) @_a (#any-of? @_a "Test" "RepeatedTest" "ParameterizedTest")))
  name: (identifier) @name) @test

; Routes. Spring: @GetMapping("/users/{id}"), @RequestMapping(path = "/users");
; JAX-RS: @Path("/users").
(annotation
  name: (identifier) @_a
    (#any-of? @_a "GetMapping" "PostMapping" "PutMapping" "PatchMapping" "DeleteMapping"
                  "RequestMapping" "Path")
  arguments: (annotation_argument_list . (string_literal) @literal.route))
(annotation
  name: (identifier) @_a
    (#any-of? @_a "GetMapping" "PostMapping" "PutMapping" "PatchMapping" "DeleteMapping"
                  "RequestMapping")
  arguments: (annotation_argument_list
    (element_value_pair
      key: (identifier) @_k (#any-of? @_k "value" "path")
      value: (string_literal) @literal.route)))

; Environment variables: System.getenv("X").
(method_invocation
  object: (identifier) @_s (#eq? @_s "System")
  name: (identifier) @_g (#eq? @_g "getenv")
  arguments: (argument_list . (string_literal) @literal.env_var))

; SQL table names: JPA @Table(name = "users").
(annotation
  name: (identifier) @_t (#eq? @_t "Table")
  arguments: (annotation_argument_list
    (element_value_pair
      key: (identifier) @_k (#eq? @_k "name")
      value: (string_literal) @literal.sql_table)))

(package_declaration [(identifier) (scoped_identifier)] @file.package)
