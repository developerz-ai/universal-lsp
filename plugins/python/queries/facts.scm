; Extraction facts for Python, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

(class_definition
  body: (block [
    (function_definition name: (identifier) @name) @definition.method
    (decorated_definition definition: (function_definition name: (identifier) @name) @definition.method)]))
(function_definition
  name: (identifier) @name
  body: (block . (expression_statement (string) @doc))) @definition.function
(class_definition
  name: (identifier) @name
  body: (block . (expression_statement (string) @doc))) @definition.class
; Class attributes, dataclass fields and enum members: `side: float`, `RED = 1`.
(class_definition
  body: (block (expression_statement (assignment left: (identifier) @name) @definition.field)))
; `MAX = 16` in a class body, by its spelling as in a module.
((class_definition
  body: (block (expression_statement (assignment left: (identifier) @name) @definition.constant)))
  (#match? @name "^_*[A-Z][A-Z0-9_]*$"))
; A class over the standard library's `Enum` or `Protocol` is an enum or an interface. By
; the base's own name: one over a class of the project that is one is a class.
((class_definition
  name: (identifier) @name
  superclasses: (argument_list
    [(identifier) @_base (attribute attribute: (identifier) @_base)])) @definition.enum
  (#any-of? @_base "Enum" "IntEnum" "StrEnum" "Flag" "IntFlag" "TextChoices" "IntegerChoices"))
((class_definition
  superclasses: (argument_list
    [(identifier) @_base (attribute attribute: (identifier) @_base)])
  body: (block (expression_statement
    (assignment left: (identifier) @name right: (_)) @definition.enum_member)))
  (#any-of? @_base "Enum" "IntEnum" "StrEnum" "Flag" "IntFlag" "TextChoices" "IntegerChoices")
  (#not-match? @name "^_"))
((class_definition
  name: (identifier) @name
  superclasses: (argument_list [
    (identifier) @_base
    (attribute attribute: (identifier) @_base)
    (subscript value: [(identifier) @_base (attribute attribute: (identifier) @_base)])]))
  @definition.interface
  (#eq? @_base "Protocol"))
; `Id: TypeAlias = str`; `type Matrix = list[Vector]` (3.12).
((module (expression_statement (assignment
  left: (identifier) @name
  type: (type [(identifier) @_alias (attribute attribute: (identifier) @_alias)])) @definition.type))
  (#eq? @_alias "TypeAlias"))
(type_alias_statement left: (type . (identifier) @name .)) @definition.type
(type_alias_statement
  left: (type (generic_type . (identifier) @name))) @definition.type
(import_statement name: (dotted_name) @import.source @import.name) @import
(import_statement
  name: (aliased_import name: (dotted_name) @import.source alias: (identifier) @import.name)) @import
(import_from_statement module_name: (_) @import.source) @import
(import_from_statement name: (dotted_name) @import.name) @import
(import_from_statement (wildcard_import) @import.name) @import
(import_from_statement name: (aliased_import alias: (identifier) @import.name)) @import
(class_definition superclasses: (argument_list (identifier) @name)) @reference.inherit
(class_definition superclasses: (argument_list (attribute attribute: (identifier) @name))) @reference.inherit
; `class Stack(Generic[T])`, `class Repo(abc.Mapping[str, Row])`.
(class_definition
  superclasses: (argument_list
    (subscript
      value: [(identifier) @name (attribute attribute: (identifier) @name)]))) @reference.inherit
; `case Square(side=side):` names the class.
(class_pattern (dotted_name (identifier) @name .)) @reference.type
(decorator (identifier) @name) @reference.decorate
(decorator (attribute attribute: (identifier) @name)) @reference.decorate
(decorator (call function: (identifier) @name)) @reference.decorate
(decorator (call function: (attribute attribute: (identifier) @name))) @reference.decorate
([(assignment left: (identifier) @name) (augmented_assignment left: (identifier) @name)]
  @reference.write)
; `count = 2` with a parameter or local `count` around it writes that, not an outer
; `count`; `run()` after `run = pick()` calls it, and `a: Row` after `Row = pick()` names it.
[
  (assignment left: (identifier) @reference.local)
  (augmented_assignment left: (identifier) @reference.local)
  (call function: (identifier) @reference.local)
  (type (identifier) @reference.local)
]
; Attributes: `self.side = 1`, `order.total += tax`.
([(assignment left: (attribute attribute: (identifier) @name))
  (augmented_assignment left: (attribute attribute: (identifier) @name))] @reference.write)
; It declares the attribute as well, where the class's body does not (which of them, and what a
; base has to do with it: extract/collector_attributes.cpp).
((assignment
  left: (attribute object: (identifier) @_self attribute: (identifier) @name))
  @definition.field.member
  (#eq? @_self "self"))
([
  (pattern_list
    (attribute object: (identifier) @_self attribute: (identifier) @name) @definition.field.member)
  (tuple_pattern
    (attribute object: (identifier) @_self attribute: (identifier) @name) @definition.field.member)
  (list_pattern
    (attribute object: (identifier) @_self attribute: (identifier) @name) @definition.field.member)
  (for_statement left:
    (attribute object: (identifier) @_self attribute: (identifier) @name) @definition.field.member)
  (as_pattern_target
    (attribute object: (identifier) @_self attribute: (identifier) @name) @definition.field.member)
] (#eq? @_self "self"))
; `self.side, n = pair`, `for box.side in all`, `with far() as box.side`.
([
  (pattern_list (attribute attribute: (identifier) @name))
  (tuple_pattern (attribute attribute: (identifier) @name))
  (list_pattern (attribute attribute: (identifier) @name))
  (for_statement left: (attribute attribute: (identifier) @name))
  (as_pattern_target (attribute attribute: (identifier) @name))
] @reference.write)
; A name used as a value: a constant, a function or a class handed on, what an
; attribute is read on, and the attribute itself (`Color.RED`, `self.side`: its receiver
; says whose). None where a parameter or a local of a function around has the name.
((identifier) @name @reference.read @reference.local
  (#not-has-parent? @name
    keyword_argument keyword_pattern dotted_name global_statement nonlocal_statement
    import_from_statement aliased_import))
; `case Color.RED:`.
(case_pattern (dotted_name . (identifier) @name @reference.read @reference.local . (identifier)))
(case_pattern (dotted_name (identifier) . (identifier) @name .)) @reference.read
(type (identifier) @name) @reference.type
; `till: "Till"`, `-> "Till"`, `List["Till"]`: a name in a string, for what is defined further
; down. What `Literal["asc"]` and `Annotated[int, "text"]` have in one is a value.
([
  (typed_parameter type: (type (string (string_content) @name)))
  (typed_default_parameter type: (type (string (string_content) @name)))
  (assignment type: (type (string (string_content) @name)))
  (function_definition return_type: (type (string (string_content) @name)))
  (generic_type
    (identifier) @_of (#not-any-of? @_of "Literal" "Annotated")
    (type_parameter (type (string (string_content) @name))))
] @reference.type (#match? @name "^[A-Za-z_][A-Za-z0-9_]*$"))

; pytest / unittest naming.
((function_definition name: (identifier) @name) @test (#match? @name "^test"))
((class_definition name: (identifier) @name) @test.suite (#match? @name "^Test"))
; A method of a class that is built on nothing and is not called Test...: neither of them has one
; there (`def test_connection(self)` of a database).
(class_definition
  name: (identifier) @_c (#not-match? @_c "^Test")
  !superclasses
  body: (block [
    (function_definition name: (identifier) @name) @test.named
    (decorated_definition definition:
      (function_definition name: (identifier) @name) @test.named)
  ] (#match? @name "^test")))

; pytest: a function under a decorator called `fixture` is run for whoever takes its name: by a
; parameter of a test or of another fixture, or in a string.
(decorated_definition
  (decorator [
    (identifier) @_f
    (attribute attribute: (identifier) @_f)
    (call function: [(identifier) @_f (attribute attribute: (identifier) @_f)])])
  definition: (function_definition) @provider
  (#any-of? @_f "fixture" "yield_fixture"))
(decorated_definition
  (decorator (call
    function: [(identifier) @_f (attribute attribute: (identifier) @_f)]
      (#any-of? @_f "fixture" "yield_fixture")
    arguments: (argument_list (keyword_argument
      name: (identifier) @_k (#eq? @_k "name")
      value: (string (string_content) @provider.name)))))
  definition: (function_definition) @provider)
(decorated_definition
  (decorator (call
    function: [(identifier) @_f (attribute attribute: (identifier) @_f)]
      (#any-of? @_f "fixture" "yield_fixture")
    arguments: (argument_list (keyword_argument
      name: (identifier) @_k (#eq? @_k "autouse")
      value: (true)))))
  definition: (function_definition) @provider.everywhere)
; A parameter with a default is not filled.
(function_definition
  name: (identifier) @_t (#match? @_t "^test")
  parameters: (parameters [
    (identifier) @name @reference.provided
    (typed_parameter . (identifier) @name @reference.provided)
  ] (#not-any-of? @name "self" "cls" "request")))
(decorated_definition
  (decorator [
    (identifier) @_f
    (attribute attribute: (identifier) @_f)
    (call function: [(identifier) @_f (attribute attribute: (identifier) @_f)])])
  definition: (function_definition parameters: (parameters [
    (identifier) @name @reference.provided
    (typed_parameter . (identifier) @name @reference.provided)
  ] (#not-any-of? @name "self" "cls" "request")))
  (#any-of? @_f "fixture" "yield_fixture"))
(call
  function: (attribute attribute: (identifier) @_u (#any-of? @_u "usefixtures" "getfixturevalue"))
  arguments: (argument_list (string (string_content) @name @reference.provided)))
; `parametrize("till,cash", ...)` hands these itself, but for what it says is `indirect`: to the
; test under it, to each of the class under it, and as the `pytestmark` of a class or a file to
; each in that.
(decorator (call
  function: (attribute attribute: (identifier) @_p (#eq? @_p "parametrize"))
  arguments: [
    (argument_list . [
      (string (string_content) @reference.provided.not)
      (list (string (string_content) @reference.provided.not))
      (tuple (string (string_content) @reference.provided.not))
    ])
    (argument_list (keyword_argument
      name: (identifier) @_n (#eq? @_n "argnames")
      value: [
        (string (string_content) @reference.provided.not)
        (list (string (string_content) @reference.provided.not))
        (tuple (string (string_content) @reference.provided.not))
      ]))
  ] @_a (#not-match? @_a "indirect")))
(assignment
  left: (identifier) @_m (#eq? @_m "pytestmark")
  right: [
    (call
      function: (attribute attribute: (identifier) @_p)
      arguments: [
        (argument_list . [
          (string (string_content) @reference.provided.not)
          (list (string (string_content) @reference.provided.not))
          (tuple (string (string_content) @reference.provided.not))
        ])
        (argument_list (keyword_argument
          name: (identifier) @_n (#eq? @_n "argnames")
          value: [
            (string (string_content) @reference.provided.not)
            (list (string (string_content) @reference.provided.not))
            (tuple (string (string_content) @reference.provided.not))
          ]))
      ] @_a)
    (list (call
      function: (attribute attribute: (identifier) @_p)
      arguments: [
        (argument_list . [
          (string (string_content) @reference.provided.not)
          (list (string (string_content) @reference.provided.not))
          (tuple (string (string_content) @reference.provided.not))
        ])
        (argument_list (keyword_argument
          name: (identifier) @_n (#eq? @_n "argnames")
          value: [
            (string (string_content) @reference.provided.not)
            (list (string (string_content) @reference.provided.not))
            (tuple (string (string_content) @reference.provided.not))
          ]))
      ] @_a))
  ]
  (#eq? @_p "parametrize")
  (#not-match? @_a "indirect"))

; Environment variables: os.getenv("X"), os.environ["X"], os.environ.get("X").
(call
  function: (attribute
    object: (identifier) @_os (#eq? @_os "os")
    attribute: (identifier) @_g (#eq? @_g "getenv"))
  arguments: (argument_list . (string) @literal.env_var))
(call
  function: (attribute
    object: (attribute
      object: (identifier) @_os (#eq? @_os "os")
      attribute: (identifier) @_e (#eq? @_e "environ"))
    attribute: (identifier) @_g (#any-of? @_g "get" "setdefault" "pop"))
  arguments: (argument_list . (string) @literal.env_var))
(subscript
  value: (attribute
    object: (identifier) @_os (#eq? @_os "os")
    attribute: (identifier) @_e (#eq? @_e "environ"))
  subscript: (string) @literal.env_var)

; SQL table names: SQLAlchemy __tablename__, Django Meta.db_table.
(class_definition
  body: (block
    (expression_statement
      (assignment
        left: (identifier) @_t (#any-of? @_t "__tablename__" "db_table")
        right: (string) @literal.sql_table))))

; What binds a name of the module and is no definition of it: a value given under a condition, to
; one of several, by a loop, a `with` or an `except`, or in a function that says `global run`: what
; is a function's or a class's own is left out of these. `= None` gives nothing that can be called
; or has members. (extract/python_names.hpp)
; These start at the statement and ask for its parent: a pattern that starts at `module` or `block`
; is open until that ends, and every node in there is held against it.
((expression_statement (assignment
  left: (identifier) @literal.assigned right: (_) @_v)) @_statement
  (#not-eq? @_v "None") (#has-parent? @_statement block))
; Python 2 takes a parameter apart: `def total((shape, limit)):`.
([
  (pattern_list [(identifier) @literal.assigned (list_splat_pattern (identifier) @literal.assigned)])
  (tuple_pattern [(identifier) @literal.assigned (list_splat_pattern (identifier) @literal.assigned)])
  (list_pattern [(identifier) @literal.assigned (list_splat_pattern (identifier) @literal.assigned)])
] (#not-has-ancestor? @literal.assigned lambda for_in_clause parameters))
([
  (for_statement left: (identifier) @literal.assigned)
  (as_pattern_target (identifier) @literal.assigned)
  (as_pattern_target (tuple (identifier) @literal.assigned))
  (as_pattern_target (list (identifier) @literal.assigned))
  (assignment right: (assignment left: (identifier) @literal.assigned))
  (augmented_assignment left: (identifier) @literal.assigned)
  (named_expression name: (identifier) @literal.assigned)
  (delete_statement (identifier) @literal.assigned)
  (delete_statement (expression_list (identifier) @literal.assigned))
] (#not-has-ancestor? @literal.assigned lambda for_in_clause))
; `limit: int` gives it none.
((expression_statement (assignment
  left: (identifier) @literal.declared type: (_) !right)) @_statement
  (#has-parent? @_statement module))
; `__all__ = ["run", "open"]`: what a star takes. It is told where that is one plain list; any
; other element, value or use of it is one more thing that gives it a value.
((expression_statement (assignment
  left: (identifier) @_all
  right: [
    (list (string (string_content) @literal.exported))
    (tuple (string (string_content) @literal.exported))
  ])) @_statement
  (#eq? @_all "__all__") (#has-parent? @_statement module))
((expression_statement (assignment
  left: (identifier) @literal.assigned
  right: [
    (list (_) @_each)
    (tuple (_) @_each)
  ])) @_statement
  (#eq? @literal.assigned "__all__") (#has-parent? @_statement module)
  (#not-match? @_each "^(#.*|\"[A-Za-z0-9_]*\"|'[A-Za-z0-9_]*')$"))
((expression_statement (assignment
  left: (identifier) @literal.assigned right: (_) @_value)) @_statement
  (#eq? @literal.assigned "__all__") (#has-parent? @_statement module)
  (#not-match? @_value "^[\\[(]"))
((expression_statement (assignment
  left: (identifier) @literal.assigned
  right: [
    (binary_operator) (call) (subscript) (attribute) (list_comprehension) (generator_expression)
    (parenthesized_expression) (conditional_expression) (boolean_operator) (comparison_operator)
  ])) @_statement
  (#eq? @literal.assigned "__all__") (#has-parent? @_statement module))
(expression_statement (call function: (attribute
  object: (identifier) @literal.assigned (#eq? @literal.assigned "__all__"))))
(assignment left: (subscript
  value: (identifier) @literal.assigned (#eq? @literal.assigned "__all__")))

; Parameter declarations: FileFacts::params, not definitions (no symbol row,
; no graph node). Plain, default, typed, typed-default and splat parameters,
; each with its list; a splat collector cannot be bound by a keyword.
(parameters (identifier) @parameter) @parameter.list
(parameters (default_parameter name: (identifier) @parameter)) @parameter.list
(parameters (typed_parameter (identifier) @parameter)) @parameter.list
(parameters (typed_parameter (list_splat_pattern (identifier) @parameter.collector))) @parameter.list
(parameters (typed_parameter (dictionary_splat_pattern (identifier) @parameter.collector))) @parameter.list
(parameters (typed_default_parameter name: (identifier) @parameter)) @parameter.list
(parameters (list_splat_pattern (identifier) @parameter.collector)) @parameter.list
(parameters (dictionary_splat_pattern (identifier) @parameter.collector)) @parameter.list

; `f(tags=...)` names a parameter of the callee: it is a read ref, not a
; definition or a lexical local. This is what lands in FileFacts::refs.
(keyword_argument name: (identifier) @reference.read)
(keyword_argument value: (identifier) @reference.read)
(keyword_argument value: (identifier) @name @reference.read @reference.local)

; Match only a bare return operand in the function's own block.
(function_definition body: (block (return_statement . (identifier) @reference.parameter_read .)))

; Routes. FastAPI, Flask, aiohttp: @router.get("/users/{id}") on a function;
; Flask's route() without `methods` is a GET. The path by place, or as FastAPI's
; `path=` and Flask's `rule=`, in any place: their gate is the decorator's call.
(decorated_definition
  (decorator
    (call
      function: (attribute
        object: [(identifier) @route.on (attribute attribute: (identifier) @route.on)]
        attribute: (identifier) @route.method
          (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "api_route" "websocket"))
      arguments: (argument_list
        . (comment)* . (string (string_content)? @route.path (#match? @route.path "^/"))))) @definition.route
  definition: [(function_definition) (class_definition)] @route.handler
  (#set! route.text "@.get|@.post|@.put|@.patch|@.delete|@.head|@.options|@.api_route|@.websocket ('/ (\"/ (r'/ (r\"/ (R'/ (R\"/ ('' (\"\""))
(decorated_definition
  (decorator
    (call
      function: (attribute
        object: [(identifier) @route.on (attribute attribute: (identifier) @route.on)]
        attribute: (identifier) @route.method
          (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "api_route" "websocket"))
      arguments: (argument_list
        (keyword_argument
          name: (identifier) @_k (#eq? @_k "path")
          value: (string (string_content)? @route.path (#match? @route.path "^/")))))) @definition.route
  definition: [(function_definition) (class_definition)] @route.handler
  (#set! route.text "@.get|@.post|@.put|@.patch|@.delete|@.head|@.options|@.api_route|@.websocket ("))
(decorated_definition
  (decorator
    (call
      function: (attribute
        object: [(identifier) @route.on (attribute attribute: (identifier) @route.on)]
        attribute: (identifier) @_route (#eq? @_route "route"))
      arguments: (argument_list
        . (comment)* . (string (string_content)? @route.path (#match? @route.path "^/"))))) @definition.route
  definition: [(function_definition) (class_definition)] @route.handler
  (#set! route.method "GET")
  (#set! route.text "@.route ('/ (\"/ (r'/ (r\"/ (R'/ (R\"/ ('' (\"\""))
(decorated_definition
  (decorator
    (call
      function: (attribute
        object: [(identifier) @route.on (attribute attribute: (identifier) @route.on)]
        attribute: (identifier) @_route (#eq? @_route "route"))
      arguments: (argument_list
        (keyword_argument
          name: (identifier) @_k (#eq? @_k "rule")
          value: (string (string_content)? @route.path (#match? @route.path "^/")))))) @definition.route
  definition: [(function_definition) (class_definition)] @route.handler
  (#set! route.method "GET")
  (#set! route.text "@.route ("))
(decorator
  (call
    arguments: (argument_list
      (keyword_argument
        name: (identifier) @_k (#eq? @_k "methods")
        value: [
          (list (string (string_content) @route.method))
          (tuple (string (string_content) @route.method))
          (set (string (string_content) @route.method))
        ])))) @route.part
; add_api_route and add_url_rule: a GET unless `methods` says otherwise.
(call
  function: (attribute
    object: [(identifier) @route.on (attribute attribute: (identifier) @route.on)]
    attribute: (identifier) @_add (#any-of? @_add "add_api_route" "add_url_rule"))
  arguments: (argument_list
    . (comment)* . (string (string_content) @route.path (#match? @route.path "^/"))
    [
      (identifier) @route.handler
      (attribute attribute: (identifier) @route.handler)
      (keyword_argument
        name: (identifier) @_k (#any-of? @_k "view_func" "endpoint")
        value: [(identifier) @route.handler (attribute attribute: (identifier) @route.handler)])
    ]) @definition.route
  (#set! route.method "GET")
  (#set! route.text "add_api_route|add_url_rule ("))
(call
  function: (attribute attribute: (identifier) @_add (#any-of? @_add "add_api_route" "add_url_rule"))
  arguments: (argument_list
    (keyword_argument
      name: (identifier) @_k (#eq? @_k "methods")
      value: [
        (list (string (string_content) @route.method))
        (tuple (string (string_content) @route.method))
        (set (string (string_content) @route.method))
      ])) @route.part)
; router = APIRouter(prefix="/users"), app.include_router(router, prefix="/api").
(assignment
  left: (identifier) @route.binds
  right: (call
    function: [(identifier) @_f (attribute attribute: (identifier) @_f)]
      (#any-of? @_f "APIRouter" "Blueprint")
    arguments: (argument_list
      (keyword_argument
        name: (identifier) @_k (#any-of? @_k "prefix" "url_prefix")
        value: (string (string_content) @route.path))))) @route.prefix
(call
  function: (attribute
    object: (identifier) @route.on
    attribute: (identifier) @_i (#eq? @_i "include_router"))
  arguments: (argument_list
    . (identifier) @route.mounts
    (keyword_argument
      name: (identifier) @_k (#eq? @_k "prefix")
      value: (string (string_content) @route.path)))) @route.prefix
; Django: path("users/<int:id>/", views.show) in `urlpatterns`, a list of its
; own or one side of a `+`; what include() names is another file's.
(_
  left: (identifier) @_urls (#eq? @_urls "urlpatterns")
  right: [
    (list (call
      function: (identifier) @_p (#any-of? @_p "path" "re_path" "url")
      arguments: (argument_list
        . (comment)* . (string (string_content)? @route.path)
        . [
          (identifier) @route.handler
          (attribute attribute: (identifier) @route.handler)
          (call
            function: (attribute
              object: [
                (identifier) @route.handler
                (attribute attribute: (identifier) @route.handler)
              ]
              attribute: (identifier) @_v (#eq? @_v "as_view")))
        ]) @definition.route))
    (binary_operator (list (call
      function: (identifier) @_p (#any-of? @_p "path" "re_path" "url")
      arguments: (argument_list
        . (comment)* . (string (string_content)? @route.path)
        . [
          (identifier) @route.handler
          (attribute attribute: (identifier) @route.handler)
          (call
            function: (attribute
              object: [
                (identifier) @route.handler
                (attribute attribute: (identifier) @route.handler)
              ]
              attribute: (identifier) @_v (#eq? @_v "as_view")))
        ]) @definition.route)))
  ]
  (#set! route.text "urlpatterns"))
; urlpatterns.append(path(...)), urlpatterns.extend([path(...), ...]).
(call
  function: (attribute
    object: (identifier) @_urls (#eq? @_urls "urlpatterns")
    attribute: (identifier) @_a (#any-of? @_a "append" "extend" "insert"))
  arguments: (argument_list
    [
      (call
        function: (identifier) @_p (#any-of? @_p "path" "re_path" "url")
        arguments: (argument_list
          . (comment)* . (string (string_content)? @route.path)
          . [
            (identifier) @route.handler
            (attribute attribute: (identifier) @route.handler)
            (call
              function: (attribute
                object: [
                  (identifier) @route.handler
                  (attribute attribute: (identifier) @route.handler)
                ]
                attribute: (identifier) @_v (#eq? @_v "as_view")))
          ]) @definition.route)
      (list (call
        function: (identifier) @_p (#any-of? @_p "path" "re_path" "url")
        arguments: (argument_list
          . (comment)* . (string (string_content)? @route.path)
          . [
            (identifier) @route.handler
            (attribute attribute: (identifier) @route.handler)
            (call
              function: (attribute
                object: [
                  (identifier) @route.handler
                  (attribute attribute: (identifier) @route.handler)
                ]
                attribute: (identifier) @_v (#eq? @_v "as_view")))
          ]) @definition.route))
    ])
  (#set! route.text "urlpatterns"))

; `till[0]`, `with till:`: Python runs these by their name. `Till()` is a use of `__init__`.
((function_definition name: (identifier) @definition.implicit)
  (#match? @definition.implicit "^__.*__$")
  (#not-eq? @definition.implicit "__init__"))
