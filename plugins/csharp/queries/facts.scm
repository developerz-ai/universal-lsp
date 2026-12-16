; Extraction facts for C#, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; using System.Collections.Generic; — a namespace, never a file. An alias,
; `using Json = System.Text.Json.JsonSerializer;`, binds its name. The source of
; `using global::Shapes;` keeps `global::`: it is read from the root.
(using_directive . [(identifier) (qualified_name) (alias_qualified_name)] @import.source .) @import
(using_directive
  name: (identifier) @import.name
  "=" [(identifier) (qualified_name) (alias_qualified_name)] @import.source) @import

; xUnit / NUnit / MSTest: an attributed method is a test.
(method_declaration
  (attribute_list
    (attribute name: (identifier) @_a (#any-of? @_a "Fact" "Theory" "Test" "TestCase" "TestMethod"
                                                           "DataTestMethod")))
  name: (identifier) @name) @test

; Routes. ASP.NET Core: [HttpGet("{id}")], [Route("api/users")];
; minimal APIs: app.MapGet("/users/{id}", handler), on a MapGroup too.
(attribute
  name: (identifier) @_a
    (#any-of? @_a "HttpGet" "HttpPost" "HttpPut" "HttpPatch" "HttpDelete" "Route")
  (attribute_argument_list . (attribute_argument (string_literal) @literal.route)))
(invocation_expression
  function: (member_access_expression
    name: (identifier) @_m
      (#any-of? @_m "MapGet" "MapPost" "MapPut" "MapPatch" "MapDelete" "MapGroup"))
  arguments: (argument_list . (argument (string_literal) @literal.route)))
(invocation_expression
  function: (member_access_expression
    expression: (identifier) @_app (#eq? @_app "app")
    name: (identifier) @_m (#eq? @_m "Map"))
  arguments: (argument_list . (argument (string_literal) @literal.route)))

; Environment variables: Environment.GetEnvironmentVariable("X").
(invocation_expression
  function: (member_access_expression
    expression: (identifier) @_e (#eq? @_e "Environment")
    name: (identifier) @_g (#eq? @_g "GetEnvironmentVariable"))
  arguments: (argument_list . (argument (string_literal) @literal.env_var)))

; SQL table names. EF Core: [Table("users")], Entity<User>().ToTable("users").
(attribute
  name: (identifier) @_t (#eq? @_t "Table")
  (attribute_argument_list . (attribute_argument (string_literal) @literal.sql_table)))
(invocation_expression
  function: (member_access_expression name: (identifier) @_t (#eq? @_t "ToTable"))
  arguments: (argument_list . (argument (string_literal) @literal.sql_table)))

; Definitions tags.scm leaves out. A local function of a top-level program
; (Program.cs) is seen by that file alone.
(local_function_statement name: (identifier) @name) @definition.function
(global_statement (local_function_statement) @scope.file)
(event_field_declaration
  (variable_declaration (variable_declarator name: (identifier) @name))) @definition.field
(event_declaration name: (identifier) @name) @definition.field
; `record Order(int Id);`: each parameter is a property of the record, unless it
; is the base's or the body's (csharp_records.hpp).
(record_declaration
  (parameter_list (parameter name: (identifier) @name) @definition.field))

; Bases beyond a bare name: `Repo<User>`, `Shop.IRepo`, and a record's
; `Base(Id)`.
(base_list
  [
    (generic_name . (identifier) @name)
    (qualified_name name: [(identifier) @name (generic_name . (identifier) @name)])
    (primary_constructor_base_type
      type: [
        (identifier) @name
        (generic_name . (identifier) @name)
        (qualified_name name: [(identifier) @name (generic_name . (identifier) @name)])
      ])
  ]) @reference.inherit

; `new Shop.Order()`.
(object_creation_expression
  type: (qualified_name
    name: [(identifier) @name (generic_name . (identifier) @name)])) @reference.instantiate

; `repo?.Find()`.
(invocation_expression
  function: (conditional_access_expression
    (member_binding_expression
      name: [(identifier) @name (generic_name . (identifier) @name)]) .)) @reference.call

; A type in any position the grammar names `type`: User?, User[], (User)x,
; typeof(User), `is User u`, foreach, catch, locals, tuples.
(_ type: [
  (identifier) @name
  (qualified_name name: [(identifier) @name (generic_name . (identifier) @name)])
]) @reference.type
(method_declaration
  returns: (qualified_name
    name: [(identifier) @name (generic_name . (identifier) @name)])) @reference.type
; `x is User` parses as a constant pattern; only a type of that name matches.
(constant_pattern (identifier) @name) @reference.type
(as_expression right: (identifier) @name) @reference.type

; `side = this.side;` with a parameter or local `side` writes that, not the field.
(assignment_expression left: (identifier) @reference.local)

; Capture the receiver with member reads for type-directed lookup.
(member_access_expression name: (identifier) @name) @reference.read
