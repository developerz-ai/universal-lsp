; Extraction facts for Go, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

(method_declaration
  receiver: (parameter_list
    (parameter_declaration
      type: [(type_identifier) @qualifier (pointer_type (type_identifier) @qualifier)]))
  name: (field_identifier) @name) @definition.method
; `func (s *Stack[T]) Push(item T)`: a generic type's method.
(method_declaration
  receiver: (parameter_list
    (parameter_declaration
      type: [
        (generic_type type: (type_identifier) @qualifier)
        (pointer_type (generic_type type: (type_identifier) @qualifier))]))
  name: (field_identifier) @name) @definition.method
(type_alias name: (type_identifier) @name) @definition.type
; Embedding: an interface has the methods of the interfaces it lists, and a
; struct those of the types it embeds (`Base`, `*Base`, `pkg.Base`).
(interface_type (type_elem . (type_identifier) @name .)) @reference.inherit
(interface_type (type_elem . (qualified_type name: (type_identifier) @name) .)) @reference.inherit
(field_declaration
  !name
  type: [
    (type_identifier) @name
    (qualified_type name: (type_identifier) @name)
    (generic_type type: (type_identifier) @name)]) @reference.inherit
(field_declaration
  !name
  "*"
  type: [
    (type_identifier) @name
    (qualified_type name: (type_identifier) @name)]) @reference.inherit
(type_spec type: (interface_type (method_elem name: (field_identifier) @name) @definition.method))
; `_` names nothing: `var _ Router = &Mux{}` is an assertion.
((source_file (const_declaration (const_spec name: (identifier) @name) @definition.constant))
  (#not-eq? @name "_"))
((source_file (var_declaration [
    (var_spec name: (identifier) @name) @definition.variable
    (var_spec_list (var_spec name: (identifier) @name) @definition.variable)]))
  (#not-eq? @name "_"))
(field_declaration name: (field_identifier) @name) @definition.field
(import_spec path: (_) @import.source) @import
(import_spec name: (_) @import.name path: (_) @import.source) @import
(composite_literal type: (type_identifier) @name) @reference.instantiate
(composite_literal
  type: [
    (qualified_type name: (type_identifier) @name)
    (generic_type type: (type_identifier) @name)]) @reference.instantiate
(assignment_statement left: (expression_list (identifier) @name)) @reference.write

; go test: TestX, BenchmarkX, FuzzX, ExampleX.
((function_declaration name: (identifier) @name) @test
  (#match? @name "^(Test|Benchmark|Fuzz|Example)"))

; Routes. net/http, Gin, Echo, Chi: mux.HandleFunc("/users/", h),
; r.GET("/users/:id", h), Go 1.22 "GET /users/{id}" patterns.
(call_expression
  function: (selector_expression
    field: (field_identifier) @_m
      (#any-of? @_m "HandleFunc" "Handle" "GET" "POST" "PUT" "PATCH" "DELETE" "Any" "Group"
                    "Get" "Post" "Put" "Patch" "Delete" "Route" "Mount"))
  arguments: (argument_list
    .
    [(interpreted_string_literal) (raw_string_literal)] @literal.route
    (#match? @literal.route "^.(/|(GET|POST|PUT|PATCH|DELETE|HEAD|OPTIONS) /)")))

; Environment variables: os.Getenv("X"), os.LookupEnv("X").
(call_expression
  function: (selector_expression
    operand: (identifier) @_os (#eq? @_os "os")
    field: (field_identifier) @_g (#any-of? @_g "Getenv" "LookupEnv"))
  arguments: (argument_list . (interpreted_string_literal) @literal.env_var))

; SQL table names: GORM's func (User) TableName() string { return "users" }.
(method_declaration
  name: (field_identifier) @_n (#eq? @_n "TableName")
  body: (block
    (statement_list
      (return_statement (expression_list . (interpreted_string_literal) @literal.sql_table)))))
