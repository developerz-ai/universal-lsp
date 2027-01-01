; Extraction facts for Java, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

(constructor_declaration name: (identifier) @name) @definition.method
(compact_constructor_declaration name: (identifier) @name) @definition.method
(enum_declaration name: (identifier) @name) @definition.enum
(enum_constant name: (identifier) @name) @definition.enum_member
; `@interface Audited` is an interface (JLS 9.6), which a decorator names.
(annotation_type_declaration name: (identifier) @name) @definition.interface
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
  declarator: (variable_declarator name: (identifier) @name)) @definition.constant
(field_declaration declarator: (variable_declarator name: (identifier) @name)) @definition.field
; `static final int LIMIT = 8;`, in either order: one value, the class's.
(field_declaration
  (modifiers "static" "final")
  declarator: (variable_declarator name: (identifier) @name)) @definition.constant
(field_declaration
  (modifiers "final" "static")
  declarator: (variable_declarator name: (identifier) @name)) @definition.constant
(import_declaration (scoped_identifier) @import.source) @import
(import_declaration (scoped_identifier name: (identifier) @import.name) .) @import
(import_declaration [(scoped_identifier) (identifier)] @import.source
                    (asterisk) @import.wildcard) @import
(marker_annotation name: (identifier) @name) @reference.decorate
(annotation name: (identifier) @name) @reference.decorate
; `@p1.Mark`.
(marker_annotation name: (scoped_identifier name: (identifier) @name)) @reference.decorate
(annotation name: (scoped_identifier name: (identifier) @name)) @reference.decorate
(assignment_expression left: (identifier) @name) @reference.write
; `count = 2` with a parameter or local `count` around it writes that, not an outer `count`.
(assignment_expression left: (identifier) @reference.local)
; `side++`.
(update_expression (identifier) @name) @reference.write
(update_expression (identifier) @reference.local)
; A name where a value stands: a field, a constant, the class of `Color.RED`. None where a
; parameter or a local has the name; one in any other place is no value.
((identifier) @name @reference.read @reference.local
  (#not-has-parent? @name
    scoped_identifier package_declaration import_declaration module_declaration
    labeled_statement break_statement continue_statement element_value_pair))
(element_value_pair value: (identifier) @name @reference.read @reference.local)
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
; `case RED:`: a member of the type switched over (collector_refs.cpp); `case
; Color.RED` (Java 21) names its enum.
(switch_label (identifier) @name) @reference.read
(switch_label (field_access field: (identifier) @name)) @reference.read
(method_reference . (identifier) @name "::" . "new") @reference.instantiate
(method_reference . (field_access field: (identifier) @name) "::" . "new") @reference.instantiate
; `super(1)`, `this(1)`: a constructor of the base, or of the class itself.
(explicit_constructor_invocation constructor: [(super) (this)] @name) @reference.call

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

; Routes. Spring: @GetMapping("/users/{id}") on a method of a class, not of an
; interface (a Feign client's); @RequestMapping on the class goes before it. A
; path that is a constant is shown by its name. An annotation's name may be
; qualified: @org.springframework.web.bind.annotation.GetMapping.
(class_body
  (method_declaration
    (modifiers
      [
        (annotation name: [(identifier) @route.method (scoped_identifier name: (identifier) @route.method)])
        (marker_annotation name: [(identifier) @route.method (scoped_identifier name: (identifier) @route.method)])
      ] @definition.route
        (#any-of? @route.method "GetMapping" "PostMapping" "PutMapping" "PatchMapping" "DeleteMapping" "RequestMapping"))) @route.handler
  (#set! route.text "GetMapping|PostMapping|PutMapping|PatchMapping|DeleteMapping|RequestMapping"))
(annotation
  name: [(identifier) @_a (scoped_identifier name: (identifier) @_a)] (#any-of? @_a "GetMapping" "PostMapping" "PutMapping" "PatchMapping" "DeleteMapping" "RequestMapping")
  arguments: (annotation_argument_list
    [
        (string_literal) @route.path
        (identifier) @route.path
        (field_access) @route.path
        (element_value_array_initializer (string_literal) @route.path)
      (element_value_pair
        key: (identifier) @_k (#any-of? @_k "value" "path")
        value: [
        (string_literal) @route.path
        (identifier) @route.path
        (field_access) @route.path
        (element_value_array_initializer (string_literal) @route.path)
        ])
    ])) @route.part
(annotation
  name: [(identifier) @_a (scoped_identifier name: (identifier) @_a)] (#eq? @_a "RequestMapping")
  arguments: (annotation_argument_list
    (element_value_pair
      key: (identifier) @_k (#eq? @_k "method")
      value: [
        (identifier) @route.method
        (field_access field: (identifier) @route.method)
        (element_value_array_initializer (identifier) @route.method)
        (element_value_array_initializer (field_access field: (identifier) @route.method))
      ]))) @route.part
; JAX-RS: @GET @Path("/{id}") on a method, @Path("/users") on its class.
(class_body
  (method_declaration
    (modifiers
      [
        (annotation name: [(identifier) @route.method (scoped_identifier name: (identifier) @route.method)])
        (marker_annotation name: [(identifier) @route.method (scoped_identifier name: (identifier) @route.method)])
      ] (#any-of? @route.method "GET" "POST" "PUT" "PATCH" "DELETE" "HEAD" "OPTIONS")) @definition.route)
    @route.handler
  (#set! route.text "@GET|@POST|@PUT|@PATCH|@DELETE|@HEAD|@OPTIONS|.GET|.POST|.PUT|.PATCH|.DELETE|.HEAD|.OPTIONS"))
(method_declaration
  (modifiers
    (annotation
      name: [(identifier) @_a (scoped_identifier name: (identifier) @_a)] (#eq? @_a "Path")
      arguments: (annotation_argument_list
        [(string_literal) (identifier) (field_access)] @route.path))) @route.part)
(class_declaration
  (modifiers
    (annotation
      name: [(identifier) @_a (scoped_identifier name: (identifier) @_a)] (#any-of? @_a "RequestMapping" "Path")
      arguments: (annotation_argument_list
        [
        (string_literal) @route.path
        (identifier) @route.path
        (field_access) @route.path
        (element_value_array_initializer (string_literal) @route.path)
          (element_value_pair
            key: (identifier) @_k (#any-of? @_k "value" "path")
            value: [
        (string_literal) @route.path
        (identifier) @route.path
        (field_access) @route.path
        (element_value_array_initializer (string_literal) @route.path)
            ])
        ])))) @route.prefix

; Field reads: `p.x`, `this.x`, `Color.RED`, and writes: `p.x = 1`. A call of
; the name is the more specific reference.
(field_access field: (identifier) @name) @reference.read
(assignment_expression left: (field_access field: (identifier) @name)) @reference.write

; What starts a program (JLS 25, 12.1.4): a `main` that takes an "array of `String`" or nothing, with
; "a `void` result, and `public`, `protected` or package access", static or not.
((method_declaration
  (modifiers)? @_access
  type: (void_type)
  name: (identifier) @definition.implicit
  parameters: [
    (formal_parameters "(" . ")")
    (formal_parameters . [
      (formal_parameter type: (array_type element: (_) @_of dimensions: (_) @_rank) name: (_) .)
      (formal_parameter type: (_) @_of dimensions: (_) @_rank)
      (spread_parameter [(type_identifier) (scoped_type_identifier)] @_of)
    ] .)
  ])
  (#eq? @definition.implicit "main")
  (#any-of? @_of "String" "java.lang.String")
  (#match? @_rank "^\\[\\s*\\]$") ; and no `String[][]`
  ; the word, and none in the text of an annotation or in a comment
  (#not-match? @_access "^(?:[^\"/]*(?:\"[^\"\\\\]*(?:\\\\.[^\"\\\\]*)*\"|/\\*[^*]*\\*+(?:[^/*][^*]*\\*+)*/|//[^\\n]*\\n|/(?![*/])))*[^\"/]*\\bprivate\\b"))
