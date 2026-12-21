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
; `self.label = ...` declares no field here: a member written in a method takes
; the type hint of a parameter of its name out of the method and into the class
; (`def __init__(self, name: str): self.name = name`), where sibling methods
; would read it. Pinned by tests/plugins/python/attributes.py.
; `type Matrix = list[Vector]` (3.12).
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
(assignment left: (identifier) @name) @reference.write
; `count = 2` with a parameter or local `count` around it writes that, not an outer `count`.
(assignment left: (identifier) @reference.local)
(type (identifier) @name) @reference.type

; pytest / unittest naming.
((function_definition name: (identifier) @name) @test (#match? @name "^test"))
((class_definition name: (identifier) @name) @test.suite (#match? @name "^Test"))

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
