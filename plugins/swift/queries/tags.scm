; From alex-pinkus/tree-sitter-swift (MIT, grammar-swift in third_party/manifest.json): queries/tags.scm.
; Rewritten against the vendored grammar pin: upstream tags a member with its
; enclosing type's node and uses @definition.property. Here each member is its
; own definition, a `class_declaration` is split by its keyword, an
; extension's members are qualified by the extended type, and calls and
; inheritance are references. Declarations inside a function body are locals
; and are left out.

(class_declaration
  declaration_kind: ["class" "actor"]
  name: (type_identifier) @name) @definition.class
(class_declaration
  declaration_kind: "struct"
  name: (type_identifier) @name) @definition.struct
(class_declaration
  declaration_kind: "enum"
  name: (type_identifier) @name) @definition.enum
(protocol_declaration
  name: (type_identifier) @name) @definition.interface
(typealias_declaration
  name: (type_identifier) @name) @definition.type
(enum_entry
  name: (simple_identifier) @name) @definition.enum_member

(source_file
  (function_declaration
    name: (simple_identifier) @name) @definition.function)
(class_body
  (function_declaration
    name: (simple_identifier) @name) @definition.method)
(enum_class_body
  (function_declaration
    name: (simple_identifier) @name) @definition.method)
(protocol_function_declaration
  name: (simple_identifier) @name) @definition.method
(init_declaration "init" @name) @definition.method
(deinit_declaration "deinit" @name) @definition.method
(subscript_declaration "subscript" @name) @definition.method

(source_file
  (property_declaration
    name: (pattern bound_identifier: (simple_identifier) @name)) @definition.variable)
(class_body
  (property_declaration
    name: (pattern bound_identifier: (simple_identifier) @name)) @definition.field)
(enum_class_body
  (property_declaration
    name: (pattern bound_identifier: (simple_identifier) @name)) @definition.field)

; `let limit = 8` of a file and `static let shared = Store()` of a type: one value,
; never assigned again.
(source_file
  (property_declaration
    (value_binding_pattern "let")
    name: (pattern bound_identifier: (simple_identifier) @name)) @definition.constant)
((property_declaration
  (modifiers (property_modifier) @_static)
  (value_binding_pattern "let")
  name: (pattern bound_identifier: (simple_identifier) @name)) @definition.constant
  (#eq? @_static "static"))

(protocol_property_declaration
  name: (pattern bound_identifier: (simple_identifier) @name)) @definition.field
(associatedtype_declaration
  name: (type_identifier) @name) @definition.type

; extension Order { func f() } defines Order.f, and `extension Outer.Inner`
; members are Outer.Inner's.
(class_declaration
  declaration_kind: "extension"
  name: (user_type . (type_identifier) @qualifier . (type_identifier)? @qualifier .)
  body: (class_body
    [
      (function_declaration name: (simple_identifier) @name)
      (init_declaration "init" @name)
    ] @definition.method))
(class_declaration
  declaration_kind: "extension"
  name: (user_type . (type_identifier) @qualifier . (type_identifier)? @qualifier .)
  body: (class_body
    (property_declaration
      name: (pattern bound_identifier: (simple_identifier) @name)) @definition.field))
(class_declaration
  declaration_kind: "extension"
  name: (user_type . (type_identifier) @qualifier . (type_identifier)? @qualifier .)
  body: (class_body
    (class_declaration
      declaration_kind: ["class" "actor"]
      name: (type_identifier) @name) @definition.class))
(class_declaration
  declaration_kind: "extension"
  name: (user_type . (type_identifier) @qualifier . (type_identifier)? @qualifier .)
  body: (class_body
    (class_declaration
      declaration_kind: "struct"
      name: (type_identifier) @name) @definition.struct))
(class_declaration
  declaration_kind: "extension"
  name: (user_type . (type_identifier) @qualifier . (type_identifier)? @qualifier .)
  body: (class_body
    (class_declaration
      declaration_kind: "enum"
      name: (type_identifier) @name) @definition.enum))
(class_declaration
  declaration_kind: "extension"
  name: (user_type . (type_identifier) @qualifier . (type_identifier)? @qualifier .)
  body: (class_body
    (typealias_declaration name: (type_identifier) @name) @definition.type))

; `: Base`, `: Store<Item>`, `: Outer.Base`.
(inheritance_specifier
  inherits_from: (user_type
    (type_identifier) @name . (type_arguments)? .)) @reference.inherit
; `extension Order: Pricer`: Order is the one that conforms.
(class_declaration
  declaration_kind: "extension"
  name: (user_type . (type_identifier) @qualifier . (type_identifier)? @qualifier .)
  (inheritance_specifier
    inherits_from: (user_type
      (type_identifier) @name . (type_arguments)? .)) @reference.inherit)

; Order(customer: "ada") constructs and f() calls read the same; both are
; calls. The "(" keeps subscripts (`env["X"]`, the same node) out; a trailing
; closure alone (`queue.async { ... }`) is a call too.
(call_expression
  .
  (simple_identifier) @name
  (call_suffix [(value_arguments "(") (lambda_literal)])) @reference.call
(call_expression
  .
  (navigation_expression
    suffix: (navigation_suffix suffix: (simple_identifier) @name (#not-eq? @name "init")))
  (call_suffix [(value_arguments "(") (lambda_literal)])) @reference.call
; `super.init()`, `Order.init(id: 1)`. `self.init()` is left out: it runs
; another initializer of this type, which one is not known, and often one the
; compiler wrote.
(call_expression
  .
  (navigation_expression
    target: [(super_expression) (simple_identifier)]
    suffix: (navigation_suffix suffix: (simple_identifier) @name (#eq? @name "init")))
  (call_suffix (value_arguments "("))) @reference.call
; `Repo<User>()`.
(constructor_expression
  constructed_type: (user_type
    (type_identifier) @name . (type_arguments)? .)) @reference.instantiate

; Types in annotations (`order: Order`), attributes, and plain writes.
; A qualified type (`a.b.Shape`) is a reference to its last name only.
(user_type (type_identifier) @name .) @reference.type
(user_type (type_identifier) @name . (type_arguments)) @reference.type
(attribute (user_type (type_identifier) @name)) @reference.decorate
(assignment
  target: (directly_assignable_expression
    (simple_identifier) @name (#not-eq? @name "_"))) @reference.write
; `count = 2` with a parameter or local `count` around it writes that, not an outer `count`.
(assignment target: (directly_assignable_expression (simple_identifier) @reference.local))
; `lines[0] = l`, `cube[0][1][2] = l`: an element of a value is the value's (facts.scm).
((call_expression
   . (simple_identifier) @name
   . (call_suffix (value_arguments "[")) .) @reference.write
  (#has-ancestor-through? @reference.write call_expression directly_assignable_expression))
((call_expression
   . (simple_identifier) @reference.local
   . (call_suffix (value_arguments "[")) .) @_subscript
  (#has-ancestor-through? @_subscript call_expression directly_assignable_expression))
(assignment
  target: (directly_assignable_expression
    (navigation_expression
      target: (self_expression)
      suffix: (navigation_suffix suffix: (simple_identifier) @name)))) @reference.write
