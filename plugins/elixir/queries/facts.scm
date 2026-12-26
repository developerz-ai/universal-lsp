; Extraction facts for Elixir, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; alias / import / require / use name a module, not a file. Only `alias` and
; `as:` give it a short name.
(call
  target: (identifier) @_k (#any-of? @_k "alias" "import" "require" "use")
  (arguments . (alias) @import.source)) @import
; alias Shop.Store (with no options, or with one that is not `as:`)
((call
  target: (identifier) @_k (#eq? @_k "alias")
  (arguments . (alias) @import.source @import.name .)) @import
  (#strip! @import.name "^.*\\."))
((call
  target: (identifier) @_k (#eq? @_k "alias")
  (arguments
    . (alias) @import.source @import.name
    . (keywords . (pair key: (keyword) @_warn (#match? @_warn "^warn:")) .) .)) @import
  (#strip! @import.name "^.*\\."))
; alias Shop.Store, as: Stock
(call
  target: (identifier) @_k (#any-of? @_k "alias" "require")
  (arguments
    . (alias) @import.source
    (keywords
      (pair key: (keyword) @_as (#match? @_as "^as:") value: (alias) @import.name)))) @import
; alias Shop.{Repo, Item}: one import for each.
(call
  target: (identifier) @_k (#any-of? @_k "alias" "import" "require" "use")
  (arguments
    . (dot
      left: (alias) @import.prefix
      right: (tuple (alias) @import.source @import))))
((call
  target: (identifier) @_k (#eq? @_k "alias")
  (arguments
    . (dot
      left: (alias)
      right: (tuple (alias) @import.name @import))))
  (#strip! @import.name "^.*\\."))

; Typespecs: `get(id)` in a @spec calls nothing, and its types are no uses.
(unary_operator
  operator: "@"
  operand: (call
    target: (identifier) @_a
      (#any-of? @_a "spec" "callback" "macrocallback" "type" "typep" "opaque"))) @reference.skip

; What a typespec declares: `@type t :: ...`, `@typep state(a) :: ...`, and the
; functions a behaviour asks for: `@callback area(t()) :: float()`.
(unary_operator
  operator: "@"
  operand: (call
    target: (identifier) @_a (#any-of? @_a "type" "typep" "opaque")
    (arguments
      (binary_operator
        left: [(identifier) @name (call target: (identifier) @name)]
        operator: "::")))) @definition.type
(unary_operator
  operator: "@"
  operand: (call
    target: (identifier) @_a (#any-of? @_a "callback" "macrocallback")
    (arguments [
      (binary_operator
        left: (call target: (identifier) @name)
        operator: "::")
      ; `@callback fetch(key) :: key when key: term()`
      (binary_operator
        left: (binary_operator
          left: (call target: (identifier) @name)
          operator: "::")
        operator: "when")]))) @definition.function
; `@behaviour Pricer` in a module's own body: the module implements it. Quoted
; in a macro (`__using__`) it is the using module's, which is not known here:
; a type reference, like any module named as a value.
(call
  target: (identifier) @_m (#eq? @_m "defmodule")
  (do_block
    (unary_operator
      operator: "@"
      operand: (call
        target: (identifier) @_b (#eq? @_b "behaviour")
        (arguments (alias) @name))) @reference.inherit))

; ExUnit: describe "..." do / test "..." do.
(call
  target: (identifier) @_k (#eq? @_k "describe")
  (arguments . (string (quoted_content) @name))
  (do_block)) @test.suite
(call
  target: (identifier) @_k (#eq? @_k "test")
  (arguments . (string (quoted_content) @name))) @test

; Environment variables: System.get_env("X"), System.fetch_env!("X").
(call
  target: (dot
    left: (alias) @_m (#eq? @_m "System")
    right: (identifier) @_f (#any-of? @_f "get_env" "fetch_env" "fetch_env!"))
  (arguments . (string) @literal.env_var))

; defimpl Proto, for: Type do def f ... end defines f in module Proto.Type,
; wherever the defimpl sits (absolute, not under an enclosing defmodule).
(call
  target: (identifier) @_k (#eq? @_k "defimpl")
  (arguments
    . (alias) @qualifier.absolute
    (keywords
      (pair key: (keyword) @_f (#eq? @_f "for: ") value: (alias) @qualifier.absolute)))
  (do_block
    (call
      target: (identifier) @_d (#any-of? @_d "def" "defp")
      (arguments
        [
          (identifier) @name
          (call target: (identifier) @name)
          (binary_operator left: (call target: (identifier) @name) operator: "when")
        ])) @definition.function))
; `for: [A, B]` defines a separate implementation module for each target.
(call
  target: (identifier) @_k (#eq? @_k "defimpl")
  (arguments
    . (alias) @qualifier.absolute
    (keywords
      (pair key: (keyword) @_f (#eq? @_f "for: ") value: (list) @qualifier.targets)))
  (do_block
    (call
      target: (identifier) @_d (#any-of? @_d "def" "defp")
      (arguments
        [
          (identifier) @name
          (call target: (identifier) @name)
          (binary_operator left: (call target: (identifier) @name) operator: "when")
        ])) @definition.function))
; Without `for:` (inside the implementing module) the module is
; Proto.<Enclosing>: the protocol is a prefix of the enclosing module's full
; name (Outer.Inner when nested).
(call
  target: (identifier) @_k (#eq? @_k "defimpl")
  (arguments . (alias) @qualifier.prefix .)
  (do_block
    (call
      target: (identifier) @_d (#any-of? @_d "def" "defp")
      (arguments
        [
          (identifier) @name
          (call target: (identifier) @name)
          (binary_operator left: (call target: (identifier) @name) operator: "when")
        ])) @definition.function))

; defstruct / defexception keys are fields of the enclosing module. A keyword
; list (`side: 0.0`) captures a `keyword` node whose text ends in `: `, so
; @name.tail cuts the name and its range at the colon; an atom list (`:message`)
; is trimmed at the front with #strip!, as elsewhere. A mixed list (`[:id,
; name: ""]`) puts its keyword pairs under a `(keywords)` inside the `(list)`.
(call
  target: (identifier) @_k (#eq? @_k "defstruct")
  (arguments (keywords (pair key: (keyword) @name @name.tail))))
@definition.field
(call
  target: (identifier) @_k (#eq? @_k "defstruct")
  (arguments (list (keywords (pair key: (keyword) @name @name.tail)))))
@definition.field
((call
  target: (identifier) @_k (#eq? @_k "defstruct")
  (arguments (list (atom) @name)))
 @definition.field
 (#strip! @name "^:"))
(call
  target: (identifier) @_k (#eq? @_k "defexception")
  (arguments (keywords (pair key: (keyword) @name @name.tail))))
@definition.field
(call
  target: (identifier) @_k (#eq? @_k "defexception")
  (arguments (list (keywords (pair key: (keyword) @name @name.tail)))))
@definition.field
((call
  target: (identifier) @_k (#eq? @_k "defexception")
  (arguments (list (atom) @name)))
 @definition.field
 (#strip! @name "^:"))

; Field uses: `u.age` reads a field of the value's type (the C# member model:
; @reference.read + @qualifier), and a struct literal or map update names
; fields of the struct's module. A keyword key uses @name.tail too.
(dot left: (_) @qualifier right: (identifier) @name) @reference.read
(map
  (struct (alias) @qualifier)
  (map_content (keywords (pair key: (keyword) @name @name.tail)))) @reference.read
(map
  (map_content
    (binary_operator
      left: (identifier) @qualifier
      operator: "|"
      right: (keywords (pair key: (keyword) @name @name.tail))))) @reference.read
; Keep unknown map keys visible too, without inventing an owner. The owned
; patterns above win when both capture the same key.
((keywords (pair key: (keyword) @name @name.tail))
 @reference.read
 (#has-ancestor? @name map))

; SQL table names: Ecto `schema "users" do`.
(call
  target: (identifier) @_s (#eq? @_s "schema")
  (arguments . (string) @literal.sql_table)
  (do_block))

; A capture names the function it wraps: `&load/1`. `&Repo.get/1` is a remote
; call to tags.scm.
(unary_operator
  operator: "&"
  operand: (binary_operator
    left: (identifier) @name
    operator: "/"
    right: (integer))) @reference.call

; Modules named as values: the struct `%User{}`, an argument (`plug Auth`,
; `Repo.get(User, id)`) and `@behaviour Pricer`. The directives and definitions
; that name a module have their own facts.
(struct (alias) @name) @reference.type
(call
  target: (identifier) @_k
    (#not-any-of? @_k "alias" "import" "require" "use" "defmodule" "defprotocol" "defimpl")
  (arguments (alias) @name)) @reference.type
(call target: (dot) (arguments (alias) @name)) @reference.type
; `defdelegate f(x), to: Repo`: a read, because the hints take `to: Repo` after a
; type reference for an annotation of a variable `to`.
(call
  target: (identifier) @_d (#eq? @_d "defdelegate")
  (arguments
    (keywords
      (pair key: (keyword) @_t (#match? @_t "^to:") value: (alias) @name)))) @reference.read

; Routes. Phoenix: get "/users/:id", UserController, :show, in a
; scope "/api", MyAppWeb that goes before both; resources makes seven.
(call
  target: (identifier) @route.method (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options")
  (arguments
    . (comment)* . (string (quoted_content) @route.path)
    . (comment)* . (alias) @route.controller
    . (comment)* . (atom) @route.action) @definition.route
  (#set! route.text "get|post|put|patch|delete|head|options \"/ (\"/"))
; get "/health", HealthPlug, [] (or no options): a plug serves it, by its own
; call/2; no function is named.
(call
  target: (identifier) @route.method (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options")
  (arguments
    . (comment)* . (string (quoted_content) @route.path)
    . (comment)* . (alias)
    . (comment)* . (list) .) @definition.route
  (#set! route.text "get|post|put|patch|delete|head|options \"/ (\"/"))
(call
  target: (identifier) @route.method (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options")
  (arguments
    . (comment)* . (string (quoted_content) @route.path)
    . (comment)* . (alias) .) @definition.route
  (#set! route.text "get|post|put|patch|delete|head|options \"/ (\"/"))
; live "/dashboard", DashboardLive is a GET; forward "/api", ApiRouter takes every
; method. The module serves them by callbacks of its own: no function is named.
(call
  target: (identifier) @_l (#eq? @_l "live")
  (arguments
    . (comment)* . (string (quoted_content) @route.path)
    . (comment)* . (alias)) @definition.route
  (#set! route.method "GET")
  (#set! route.text "live \"/ (\"/"))
(call
  target: (identifier) @_f (#eq? @_f "forward")
  (arguments
    . (comment)* . (string (quoted_content) @route.path)
    . (comment)* . (alias)) @definition.route
  (#set! route.text "forward \"/ (\"/"))
(call
  target: (identifier) @_r (#eq? @_r "resources")
  (arguments
    . (comment)* . (string (quoted_content) @route.path)
    . (comment)* . (alias) @route.controller) @definition.route
  (#set! route.resources "phoenix")
  (#set! route.text "resources \"/ (\"/"))
(arguments
  (keywords
    (pair
      key: (keyword) @_k (#match? @_k "^only")
      value: (list) @route.only))) @route.part
(arguments
  (keywords
    (pair
      key: (keyword) @_k (#match? @_k "^except")
      value: (list) @route.except))) @route.part
(call
  target: (identifier) @_s (#eq? @_s "scope")
  (arguments . (comment)* . (string (quoted_content) @route.path))
  (do_block)) @route.prefix
(call
  target: (identifier) @_s (#eq? @_s "scope")
  (arguments . (string(comment)* . ) . (comment)* . (alias) @route.module)
  (do_block)) @route.prefix

; What is said of a function is an attribute above it, its @spec and @impl between.
(unary_operator
  operator: "@"
  operand: (call
    target: (identifier) @_a (#any-of? @_a "doc" "typedoc")
    (arguments . [(string) (sigil)] @doc))) @doc.attribute
(unary_operator
  operator: "@"
  operand: (call
    target: (identifier) @_a
    (#any-of? @_a "doc" "typedoc" "spec" "impl" "deprecated" "since" "dialyzer"))) @doc.attribute
; What is said of a module opens it.
(call
  target: (identifier) @_k (#eq? @_k "defmodule")
  (arguments . (alias) @name)
  (do_block
    . (unary_operator
      operator: "@"
      operand: (call
        target: (identifier) @_m (#eq? @_m "moduledoc")
        (arguments . [(string) (sigil)] @doc))))) @definition.module
(call
  target: (identifier) @_k (#eq? @_k "defprotocol")
  (arguments . (alias) @name)
  (do_block
    . (unary_operator
      operator: "@"
      operand: (call
        target: (identifier) @_m (#eq? @_m "moduledoc")
        (arguments . [(string) (sigil)] @doc))))) @definition.interface
