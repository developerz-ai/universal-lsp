; Extraction facts for C#, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; using System.Collections.Generic; — a namespace, never a file. An alias,
; `using Json = System.Text.Json.JsonSerializer;`, binds its name. The source of
; `using global::Shapes;` keeps `global::`: it is read from the root.
(using_directive . [(identifier) (qualified_name) (alias_qualified_name)] @import.source .) @import
(using_directive
  name: (identifier) @import.name
  "=" [(identifier) (generic_name) (qualified_name) (alias_qualified_name)] @import.source) @import
; `global using Shop;` holds in every file of the project.
(using_directive "global") @import.project

; An extension method, `static void Shout(this Store s)`, is called on a Store.
; Its receiver is the one name of a method that is not generic (`Store`,
; `Store?`); any other (`this T t`, `this Shop.Store s`) no one name spells.
(method_declaration
  !type_parameters
  name: (identifier) @name
  parameters: (parameter_list
    .
    (parameter
      (modifier) @_this (#eq? @_this "this")
      type: [(identifier) @receiver (nullable_type type: (identifier) @receiver)]))) @definition.method
(method_declaration
  name: (identifier) @name
  parameters: (parameter_list
    .
    (parameter (modifier) @_this (#eq? @_this "this")))) @definition.method @receiver.unnamed

; xUnit / NUnit / MSTest: an attributed method is a test.
(method_declaration
  (attribute_list
    (attribute name: (identifier) @_a (#any-of? @_a "Fact" "Theory" "Test" "TestCase" "TestMethod"
                                                           "DataTestMethod")))
  name: (identifier) @name) @test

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
; `file class Row { }`: no other file sees it, nor what is in it.
([
  (class_declaration (modifier) @_m)
  (struct_declaration (modifier) @_m)
  (record_declaration (modifier) @_m)
  (interface_declaration (modifier) @_m)
  (enum_declaration (modifier) @_m)
  (delegate_declaration (modifier) @_m)
] @scope.file (#eq? @_m "file"))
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
  type: [
    (qualified_name name: [(identifier) @name (generic_name . (identifier) @name)])
    (alias_qualified_name name: [(identifier) @name (generic_name . (identifier) @name)])
  ]) @reference.instantiate

; `: base(1)`, `: this(1)`: a constructor of the base, or of the class itself. In a
; class's head, `class Child(int x) : Base(x)`, the arguments say it.
(constructor_initializer ["base" "this"] @name) @reference.call
(base_list (argument_list) @name) @reference.call
(primary_constructor_base_type (argument_list) @name) @reference.call

; `repo?.Find()`.
(invocation_expression
  function: (conditional_access_expression
    (member_binding_expression
      name: [(identifier) @name (generic_name . (identifier) @name)]) .)) @reference.call

; `{ using Acme.Shapes; }` recovers as a using declaration with no variable.
; Keep navigation to the namespace, but do not import it from the block.
((global_statement
  (block
    (local_declaration_statement
      . "using"
      . (variable_declaration
        type: (qualified_name name: (identifier) @name) @qualifier
        . (variable_declarator) @_empty .)
      . ";" .) @reference.type))
  (#eq? @_empty "")
  (#not-match? @qualifier "[<>:]")
  (#set! reference.receiver "?csharp-namespace"))

; A type in any position the grammar names `type`: User?, User[], (User)x,
; typeof(User), `is User u`, foreach, catch, locals, tuples.
(_ type: [
  (identifier) @name
  (generic_name . (identifier) @name)
  (qualified_name name: [(identifier) @name (generic_name . (identifier) @name)])
  (alias_qualified_name name: [(identifier) @name (generic_name . (identifier) @name)])
]) @reference.type
(type_argument_list (identifier) @name) @reference.type
(method_declaration
  returns: (qualified_name
    name: [(identifier) @name (generic_name . (identifier) @name)])) @reference.type
; `x is User` parses as a constant pattern; only a type of that name matches.
(constant_pattern (identifier) @name) @reference.type
(as_expression right: (identifier) @name) @reference.type

; Member reads: `item.Id`, `Item.Limit`, `this.Id`, `maybe?.Next`, `nameof(item.Name)`,
; and writes: `item.Id = 1`. A call of the name is the more specific reference.
(member_access_expression name: (identifier) @name) @reference.read
(member_binding_expression name: (identifier) @name) @reference.read
(assignment_expression left: (member_access_expression name: (identifier) @name)) @reference.write
; A bare name no parameter or local declares: `Id` in a method of its class.
; A namespace's (`using System.Linq;`, `Shop.Catalog.Item`) is no value.
((identifier) @name @reference.read
  (#is-not? local)
  (#not-has-ancestor? @name qualified_name using_directive type_parameter_list))

; `new Item { Id = 1 }` writes Item's `Id`, `item with { Id = 1 }` item's. A
; nested initializer (`Customer = { Name = x }`, `Lines = { a }`) sets nothing:
; it reads the member and writes or adds into what it holds.
(object_creation_expression
  type: [(identifier) (qualified_name)] @qualifier
  initializer: (initializer_expression
    (assignment_expression
      left: (identifier) @name
      right: (_) @_value (#not-match? @_value "^[{]")))) @reference.write
(object_creation_expression
  type: [(identifier) (qualified_name)] @qualifier
  initializer: (initializer_expression
    (assignment_expression
      left: (identifier) @name
      right: (initializer_expression)))) @reference.read
(object_creation_expression
  type: (generic_name . (identifier) @qualifier)
  initializer: (initializer_expression
    (assignment_expression
      left: (identifier) @name
      right: (_) @_value (#not-match? @_value "^[{]")))) @reference.write
(object_creation_expression
  type: (generic_name . (identifier) @qualifier)
  initializer: (initializer_expression
    (assignment_expression
      left: (identifier) @name
      right: (initializer_expression)))) @reference.read
(with_expression
  . (_) @qualifier
  (with_initializer . (identifier) @name)) @reference.write
; Whose member no name says: `new() { Id = 1 }`, `Customer = { Name = x }`.
(implicit_object_creation_expression
  (initializer_expression
    (assignment_expression
      left: (identifier) @name
      right: (_) @_value (#not-match? @_value "^[{]"))) @qualifier) @reference.write
(implicit_object_creation_expression
  (initializer_expression
    (assignment_expression
      left: (identifier) @name
      right: (initializer_expression))) @qualifier) @reference.read
(assignment_expression
  right: (initializer_expression
    (assignment_expression
      left: (identifier) @name
      right: (_) @_value (#not-match? @_value "^[{]"))) @qualifier) @reference.write
(assignment_expression
  right: (initializer_expression
    (assignment_expression
      left: (identifier) @name
      right: (initializer_expression))) @qualifier) @reference.read
; `item is Item { Id: 1 }` reads Item's `Id`; `item is { Id: 1 }` someone's.
(recursive_pattern
  type: (_) @qualifier
  (property_pattern_clause (subpattern . (identifier) @name))) @reference.read
(recursive_pattern
  !type
  (property_pattern_clause (subpattern . (identifier) @name)) @qualifier) @reference.read

; Names that are no member's use: a named argument or tuple element, an
; anonymous object's member, a label, a finalizer's `~Base`.
(argument name: (identifier) @reference.skip)
(tuple_element name: (identifier) @reference.skip)
(tuple_expression (argument name: (identifier) @reference.skip))
(anonymous_object_creation_expression (identifier) @reference.skip . (comment)* . "=")
(labeled_statement . (identifier) @reference.skip)
(goto_statement (identifier) @reference.skip)
(destructor_declaration name: (identifier) @reference.skip)

; `side = this.side;` with a parameter or local `side` writes that, not the field.
(assignment_expression left: (identifier) @reference.local)

; Routes. ASP.NET Core: [HttpGet("{id}")] on an action, after its controller's
; [Route("api/[controller]")]; a path that starts with `/` or `~/` stands alone.
; `route.tokens`: `[controller]` and `[action]` are filled, here only.
(method_declaration
  (attribute_list
    (attribute
      name: (identifier) @route.method
        (#any-of? @route.method "HttpGet" "HttpPost" "HttpPut" "HttpPatch" "HttpDelete" "HttpHead" "HttpOptions")) @definition.route)
  (#set! route.tokens)
  (#set! route.text "HttpGet|HttpPost|HttpPut|HttpPatch|HttpDelete|HttpHead|HttpOptions")) @route.handler
(attribute
  name: (identifier) @_a (#any-of? @_a "HttpGet" "HttpPost" "HttpPut" "HttpPatch" "HttpDelete" "HttpHead" "HttpOptions")
  (attribute_argument_list . (comment)* . (attribute_argument (string_literal) @route.path))) @route.part
(attribute
  name: (identifier) @_a (#any-of? @_a "HttpGet" "HttpPost" "HttpPut" "HttpPatch" "HttpDelete" "HttpHead" "HttpOptions")
  (attribute_argument_list
    . (comment)* . (attribute_argument
      (string_literal) @route.path.whole (#match? @route.path.whole "^.~?/")))) @route.part
; An action with [Route("x")]: every method, unless a verb attribute says
; which (Routes::merge drops this one then).
((method_declaration
  (attribute_list
    (attribute
      name: (identifier) @_r (#eq? @_r "Route")
      (attribute_argument_list . (comment)* . (attribute_argument (string_literal) @route.path)))
    @definition.route)) @route.handler
  (#set! route.tokens)
  (#set! route.text "Route"))
(attribute
  name: (identifier) @_r (#eq? @_r "Route")
  (attribute_argument_list
    . (comment)* . (attribute_argument
      (string_literal) @route.path.whole (#match? @route.path.whole "^.~?/")))) @route.part
; An action's [Route("x")] beside its verb, in its list or another, either side;
; `/x` or `~/x` stands alone.
(method_declaration
  (attribute_list
    (attribute name: (identifier) @_v (#any-of? @_v "HttpGet" "HttpPost" "HttpPut" "HttpPatch" "HttpDelete" "HttpHead" "HttpOptions")) @route.part)
  (attribute_list
    (attribute
    name: (identifier) @_r (#eq? @_r "Route")
    (attribute_argument_list . (comment)* . (attribute_argument (string_literal) @route.path)))))
(method_declaration
  (attribute_list
    (attribute
    name: (identifier) @_r (#eq? @_r "Route")
    (attribute_argument_list . (comment)* . (attribute_argument (string_literal) @route.path))))
  (attribute_list
    (attribute name: (identifier) @_v (#any-of? @_v "HttpGet" "HttpPost" "HttpPut" "HttpPatch" "HttpDelete" "HttpHead" "HttpOptions")) @route.part))
(attribute_list
  (attribute name: (identifier) @_v (#any-of? @_v "HttpGet" "HttpPost" "HttpPut" "HttpPatch" "HttpDelete" "HttpHead" "HttpOptions")) @route.part
  (attribute
    name: (identifier) @_r (#eq? @_r "Route")
    (attribute_argument_list . (comment)* . (attribute_argument (string_literal) @route.path))))
(attribute_list
  (attribute
    name: (identifier) @_r (#eq? @_r "Route")
    (attribute_argument_list . (comment)* . (attribute_argument (string_literal) @route.path)))
  (attribute name: (identifier) @_v (#any-of? @_v "HttpGet" "HttpPost" "HttpPut" "HttpPatch" "HttpDelete" "HttpHead" "HttpOptions")) @route.part)
(method_declaration
  (attribute_list
    (attribute name: (identifier) @_v (#any-of? @_v "HttpGet" "HttpPost" "HttpPut" "HttpPatch" "HttpDelete" "HttpHead" "HttpOptions")) @route.part)
  (attribute_list
    (attribute
    name: (identifier) @_r (#eq? @_r "Route")
    (attribute_argument_list . (comment)* . (attribute_argument (string_literal) @route.path.whole (#match? @route.path.whole "^.~?/"))))))
(method_declaration
  (attribute_list
    (attribute
    name: (identifier) @_r (#eq? @_r "Route")
    (attribute_argument_list . (comment)* . (attribute_argument (string_literal) @route.path.whole (#match? @route.path.whole "^.~?/")))))
  (attribute_list
    (attribute name: (identifier) @_v (#any-of? @_v "HttpGet" "HttpPost" "HttpPut" "HttpPatch" "HttpDelete" "HttpHead" "HttpOptions")) @route.part))
(attribute_list
  (attribute name: (identifier) @_v (#any-of? @_v "HttpGet" "HttpPost" "HttpPut" "HttpPatch" "HttpDelete" "HttpHead" "HttpOptions")) @route.part
  (attribute
    name: (identifier) @_r (#eq? @_r "Route")
    (attribute_argument_list . (comment)* . (attribute_argument (string_literal) @route.path.whole (#match? @route.path.whole "^.~?/")))))
(attribute_list
  (attribute
    name: (identifier) @_r (#eq? @_r "Route")
    (attribute_argument_list . (comment)* . (attribute_argument (string_literal) @route.path.whole (#match? @route.path.whole "^.~?/"))))
  (attribute name: (identifier) @_v (#any-of? @_v "HttpGet" "HttpPost" "HttpPut" "HttpPatch" "HttpDelete" "HttpHead" "HttpOptions")) @route.part)
(class_declaration
  (attribute_list
    (attribute
    name: (identifier) @_r (#eq? @_r "Route")
    (attribute_argument_list . (comment)* . (attribute_argument (string_literal) @route.path))))
  (#set! route.tokens)) @route.prefix
; Minimal APIs: app.MapGet("/users/{id}", show), on a MapGroup("/users") too.
(invocation_expression
  function: (member_access_expression
    expression: [(identifier) @route.on (_)]
    name: (identifier) @route.method
      (#any-of? @route.method "MapGet" "MapPost" "MapPut" "MapPatch" "MapDelete"))
  arguments: (argument_list
    . (comment)* . (argument (string_literal) @route.path)
    . (comment)* . (argument
      [
        (identifier) @route.handler
        (member_access_expression name: (identifier) @route.handler)
        (lambda_expression)
      ])) @definition.route
  (#set! route.text "MapGet|MapPost|MapPut|MapPatch|MapDelete ("))
; app.MapGroup("/api").MapGroup("/v1").MapGet("/items", Show): each group goes
; before what is called on it, the outermost first.
(invocation_expression
  function: (member_access_expression
    expression: [(identifier) @route.on (_)]
    name: (identifier) @_g (#eq? @_g "MapGroup"))
  arguments: (argument_list . (comment)* . (argument (string_literal) @route.path))) @route.chain

; app.Map("/legacy", handler): every method. A path from the root only: a
; mapper's Map("dto", x) is no route.
(invocation_expression
  function: (member_access_expression
    expression: [(identifier) @route.on (_)]
    name: (identifier) @_m (#eq? @_m "Map"))
  arguments: (argument_list
    . (comment)* . (argument (string_literal) @route.path (#match? @route.path "^\"/"))
    . (comment)* . (argument
      [
        (identifier) @route.handler
        (member_access_expression name: (identifier) @route.handler)
        (lambda_expression)
      ])) @definition.route
  (#set! route.text "Map (\"/"))
; `var g = app.MapGroup("/api").MapGroup("/v1")`: the groups chained before
; the last one go before its path; `.WithTags(..)` after it changes none.
(variable_declarator
  name: (identifier) @route.binds
  (invocation_expression
    function: (member_access_expression
      expression: [(identifier) @route.on (_)]
      name: (identifier) @_g (#eq? @_g "MapGroup"))
    arguments: (argument_list . (comment)* . (argument (string_literal) @route.path)))) @route.prefix
(variable_declarator
  name: (identifier) @route.binds
  (invocation_expression
    function: (member_access_expression
      expression: (invocation_expression
        function: (member_access_expression
          expression: [(identifier) @route.on (_)]
          name: (identifier) @_g (#eq? @_g "MapGroup"))
        arguments: (argument_list . (comment)* . (argument (string_literal) @route.path)))
      name: (identifier) @_o (#not-eq? @_o "MapGroup")))) @route.prefix

; What starts a program: a static `Main`, `private` or not, that gives `void`, `int`, `Task` or
; `Task<int>`, "with or without a `string[]` parameter", and has no type parameters.
((method_declaration
  !type_parameters
  (modifier) @_static
  returns: (_) @_gives
  name: (identifier) @definition.implicit
  parameters: [
    (parameter_list "(" . ")")
    (parameter_list . (parameter type: (array_type type: (_) @_of rank: (_) @_rank)) .)
    (parameter_list "(" . "params" . type: (array_type type: (_) @_of rank: (_) @_rank))
  ])
  (#eq? @definition.implicit "Main")
  (#eq? @_static "static")
  (#match? @_of "^(string|((global::)?System\\.)?String)$")
  (#match? @_rank "^\\[\\s*\\]$") ; and no `string[,]`
  (#match? @_gives "^(void|int|(global::)?([\\w.]+\\.)?Task(\\s*<\\s*int\\s*>)?)$"))
