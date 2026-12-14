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

; A name used as a value: never a call's or a field's (`user.name`).
[
  (arguments (identifier) @local.reference)
  (binary_operator (identifier) @local.reference)
  (unary_operator (identifier) @local.reference)
  (dot left: (identifier) @local.reference)
  (access_call (identifier) @local.reference)
  (pair value: (identifier) @local.reference)
  (list (identifier) @local.reference)
  (tuple (identifier) @local.reference)
  (bitstring (identifier) @local.reference)
  (map_content (identifier) @local.reference)
  (struct (identifier) @local.reference)
  (interpolation (identifier) @local.reference)
  (block (identifier) @local.reference)
  (body (identifier) @local.reference)
  (do_block (identifier) @local.reference)
  (else_block (identifier) @local.reference)
  (after_block (identifier) @local.reference)
  (rescue_block (identifier) @local.reference)
  (catch_block (identifier) @local.reference)
  (source (identifier) @local.reference)
]
