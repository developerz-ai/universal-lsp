; Scopes and local bindings for Elixir: a clause's parameters and the
; variables a match binds are locals.

[
  (source)
  (do_block)
  (anonymous_function)
  (stab_clause)
] @local.scope
; `else` sees nothing of what `do` binds.
[(else_block) (rescue_block) (catch_block) (after_block)] @local.scope @local.outside

; A function clause is a scope from its head, and sees no variable around it.
(call
  target: (identifier) @_k (#any-of? @_k "def" "defp" "defmacro" "defmacrop")) @local.scope.closed
; What `for` and `with` bind is theirs, and `quote do: unquote(x)` reads the `x` around it.
(call
  target: (identifier) @_k (#any-of? @_k "for" "with" "quote")) @local.scope

; def f(a, %{b: b} = options): the names in the head's arguments.
(call
  target: (identifier) @_k (#any-of? @_k "def" "defp" "defmacro" "defmacrop")
  (arguments
    [
      (call (arguments) @local.pattern)
      (binary_operator left: (call (arguments) @local.pattern) operator: "when")
    ]))
; fn a, {b, _} when a > b -> ... end, and a clause of `case`
(stab_clause left: [
  (arguments) @local.pattern
  (binary_operator left: (arguments) @local.pattern operator: "when")])
; {:ok, x} = ...: the right side is read first, and every match binds anew.
(binary_operator left: (_) @local.pattern operator: ["=" "<-"]) @local.after
; A clause of `cond` has a condition where the others have a pattern.
(call
  target: (identifier) @_k (#eq? @_k "cond")
  (do_block (stab_clause left: (_) @local.pinned)))
; `^x`, `x \\ default`, `x::size(n)` read what is there.
(unary_operator operator: "^" operand: (_) @local.pinned)
(binary_operator operator: "\\\\" right: (_) @local.pinned)
(binary_operator operator: "::" right: (_) @local.pinned)
; `for kind <- all do def kind?(unquote(kind)), do: true end`: written where the function
; is made.
(call
  target: (identifier) @_k (#any-of? @_k "unquote" "unquote_splicing")
  (arguments) @local.pinned @local.outside)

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
; `def total do`, `@limit`.
(call
  target: (identifier) @_k (#any-of? @_k "def" "defp" "defmacro" "defmacrop")
  (arguments . (identifier) @local.member))
(unary_operator operator: "@" operand: (identifier) @local.member)
