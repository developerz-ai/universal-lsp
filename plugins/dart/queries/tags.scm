; From UserNobody14/tree-sitter-dart (MIT, grammar-dart in third_party/manifest.json): queries/tags.scm.
; Rewritten against the vendored grammar pin: upstream uses kinds outside the
; engine's vocabulary (mixin, extension, enum), nameless method patterns, and
; reference patterns that tag any identifier. The grammar is flat: a body is
; the sibling after its signature, and a call is an identifier followed by an
; argument selector, so a definition spans its signature and a call reference
; is the callee identifier itself.

(class_definition
  name: (identifier) @name) @definition.class
(mixin_declaration
  (mixin)
  .
  (identifier) @name) @definition.class
; `extension StoreX on Store { void shout() {} }`: its members are StoreX's
; (`StoreX(s).shout()`), called on a Store. An unnamed one owns nothing.
(extension_declaration
  name: (identifier) @name) @definition.class
(enum_declaration
  name: (identifier) @name) @definition.enum
(enum_constant
  name: (identifier) @name) @definition.enum_member
; typedef Lines = List<Line>; and the older typedef int Compare(int a, int b);
(type_alias
  .
  (type_identifier) @name
  .
  ["=" (type_parameters)]) @definition.type
(type_alias
  (type_identifier) @name
  .
  (formal_parameter_list)) @definition.type

(program
  (function_signature
    name: (identifier) @name) @definition.function)

(method_signature
  [
    (function_signature name: (identifier) @name)
    (getter_signature name: (identifier) @name)
    (setter_signature name: (identifier) @name)
    (constructor_signature name: (identifier) @name . (formal_parameter_list))
    (factory_constructor_signature (identifier) @name . (formal_parameter_list))
  ]) @definition.method
(declaration
  [
    (function_signature name: (identifier) @name)
    (getter_signature name: (identifier) @name)
    (setter_signature name: (identifier) @name)
    (constructor_signature name: (identifier) @name . (formal_parameter_list))
  ]) @definition.method

; `bool operator ==(Object other)`, with a body and without: named by the sign, as in C#.
(method_signature
  (operator_signature
    ["~" "[]" "[]=" (binary_operator)] @name @definition.implicit)) @definition.method
(declaration
  (operator_signature
    ["~" "[]" "[]=" (binary_operator)] @name @definition.implicit)) @definition.method

(class_body
  (declaration
    [
      (initialized_identifier_list (initialized_identifier . (identifier) @name))
      (static_final_declaration_list (static_final_declaration . (identifier) @name))
    ]) @definition.field)

(program
  (static_final_declaration_list
    (static_final_declaration . (identifier) @name) @definition.constant))
(program
  (initialized_identifier_list
    (initialized_identifier . (identifier) @name) @definition.variable))

(superclass (type_identifier) @name) @reference.inherit
(mixins (type_identifier) @name) @reference.inherit
(interfaces (type_identifier) @name) @reference.implementation

(new_expression
  (type_identifier) @name) @reference.instantiate

; `: super(1)`, `: this(1)`: a constructor of the base, or of the class itself.
(initializer_list_entry (super) @name . (arguments)) @reference.call
(redirection (this) @name . (arguments)) @reference.call

; f(x) and a.f(x): the callee is the identifier right before the arguments.
((identifier) @name @reference.call
  .
  (selector (argument_part)))
((selector
  [
    (unconditional_assignable_selector (identifier) @name @reference.call)
    (conditional_assignable_selector (identifier) @name @reference.call)
  ])
  .
  (selector (argument_part)))
; super.f(x): the name stands beside `super`, in no selector.
((super)
  .
  (unconditional_assignable_selector (identifier) @name @reference.call)
  .
  (selector (argument_part)))
