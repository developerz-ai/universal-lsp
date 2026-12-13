; From tree-sitter/tree-sitter-ruby (MIT, grammar-ruby in third_party/manifest.json): ruby/queries/tags.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Changed: the name inside a setter is no call, and a constant is never a method
; (Ruby keeps the two apart: `GET` and `def GET` are different names).

; Method definitions

(
  (comment)* @doc
  .
  [
    (method
      name: (_) @name) @definition.method
    (singleton_method
      name: (_) @name) @definition.method
  ]
  (#strip! @doc "^#\\s*")
  (#select-adjacent! @doc @definition.method)
)

((alias
  name: (_) @name) @definition.method
  (#strip! @name "^:"))

; Class definitions

(
  (comment)* @doc
  .
  [
    (class
      name: [
        (constant) @name
        (scope_resolution
          name: (_) @name)
      ]) @definition.class
    (singleton_class
      value: [
        (constant) @name
        (scope_resolution
          name: (_) @name)
      ]) @definition.class
  ]
  (#strip! @doc "^#\\s*")
  (#select-adjacent! @doc @definition.class)
)

; Module definitions

(
  (module
    name: [
      (constant) @name
      (scope_resolution
        name: (_) @name)
    ]) @definition.module
)

; Calls

; `Integer("3")` is a call by a constant's name.
(call method: [(identifier) (constant)] @name) @reference.call

(
  (identifier) @name @reference.call
  (#is-not? local)
  (#not-any-of? @name "lambda" "load" "require" "require_relative")
)

(constant) @name @reference.constant
