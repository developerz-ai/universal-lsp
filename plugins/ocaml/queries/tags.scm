; From tree-sitter/tree-sitter-ocaml (MIT, grammar-ocaml in third_party/manifest.json): queries/tags.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Adapted to the engine's vocabulary: a variant is an enum and its constructors the
; members, a record is a struct, exceptions are types, operator definitions are functions, module-level values
; are constants. Dropped: polymorphic variant tags (no single definition) and
; every built-in operator use as a call.

; Modules
;--------

(
  (comment)? @doc .
  (module_definition
    (module_binding (module_name) @name) @definition.module
  )
  (#strip! @doc "^\\(\\*+\\s*|\\s*\\*+\\)$")
)

(module_path (module_name) @name) @reference.read
(extended_module_path (module_name) @name) @reference.read

(
  (comment)? @doc .
  (module_type_definition (module_type_name) @name) @definition.interface
  (#strip! @doc "^\\(\\*+\\s*|\\s*\\*+\\)$")
)

(module_type_path (module_type_name) @name) @reference.implementation


; Classes
;--------

(
  (comment)? @doc .
  [
    (class_definition
      (class_binding (class_name) @name) @definition.class
    )
    (class_type_definition
      (class_type_binding (class_type_name) @name) @definition.class
    )
  ]
  (#strip! @doc "^\\(\\*+\\s*|\\s*\\*+\\)$")
)

[
  (class_path (class_name) @name)
  (class_type_path (class_type_name) @name)
] @reference.class

(
  (comment)? @doc .
  (method_definition (method_name) @name) @definition.method
  (#strip! @doc "^\\(\\*+\\s*|\\s*\\*+\\)$")
)

(method_invocation (method_name) @name) @reference.call


; Types
;------

(
  (comment)? @doc .
  (type_definition
    (type_binding
      name: [
        (type_constructor) @name
        (type_constructor_path (type_constructor) @name)
      ]
    ) @definition.type
  )
  (#strip! @doc "^\\(\\*+\\s*|\\s*\\*+\\)$")
)

(type_definition
  (type_binding
    name: [
      (type_constructor) @name
      (type_constructor_path (type_constructor) @name)
    ]
    body: (variant_declaration)) @definition.enum)
(type_definition
  (type_binding
    name: [
      (type_constructor) @name
      (type_constructor_path (type_constructor) @name)
    ]
    body: (record_declaration)) @definition.struct)

(type_constructor_path (type_constructor) @name) @reference.type

(exception_definition
  (constructor_declaration (constructor_name) @name)) @definition.type

(variant_declaration
  (constructor_declaration (constructor_name) @name) @definition.enum_member)

(constructor_path (constructor_name) @name) @reference.read

(field_declaration (field_name) @name) @definition.field

(field_path (field_name) @name) @reference.read


; Functions
;----------

(
  (comment)? @doc .
  (value_definition
    [
      (let_binding pattern: (value_name) @name (parameter))
      (let_binding
        pattern: (value_name) @name
        body: [(fun_expression) (function_expression)]
      )
    ] @definition.function
  )
  (#strip! @doc "^\\(\\*+\\s*|\\s*\\*+\\)$")
)

(
  (comment)? @doc .
  (external (value_name) @name) @definition.function
  (#strip! @doc "^\\(\\*+\\s*|\\s*\\*+\\)$")
)

(application_expression
  function: (value_path (value_name) @name)
) @reference.call

(infix_expression
  left: (value_path (value_name) @name)
  operator: (concat_operator) @reference.call
  (#eq? @reference.call "@@")
)

(infix_expression
  operator: (rel_operator) @reference.call
  right: (value_path (value_name) @name)
  (#eq? @reference.call "|>")
)


; Values
;-------

; let name = value / let name : t = value at module level; a body that is a
; function is the definition above.
(compilation_unit
  (value_definition
    (let_binding
      pattern: (value_name) @name
      .
      type: (_)?
      .
      body: (_) @_body) @definition.constant)
  (#not-match? @_body "^(fun|function)\\b"))

(structure
  (value_definition
    (let_binding
      pattern: (value_name) @name
      .
      type: (_)?
      .
      body: (_) @_body) @definition.constant)
  (#not-match? @_body "^(fun|function)\\b"))


; Operators
;----------

(
  (comment)? @doc .
  (value_definition
    [
      (let_binding pattern: (parenthesized_operator (_) @name) (parameter))
      (let_binding
        pattern: (parenthesized_operator (_) @name)
        body: [(fun_expression) (function_expression)]
      )
    ] @definition.function
  )
  (#strip! @doc "^\\(\\*+\\s*|\\s*\\*+\\)$")
)

(application_expression
  function: (value_path (parenthesized_operator (_) @name))
) @reference.call
