; From elixir-lang/tree-sitter-elixir (Apache-2.0, grammar-elixir in third_party/manifest.json): queries/tags.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Adapted: protocols are interfaces, macros and guards are macros, defimpl
; references the protocol it implements, and the definition keywords are
; excluded from calls by predicate (upstream relies on pattern order).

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
  (arguments . (alias) @name)
  (#eq? @_k "defimpl")) @reference.implementation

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
; forms and the definition keywords are not calls.
(call
  target: (dot
    right: (identifier) @name)) @reference.call

(call
  target: (identifier) @name
  (#not-any-of? @name "def" "defp" "defdelegate" "defguard" "defguardp" "defmacro" "defmacrop" "defn" "defnp" "defmodule" "defprotocol" "defimpl" "defstruct" "defexception" "defoverridable" "alias" "case" "cond" "else" "for" "if" "import" "quote" "raise" "receive" "require" "reraise" "super" "throw" "try" "unless" "unquote" "unquote_splicing" "use" "with"
    ; reserved module attributes (@doc "..." parses as a call to doc)
    "moduledoc" "doc" "typedoc" "spec" "type" "typep" "opaque" "callback" "macrocallback" "optional_callbacks" "impl" "behaviour" "derive" "enforce_keys" "deprecated" "since" "dialyzer" "compile" "before_compile" "after_compile" "on_load" "on_definition" "external_resource" "vsn" "tag" "moduletag" "describetag")) @reference.call

(binary_operator
  operator: "|>"
  right: (identifier) @name) @reference.call
