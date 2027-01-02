; Extraction facts for Elixir, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; alias / import / require / use name a module, not a file. Only `alias` and
; `as:` give it a short name. `__MODULE__.Entry` is one too, the grammar's `dot`.
(call
  target: (identifier) @_k (#any-of? @_k "alias" "import" "require" "use")
  (arguments . [(alias) (dot left: (identifier) right: (alias))] @import.source)) @import
; alias Shop.Store (with no options, or with one that is not `as:`)
((call
  target: (identifier) @_k (#eq? @_k "alias")
  (arguments . [(alias) (dot left: (identifier) right: (alias))] @import.source @import.name .)) @import
  (#strip! @import.name "^.*\\."))
((call
  target: (identifier) @_k (#eq? @_k "alias")
  (arguments
    . [(alias) (dot left: (identifier) right: (alias))] @import.source @import.name
    . (keywords . (pair key: (keyword) @_warn (#match? @_warn "^warn:")) .) .)) @import
  (#strip! @import.name "^.*\\."))
; alias Shop.Store, as: Stock
(call
  target: (identifier) @_k (#any-of? @_k "alias" "require")
  (arguments
    . [(alias) (identifier) (dot left: (identifier) right: (alias))] @import.source
    (keywords
      (pair key: (keyword) @_as (#match? @_as "^as:") value: (alias) @import.name)))) @import
; alias Shop.{Repo, Item}: one import for each.
(call
  target: (identifier) @_k (#any-of? @_k "alias" "import" "require" "use")
  (arguments
    . (dot
      left: [(alias) (identifier)] @import.prefix
      right: (tuple (alias) @import.source @import))))
((call
  target: (identifier) @_k (#eq? @_k "alias")
  (arguments
    . (dot
      left: [(alias) (identifier)]
      right: (tuple (alias) @import.name @import))))
  (#strip! @import.name "^.*\\."))

; Typespecs: `get(id)` in a @spec calls nothing, and its types are no uses. A key of
; `%__MODULE__{side: float()}` is one: it reads the field.
(unary_operator
  operator: "@"
  operand: (call
    target: (identifier) @_a
      (#any-of? @_a "spec" "callback" "macrocallback" "type" "typep" "opaque")))
  @reference.skip.unowned @scope.pattern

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

; The keys of a struct are the fields of its module: `defstruct [:id, name: ""]`,
; `defexception message: "none"`, and what the list adds in `defstruct @enforce_keys ++ [tags: []]`.
; The grammar has `name: ` as one token.
((call
  target: (identifier) @_k (#any-of? @_k "defstruct" "defexception")
  (arguments [
    (keywords (pair key: (keyword) @name) @definition.field)
    (list (keywords (pair key: (keyword) @name) @definition.field))
    (binary_operator
      operator: "++"
      right: (list (keywords (pair key: (keyword) @name) @definition.field)))
  ]))
  (#strip! @name ":\\s$"))
((call
  target: (identifier) @_k (#any-of? @_k "defstruct" "defexception")
  (arguments [
    (list (atom) @name @definition.field)
    (binary_operator operator: "++" right: (list (atom) @name @definition.field))
    (binary_operator left: (list (atom) @name @definition.field) operator: "++")
  ]))
  (#strip! @name "^:"))
; `@enforce_keys [:id]` names them again.
((unary_operator
  operator: "@"
  operand: (call
    target: (identifier) @_a (#eq? @_a "enforce_keys")
    (arguments (list (atom) @name @reference.read))))
  (#strip! @name "^:")
  (#set! reference.receiver "__MODULE__"))

; What stands in a pattern is read: `%User{name: n}` in a head, a clause or before a `=`
; takes the name out, anywhere else it sets it.
(call
  target: (identifier) @_k (#any-of? @_k "def" "defp" "defmacro" "defmacrop")
  (arguments [
    (call (arguments [(map) (list) (tuple) (binary_operator operator: "=")] @scope.pattern))
    (binary_operator
      left: (call (arguments [(map) (list) (tuple) (binary_operator operator: "=")] @scope.pattern))
      operator: "when")]))
(stab_clause left: (_) @scope.pattern)
(binary_operator left: (_) @scope.pattern operator: ["=" "<-" "\\\\"])
(call
  target: (identifier) @_m (#eq? @_m "match?")
  (arguments . (_) @scope.pattern))

; `%User{name: n}`, `%User{user | name: n}`: whose key it is, is written. A module, or
; `__MODULE__`; `%kind{}` binds a variable. `struct!(User, name: n)` takes a value as well.
((map
  (struct (_) @qualifier (#match? @qualifier "^(__MODULE__|[A-Z])"))
  (map_content [
    (keywords (pair key: (keyword) @name))
    (binary_operator operator: "|" right: (keywords (pair key: (keyword) @name)))
  ])) @reference.write
  (#strip! @name ":\\s$"))
((call
  target: (identifier) @_s (#any-of? @_s "struct" "struct!")
  (arguments . (_) @qualifier (keywords (pair key: (keyword) @name)))) @reference.write
  (#strip! @name ":\\s$"))
; `%{user | name: n}` and `user.name`: of what `user` holds. With arguments, or on a module,
; it is a call (tags.scm).
((map
  . (map_content
    (binary_operator
      left: (_) @qualifier
      operator: "|"
      right: (keywords (pair key: (keyword) @name))))) @reference.write
  (#strip! @name ":\\s$"))
(call
  target: (dot
    left: [
      (identifier) (call) (access_call) (unary_operator) (block) (map)
    ] @qualifier (#not-eq? @qualifier "__MODULE__")
    right: (identifier) @name) .) @reference.read
; What a variable holds, where a pattern says it: `%User{} = user`, `user = %User{}`, and
; the exception a `rescue` names.
(binary_operator
  left: (map (struct (_) @binding.type (#match? @binding.type "^(__MODULE__|[A-Z])")))
  operator: "="
  right: (identifier) @binding)
(binary_operator
  left: (identifier) @binding
  operator: "="
  right: (map (struct (_) @binding.type (#match? @binding.type "^(__MODULE__|[A-Z])"))))
(binary_operator
  left: (identifier) @binding
  operator: "in"
  right: [(alias) @binding.type (list . (alias) @binding.type .)])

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
; wherever the defimpl sits (absolute, not under an enclosing defmodule). It answers for
; the protocol's f. A key has the blank or the end of the line behind it in its text.
(call
  target: (identifier) @_k (#eq? @_k "defimpl")
  (arguments
    . (alias) @qualifier.absolute @receiver.interface
    (keywords
      (pair key: (keyword) @_f (#match? @_f "^for:") value: (alias) @qualifier.absolute)))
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
    . (alias) @qualifier.absolute @receiver.interface
    (keywords
      (pair key: (keyword) @_f (#match? @_f "^for:") value: (list) @qualifier.targets)))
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
  (arguments . (alias) @qualifier.prefix @receiver.interface .)
  (do_block
    (call
      target: (identifier) @_d (#any-of? @_d "def" "defp")
      (arguments
        [
          (identifier) @name
          (call target: (identifier) @name)
          (binary_operator left: (call target: (identifier) @name) operator: "when")
        ])) @definition.function))

; SQL table names: Ecto `schema "users" do`.
(call
  target: (identifier) @_s (#eq? @_s "schema")
  (arguments . (string) @literal.sql_table)
  (do_block))

; `<<n::size(8)>>`, `<<rest::binary-size(n)-unit(2)>>`: how long a part is, and no call.
((binary_operator
  operator: "::"
  right: [
    (call target: (identifier) @reference.skip)
    (binary_operator (call target: (identifier) @reference.skip))
    (binary_operator (binary_operator (call target: (identifier) @reference.skip)))
    (binary_operator
      (binary_operator (binary_operator (call target: (identifier) @reference.skip))))
  ])
  (#any-of? @reference.skip "size" "unit"))

; A capture names the function it wraps: `&load/1`. `&Repo.get/1` is a remote
; call to tags.scm.
(unary_operator
  operator: "&"
  operand: (binary_operator
    left: (identifier) @name
    operator: "/"
    right: (integer))) @reference.call

; `~m(1 usd)` calls `sigil_m` (extraction puts the first half before the name).
(sigil (sigil_name) @name) @reference.call

; `exit({:noproc, {__MODULE__, :call, [x]}})` says what was called, and calls nothing.
(call
  target: (identifier) @_x (#eq? @_x "exit")
  (arguments (tuple (tuple . (_) . (atom) @reference.skip . (list) .))))

; `__MODULE__.load(1)` and `&__MODULE__.load/1` call this module's own. `{Shop, :load, [1]}`
; names a module, its function and the arguments, and so do they for what is known to take
; the three: of `GenServer.start_link(Shop, :load, [])` the atom is an argument, and of
; `Process.send(Shop, :load, [])` a message.
(call
  target: (dot
    left: [(identifier) (dot left: (identifier) right: (alias))] @_m
      (#match? @_m "^__MODULE__(\\.|$)")
    right: (identifier) @name)) @reference.call
(([
  (call
    target: [(identifier) (dot)] @_f
      (#match? @_f "^(apply|spawn(_link|_monitor)?|Process\\.spawn|(Task|Task\\.Supervisor|Agent|Node)\\.[a-z_]+|:(timer|rpc|erpc|proc_lib)\\.[a-z_]+)$")
    (arguments [(alias) (identifier)] @qualifier . (atom) @name . (list))) @reference.call
  (tuple . [(alias) (identifier)] @qualifier . (atom) @name . (list) .) @reference.call
  (call
    target: (identifier) @_k (#eq? @_k "apply")
    (arguments . [(alias) (identifier)] @qualifier . (atom) @name . (_) .)) @reference.call
  ])
  (#match? @qualifier "^(__MODULE__$|[A-Z])")
  (#strip! @name "^:"))

; Modules named as values: the struct `%User{}`, an argument (`plug Auth`,
; `Repo.get(User, id)`) and `@behaviour Pricer`. The directives and definitions
; that name a module have their own facts.
(struct (alias) @name) @reference.type
(call
  target: (identifier) @_k
    (#not-any-of? @_k "alias" "import" "require" "use" "defmodule" "defprotocol" "defimpl")
  (arguments (alias) @name)) @reference.type
(call target: (dot) (arguments (alias) @name)) @reference.type
; `defimpl Shop, for: Till`, `for: [Till, Desk]`: the modules that it gives the protocol.
(call
  target: (identifier) @_k (#eq? @_k "defimpl")
  (arguments
    (keywords
      (pair
        key: (keyword) @_f (#match? @_f "^for:")
        value: [(alias) @name (list (alias) @name)])))) @reference.type
; The module a function is called of: `Till.open(1)`, `Desk.Till.open(1)`, `&Till.open/1`.
(call target: (dot left: (alias) @name right: (identifier))) @reference.read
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

; `def a <~> b`, `def a <~> b when is_list(a)`: an operator. `x <~> y` is no use of it here.
((call
  target: (identifier) @_k
  (arguments . [
    (binary_operator operator: _ @name @definition.implicit)
    (binary_operator
      left: (binary_operator operator: _ @name @definition.implicit)
      operator: "when")]))
  @definition.function
  (#any-of? @_k "def" "defp" "defdelegate")
  (#not-any-of? @name "when" "\\\\"))
((call
  target: (identifier) @_k
  (arguments . [
    (binary_operator operator: _ @name @definition.implicit)
    (binary_operator
      left: (binary_operator operator: _ @name @definition.implicit)
      operator: "when")]))
  @definition.macro
  (#any-of? @_k "defmacro" "defmacrop")
  (#not-any-of? @name "when" "\\\\"))

; `use Shop.Till` runs it.
(call
  target: (identifier) @_k
  (arguments . (call target: (identifier) @definition.implicit))
  (#eq? @_k "defmacro")
  (#eq? @definition.implicit "__using__"))
