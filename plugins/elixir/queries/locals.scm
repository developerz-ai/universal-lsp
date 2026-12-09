; Scopes and local bindings for Elixir: a clause's parameters and the
; variables a match binds are locals.

[
  (source)
  (do_block)
  (anonymous_function)
  (stab_clause)
] @local.scope

; A function clause is a scope from its head: its parameters are its own.
(call
  target: (identifier) @_k (#any-of? @_k "def" "defp" "defmacro" "defmacrop")) @local.scope

; def f(a, b): the head's arguments.
(call
  target: (identifier) @_k (#any-of? @_k "def" "defp" "defmacro" "defmacrop")
  (arguments
    [
      (call (arguments (identifier) @local.definition))
      (binary_operator left: (call (arguments (identifier) @local.definition)) operator: "when")
    ]))
; fn a, b -> ... end
(stab_clause left: (arguments (identifier) @local.definition))
; x = ...
(binary_operator left: (identifier) @local.definition operator: "=")

(identifier) @local.reference
