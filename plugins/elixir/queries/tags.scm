; From elixir-lang/tree-sitter-elixir (Apache-2.0, grammar-elixir in third_party/manifest.json): queries/tags.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Adapted: protocols are interfaces, macros and guards are macros, defimpl
; references the protocol it implements, which is the module's around it where no
; `for:` names another, and the definition keywords are excluded from calls by
; predicate (upstream relies on pattern order).

; Modules and protocols.
(call
  target: (identifier) @_k
  (arguments (alias) @name)
  (#eq? @_k "defmodule")) @definition.module

(call
  target: (identifier) @_k
  (arguments (alias) @name)
  (#eq? @_k "defprotocol")) @definition.interface

(call
  target: (identifier) @_k
  (arguments . (alias) @name .)
  (#eq? @_k "defimpl")) @reference.implementation
; `defimpl P, do: (...)` is one without a `for:` as well.
(call
  target: (identifier) @_k
  (arguments . (alias) @name (keywords . (pair key: (keyword) @_do) .))
  (#eq? @_k "defimpl")
  (#match? @_do "^do:")) @reference.implementation
(call
  target: (identifier) @_k
  (arguments . (alias) @name (keywords (pair key: (keyword) @_for)))
  (#eq? @_k "defimpl")
  (#match? @_for "^for:")) @reference.type

; Functions: a zero-arity head, a regular clause, a clause with a guard.
(call
  target: (identifier) @_k
  (arguments
    [
      (identifier) @name
      (call target: (identifier) @name)
      (binary_operator
        left: (call target: (identifier) @name)
        operator: "when")
    ])
  (#any-of? @_k "def" "defp" "defdelegate" "defn" "defnp")) @definition.function

(call
  target: (identifier) @_k
  (arguments
    [
      (identifier) @name
      (call target: (identifier) @name)
      (binary_operator
        left: (call target: (identifier) @name)
        operator: "when")
    ])
  (#any-of? @_k "defmacro" "defmacrop" "defguard" "defguardp")) @definition.macro

; Module attributes: @name value defines a compile-time constant, @name reads it.
(unary_operator
  operator: "@"
  operand: (call
    target: (identifier) @name
    (#not-any-of? @name "moduledoc" "doc" "typedoc" "spec" "type" "typep" "opaque" "callback" "macrocallback" "optional_callbacks" "impl" "behaviour" "derive" "enforce_keys" "deprecated" "since" "dialyzer" "compile" "before_compile" "after_compile" "on_load" "on_definition" "external_resource" "vsn" "tag" "moduletag" "describetag"))) @definition.constant

(unary_operator
  operator: "@"
  operand: (identifier) @name) @reference.read

; Calls: remote (Mod.fun), local, and piped into a bare name. Kernel special
; forms and the definition keywords are not calls. `user.name` with no
; parentheses on a variable is a map field, not a call: a remote call has
; arguments or a module on its left.
(call
  target: (dot
    right: (identifier) @name)
  (arguments)) @reference.call
(call
  target: (dot
    left: (alias)
    right: (identifier) @name)) @reference.call
(call
  target: (dot
    left: (atom)
    right: (identifier) @name)) @reference.call

(call
  target: (identifier) @name
  (#not-any-of? @name "def" "defp" "defdelegate" "defguard" "defguardp" "defmacro" "defmacrop" "defn" "defnp" "defmodule" "defprotocol" "defimpl" "defstruct" "defexception" "defoverridable" "alias" "case" "cond" "else" "for" "if" "import" "quote" "raise" "receive" "require" "reraise" "super" "throw" "try" "unless" "unquote" "unquote_splicing" "use" "with"
    ; ExUnit's describe/test/setup blocks, matched below when they are calls
    "describe" "test" "setup" "setup_all"
    ; reserved module attributes (@doc "..." parses as a call to doc)
    "moduledoc" "doc" "typedoc" "spec" "type" "typep" "opaque" "callback" "macrocallback" "optional_callbacks" "impl" "behaviour" "derive" "enforce_keys" "deprecated" "since" "dialyzer" "compile" "before_compile" "after_compile" "on_load" "on_definition" "external_resource" "vsn" "tag" "moduletag" "describetag")) @reference.call

; describe/test/setup are calls unless they are ExUnit's blocks: a block has
; a `do ... end` after its arguments (`describe "x" do`, `setup do`) or ends
; its arguments with a `do:` keyword (`test "x", do:`, `test "x", %{u: u}, do:`).
; `describe()`, `describe("invoice")` and `describe("a do: b")` are calls.
((call
  target: (identifier) @name (#any-of? @name "describe" "test" "setup" "setup_all")
  (arguments (_) @_last .) .) @reference.call
  (#not-match? @_last "^([a-z_][A-Za-z0-9_?!]*:\\s[^,]*,\\s*)*do:\\s"))
((call
  target: (identifier) @name (#any-of? @name "describe" "test" "setup" "setup_all")
  (arguments) @_args .) @reference.call
  (#match? @_args "^\\(\\s*\\)$"))

(binary_operator
  operator: "|>"
  right: (identifier) @name) @reference.call
