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
(type (identifier) @name) @reference.type

; pytest / unittest naming.
((function_definition name: (identifier) @name) @test (#match? @name "^test"))
((class_definition name: (identifier) @name) @test.suite (#match? @name "^Test"))

; Routes. Flask / FastAPI: @app.get("/users/{id}") on the handler — a
; router-named receiver. Django urls.py: path("users/<int:id>/", view).
(decorator
  (call
    function: (attribute
      object: (identifier) @_app (#any-of? @_app "app" "router" "bp" "blueprint" "api")
      attribute: (identifier) @_verb
        (#any-of? @_verb "route" "get" "post" "put" "patch" "delete" "api_route" "websocket"))
    arguments: (argument_list . (string) @literal.route)))
(call
  function: (identifier) @_f (#any-of? @_f "path" "re_path")
  arguments: (argument_list . (string) @literal.route . (_)))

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
