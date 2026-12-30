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
(package_clause (package_identifier) @file.package)
; `_` names nothing: `var _ Router = &Mux{}` is an assertion.
; `const A, B = 1, 2`: the grammar gives the field `name` to the first alone.
((source_file (const_declaration (const_spec (identifier) @name) @definition.constant))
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
([(assignment_statement left: (expression_list (identifier) @name))
  (inc_statement (identifier) @name)
  (dec_statement (identifier) @name)] @reference.write
  (#not-eq? @name "_"))
; `count = 2` with a parameter or local `count` around it writes that, not an outer
; `count`; `run()` after `run := pick()` calls it.
[
  (assignment_statement left: (expression_list (identifier) @reference.local))
  (inc_statement (identifier) @reference.local)
  (dec_statement (identifier) @reference.local)
  (call_expression function: (identifier) @reference.local)
]
; A name used as a value: a constant, a variable or a function of the package. None where
; a parameter or a local of a function around has the name.
((identifier) @name @reference.read @reference.local
  (#not-eq? @name "_")
  (#not-has-parent? @name type_parameter_declaration))
; Fields, and what another package exports: `item.Side`, `store.Limit`, `item.Side = 1`.
(selector_expression field: (field_identifier) @name) @reference.read
([(assignment_statement left: (expression_list
    (selector_expression field: (field_identifier) @name)))
  (inc_statement (selector_expression field: (field_identifier) @name))
  (dec_statement (selector_expression field: (field_identifier) @name))] @reference.write)
; `Item{Side: 2}`, `[]Item{{Side: 2}}`, `map[string]*Item{"a": {Side: 2}}` write Item's
; `Side`. A key of a map or a list (`[]string{Red: "red"}`) is a value: read, above.
(composite_literal
  type: [
    (type_identifier) @qualifier
    (qualified_type) @qualifier
    (generic_type type: (type_identifier) @qualifier)
  ]
  body: (literal_value
    (keyed_element key: (literal_element (identifier) @name)))) @reference.write
(composite_literal
  type: [
    (slice_type element: [
      [(type_identifier) (qualified_type)] @qualifier
      (pointer_type [(type_identifier) (qualified_type)] @qualifier)])
    (array_type element: [
      [(type_identifier) (qualified_type)] @qualifier
      (pointer_type [(type_identifier) (qualified_type)] @qualifier)])
    (implicit_length_array_type element: [
      [(type_identifier) (qualified_type)] @qualifier
      (pointer_type [(type_identifier) (qualified_type)] @qualifier)])
    (map_type value: [
      [(type_identifier) (qualified_type)] @qualifier
      (pointer_type [(type_identifier) (qualified_type)] @qualifier)])
  ]
  body: (literal_value [
    (literal_element (literal_value
      (keyed_element key: (literal_element (identifier) @name))))
    (keyed_element value: (literal_element (literal_value
      (keyed_element key: (literal_element (identifier) @name)))))
  ])) @reference.write
; Of a type no name says: `struct{ side int }{side: 2}`, a literal inside another.
(composite_literal
  type: (struct_type) @qualifier
  body: (literal_value
    (keyed_element key: (literal_element (identifier) @name)))) @reference.write
(literal_element
  (literal_value
    (keyed_element key: (literal_element (identifier) @name))) @qualifier) @reference.write

; go test: TestX, BenchmarkX, FuzzX, ExampleX.
((function_declaration name: (identifier) @name) @test
  (#match? @name "^(Test|Benchmark|Fuzz|Example)"))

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

; Routes. net/http, Gin, Echo, Gorilla: mux.HandleFunc("GET /users/{id}", show),
; r.GET("/users/:id", auth, show); Chi and Fiber on what is called a router. A
; handler of any shape (`&health{}`) serves the route, one named or converted
; (`http.HandlerFunc(list)`) by its name; what another call returns serves none,
; and `nil` is no handler (ServeMux panics on it).
; A ServeMux pattern with a host (`GET api.example.com/x`) keeps it; its method
; is read from the path only for Handle and HandleFunc (`route.servemux`): any
; token before a space or tab, as ServeMux reads it (`PROPFIND /dav`). A verb's
; own registration (`r.GET("POST /dav", h)`) is that verb at that path. A
; comment before the path is no argument.
(call_expression
  function: (selector_expression
    operand: [[(identifier) @route.on (selector_expression field: (field_identifier) @route.on)] (_)]
    field: (field_identifier) @route.method
      (#any-of? @route.method "GET" "POST" "PUT" "PATCH" "DELETE" "HEAD" "OPTIONS" "Any"))
  arguments: (argument_list
    . (comment)* . [(interpreted_string_literal) (raw_string_literal)] @route.path
    [
      (identifier) @route.handler
      (selector_expression field: (field_identifier) @route.handler)
      (_)
    ] @_h (#not-eq? @_h "nil") (#not-match? @_h "^/[/*]")) @definition.route
  (#set! route.text "GET|POST|PUT|PATCH|DELETE|HEAD|OPTIONS|Any ("))
(call_expression
  function: (selector_expression
    operand: [[(identifier) @route.on (selector_expression field: (field_identifier) @route.on)] (_)]
    field: (field_identifier) @route.method (#any-of? @route.method "Handle" "HandleFunc"))
  arguments: (argument_list
    . (comment)* . [(interpreted_string_literal) (raw_string_literal)] @route.path
      (#match? @route.path "^.(/|[-!#$%&'*+.^_`|~0-9A-Za-z]+[ \\t]+/)")
    [
      (identifier) @route.handler
      (selector_expression field: (field_identifier) @route.handler)
      (_)
    ] @_h (#not-eq? @_h "nil") (#not-match? @_h "^/[/*]")) @definition.route
  (#set! route.servemux)
  (#set! route.text "Handle|HandleFunc ("))
(call_expression
  function: (selector_expression
    field: (field_identifier) @route.method (#any-of? @route.method "Handle" "HandleFunc"))
  arguments: (argument_list
    . (comment)* . [(interpreted_string_literal) (raw_string_literal)] @route.path.whole
      (#match? @route.path.whole "^.([-!#$%&'*+.^_`|~0-9A-Za-z]+[ \\t]+)?[A-Za-z0-9-]+(\\.[A-Za-z0-9-]+)*(:[0-9]+)?/")
    [
      (identifier) @route.handler
      (selector_expression field: (field_identifier) @route.handler)
      (_)
    ] @_h (#not-eq? @_h "nil")) @definition.route
  (#set! route.servemux)
  (#set! route.text "Handle|HandleFunc ("))
(call_expression
  function: (selector_expression
    operand: [(identifier) @route.on (selector_expression field: (field_identifier) @route.on)]
      (#match? @route.on "^(r|g|api|app|mux|sub|v[0-9]+)$|([rR]outer|[rR]outes?|[gG]roup)$")
    field: (field_identifier) @route.method
      (#any-of? @route.method "Get" "Post" "Put" "Patch" "Delete" "Head" "Options"))
  arguments: (argument_list
    . (comment)* . [(interpreted_string_literal) (raw_string_literal)] @route.path (#match? @route.path "^./")
    [
      (identifier) @route.handler
      (selector_expression field: (field_identifier) @route.handler)
      (_)
    ] @_h (#not-eq? @_h "nil")) @definition.route
  (#set! route.text "Get|Post|Put|Patch|Delete|Head|Options (\"/ (`/"))
; Fiber: app.Group("/v1").Get("/users", list), on a group made inline.
(call_expression
  function: (selector_expression
    operand: (call_expression
      function: (selector_expression field: (field_identifier) @_g (#eq? @_g "Group")))
    field: (field_identifier) @route.method
      (#any-of? @route.method "Get" "Post" "Put" "Patch" "Delete" "Head" "Options"))
  arguments: (argument_list
    . (comment)* . [(interpreted_string_literal) (raw_string_literal)] @route.path (#match? @route.path "^./")
    [
      (identifier) @route.handler
      (selector_expression field: (field_identifier) @route.handler)
      (_)
    ] @_h (#not-eq? @_h "nil")) @definition.route
  (#set! route.text "Get|Post|Put|Patch|Delete|Head|Options (\"/ (`/"))
; What a converter or adapter is given serves the route: http.HandlerFunc(list).
(argument_list
  (call_expression
    function: [(identifier) @_w (selector_expression field: (field_identifier) @_w)]
      (#any-of? @_w "HandlerFunc" "WrapF" "WrapH")
    arguments: (argument_list
      .
      [
        (identifier) @route.handler
        (selector_expression field: (field_identifier) @route.handler)
      ] .))) @route.part
; r.HandleFunc("/users", list).Methods("GET", http.MethodPost)
(call_expression
  function: (selector_expression
    operand: (call_expression arguments: (argument_list) @route.part)
    field: (field_identifier) @_m (#eq? @_m "Methods"))
  arguments: (argument_list
    [
      (interpreted_string_literal) @route.method
      (selector_expression field: (field_identifier) @route.method)
    ]))
; r.Group("/v1").GET("/x", h): the group goes before what is called on it.
(call_expression
  function: (selector_expression
    operand: [(identifier) @route.on (_)]
    field: (field_identifier) @_g (#eq? @_g "Group"))
  arguments: (argument_list . [(interpreted_string_literal) (raw_string_literal)] @route.path)) @route.chain
; api := r.Group("/api"); r.Route("/users", func(r chi.Router) { ... });
; r.Mount("/admin", adminRouter()).
(short_var_declaration
  left: (expression_list . (identifier) @route.binds)
  right: (expression_list . (call_expression
    function: (selector_expression
      operand: [(identifier) @route.on (selector_expression field: (field_identifier) @route.on)]
      field: (field_identifier) @_g (#eq? @_g "Group"))
    arguments: (argument_list . [(interpreted_string_literal) (raw_string_literal)] @route.path)))) @route.prefix
(assignment_statement
  left: (expression_list . (identifier) @route.binds)
  right: (expression_list . (call_expression
    function: (selector_expression
      operand: [(identifier) @route.on (selector_expression field: (field_identifier) @route.on)]
      field: (field_identifier) @_g (#eq? @_g "Group"))
    arguments: (argument_list . [(interpreted_string_literal) (raw_string_literal)] @route.path)))) @route.prefix
(short_var_declaration
  left: (expression_list . (identifier) @route.binds)
  right: (expression_list . (call_expression
    function: (selector_expression
      operand: (call_expression
        function: (selector_expression
          operand: [(identifier) @route.on (selector_expression field: (field_identifier) @route.on)]
          field: (field_identifier) @_g (#eq? @_g "PathPrefix"))
        arguments: (argument_list . [(interpreted_string_literal) (raw_string_literal)] @route.path)))))) @route.prefix
(call_expression
  function: (selector_expression field: (field_identifier) @_r (#any-of? @_r "Route" "Group"))
  arguments: (argument_list . [(interpreted_string_literal) (raw_string_literal)] @route.path (func_literal) @route.prefix))
(call_expression
  function: (selector_expression
    operand: [(identifier) @route.on (selector_expression field: (field_identifier) @route.on)]
    field: (field_identifier) @_r (#eq? @_r "Mount"))
  arguments: (argument_list
    . [(interpreted_string_literal) (raw_string_literal)] @route.path
    . [
      (identifier) @route.mounts
      (call_expression
        function: [
          (identifier) @route.mounts
          (selector_expression field: (field_identifier) @route.mounts)
        ])
    ])) @route.prefix

; Each file's `init` runs before the program, which starts with `main` of package main.
(source_file
  (function_declaration name: (identifier) @definition.implicit)
  (#eq? @definition.implicit "init"))
(source_file
  (package_clause (package_identifier) @_package)
  (function_declaration name: (identifier) @definition.implicit)
  (#eq? @_package "main")
  (#eq? @definition.implicit "main"))
