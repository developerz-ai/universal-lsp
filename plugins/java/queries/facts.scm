; Extraction facts for Java, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

(constructor_declaration name: (identifier) @name) @definition.method
(compact_constructor_declaration name: (identifier) @name) @definition.method
(enum_declaration name: (identifier) @name) @definition.class
(enum_constant name: (identifier) @name) @definition.constant
; An annotation type is a class, as Kotlin spells it: a decorator names it.
(annotation_type_declaration name: (identifier) @name) @definition.class
(annotation_type_element_declaration name: (identifier) @name) @definition.method
; A record's components are its fields.
(record_declaration name: (identifier) @name) @definition.class
(record_declaration
  parameters: (formal_parameters
    (formal_parameter name: (identifier) @name) @definition.field))
(record_declaration
  parameters: (formal_parameters
    (spread_parameter
      (variable_declarator name: (identifier) @name)) @definition.field))
(constant_declaration
  declarator: (variable_declarator name: (identifier) @name)) @definition.field
(field_declaration declarator: (variable_declarator name: (identifier) @name)) @definition.field
(import_declaration (scoped_identifier) @import.source) @import
(import_declaration (scoped_identifier name: (identifier) @import.name) .) @import
(import_declaration [(scoped_identifier) (identifier)] @import.source
                    (asterisk) @import.wildcard) @import
(marker_annotation name: (identifier) @name) @reference.decorate
(annotation name: (identifier) @name) @reference.decorate
(assignment_expression left: (identifier) @name) @reference.write
(assignment_expression
  left: (field_access object: (this) field: (identifier) @name)) @reference.write
; `var c = new Circle()`: `var` is no type.
((type_identifier) @name @reference.type (#not-eq? @name "var"))

; Supertypes: `extends Base`, `implements Shape, Comparable<T>`, `a.b.Shape`.
; `permits` (sealed types) names subtypes and is left a plain type reference.
(superclass
  [
    (type_identifier) @name
    (scoped_type_identifier (type_identifier) @name .)
    (generic_type . (type_identifier) @name)
    (generic_type . (scoped_type_identifier (type_identifier) @name .))
  ]) @reference.inherit
(super_interfaces
  (type_list
    [
      (type_identifier) @name
      (scoped_type_identifier (type_identifier) @name .)
      (generic_type . (type_identifier) @name)
      (generic_type . (scoped_type_identifier (type_identifier) @name .))
    ])) @reference.inherit
(extends_interfaces
  (type_list
    [
      (type_identifier) @name
      (scoped_type_identifier (type_identifier) @name .)
      (generic_type . (type_identifier) @name)
      (generic_type . (scoped_type_identifier (type_identifier) @name .))
    ])) @reference.inherit

; `new ArrayList<>()`, `new Outer.Inner()`.
(object_creation_expression
  type: [
    (scoped_type_identifier (type_identifier) @name .)
    (generic_type . (type_identifier) @name)
    (generic_type . (scoped_type_identifier (type_identifier) @name .))
  ]) @reference.instantiate

; `this::show`, `Circle::area` name a method without calling it; `Circle::new`
; makes a Circle.
(method_reference "::" . (identifier) @name) @reference.read
; `case RED:`: a member of the type switched over (collector_refs.cpp).
(switch_label (identifier) @name) @reference.read
(method_reference . (identifier) @name "::" . "new") @reference.instantiate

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
  arguments: (annotation_argument_list
    .
    [
      (string_literal) @literal.route
      (element_value_array_initializer (string_literal) @literal.route)
    ]))
(annotation
  name: (identifier) @_a
    (#any-of? @_a "GetMapping" "PostMapping" "PutMapping" "PatchMapping" "DeleteMapping"
                  "RequestMapping")
  arguments: (annotation_argument_list
    (element_value_pair
      key: (identifier) @_k (#any-of? @_k "value" "path")
      value: [
        (string_literal) @literal.route
        (element_value_array_initializer (string_literal) @literal.route)
      ])))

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
