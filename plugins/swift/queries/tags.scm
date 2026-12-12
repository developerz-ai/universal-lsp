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
  declaration_kind: ["struct" "enum"]
  name: (type_identifier) @name) @definition.type
(protocol_declaration
  name: (type_identifier) @name) @definition.interface
(typealias_declaration
  name: (type_identifier) @name) @definition.type
(enum_entry
  name: (simple_identifier) @name) @definition.constant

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

(source_file
  (property_declaration
    name: (pattern bound_identifier: (simple_identifier) @name)) @definition.variable)
(class_body
  (property_declaration
    name: (pattern bound_identifier: (simple_identifier) @name)) @definition.field)
(enum_class_body
  (property_declaration
    name: (pattern bound_identifier: (simple_identifier) @name)) @definition.field)

; extension Order { func f() } defines Order.f.
(class_declaration
  declaration_kind: "extension"
  name: (user_type . (type_identifier) @qualifier .)
  body: (class_body
    (function_declaration
      name: (simple_identifier) @name) @definition.method))
(class_declaration
  declaration_kind: "extension"
  name: (user_type . (type_identifier) @qualifier .)
  body: (class_body
    (property_declaration
      name: (pattern bound_identifier: (simple_identifier) @name)) @definition.field))

(inheritance_specifier
  inherits_from: (user_type . (type_identifier) @name .)) @reference.inherit

; Order(customer: "ada") constructs and f() calls read the same; both are
; calls. The "(" keeps subscripts (`env["X"]`, the same node) out; a call
; taking only a trailing closure is left out with them.
(call_expression
  .
  (simple_identifier) @name
  (call_suffix (value_arguments "("))) @reference.call
(call_expression
  .
  (navigation_expression
    suffix: (navigation_suffix suffix: (simple_identifier) @name))
  (call_suffix (value_arguments "("))) @reference.call

; Types in annotations (`order: Order`), attributes, and plain writes.
; A qualified type (`a.b.Shape`) is a reference to its last name only.
(user_type (type_identifier) @name .) @reference.type
(user_type (type_identifier) @name . (type_arguments)) @reference.type
(attribute (user_type (type_identifier) @name)) @reference.decorate
(assignment
  target: (directly_assignable_expression
    (simple_identifier) @name (#not-eq? @name "_"))) @reference.write
(assignment
  target: (directly_assignable_expression
    (navigation_expression
      target: (self_expression)
      suffix: (navigation_suffix suffix: (simple_identifier) @name)))) @reference.write
