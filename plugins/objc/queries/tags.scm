; Authored here: tree-sitter-grammars/tree-sitter-objc ships no tags.scm.
; A method is named by the first keyword of its selector (`addLine` for
; -addLine:quantity:), in definitions and in message sends alike. An
; @interface, its categories and the @implementation each define the class.

(class_interface . (identifier) @name) @definition.class
(class_implementation . (identifier) @name) @definition.class
(protocol_declaration . (identifier) @name) @definition.interface

(method_declaration (method_type) . (identifier) @name) @definition.method
(method_definition (method_type) . (identifier) @name) @definition.method

(property_declaration
  (struct_declaration
    (struct_declarator
      [
        (identifier) @name
        (pointer_declarator declarator: (identifier) @name)
      ]))) @definition.field

(function_definition
  declarator: (function_declarator declarator: (identifier) @name)) @definition.function
(function_definition
  declarator: (pointer_declarator
    declarator: (function_declarator declarator: (identifier) @name))) @definition.function

; The C part, as plugins/c/queries/tags.scm: a struct is a struct and an enum an enum,
; whether the tag or a `typedef` names it.
(struct_specifier name: (type_identifier) @name body: (_)) @definition.struct
(union_specifier name: (type_identifier) @name body: (_)) @definition.struct
(enum_specifier name: (type_identifier) @name body: (_)) @definition.enum
(type_definition
  type: [
    (primitive_type) (sized_type_specifier) (type_identifier) (macro_type_specifier)
    (struct_specifier !body) (union_specifier !body) (enum_specifier !body)]
  declarator: (type_identifier) @name) @definition.type
((type_definition
  type: [
    (struct_specifier name: (type_identifier) @_tag body: (_))
    (union_specifier name: (type_identifier) @_tag body: (_))
    (enum_specifier name: (type_identifier) @_tag body: (_))]
  declarator: (type_identifier) @name) @definition.type
  (#not-eq? @name @_tag))
(type_definition
  type: [(struct_specifier !name body: (_)) (union_specifier !name body: (_))]
  declarator: (type_identifier) @name) @definition.struct
(type_definition
  type: (enum_specifier !name body: (_))
  declarator: (type_identifier) @name) @definition.enum
(enumerator name: (identifier) @name) @definition.enum_member

(class_interface superclass: (identifier) @name) @reference.inherit

(call_expression function: (identifier) @name) @reference.call
(message_expression receiver: (_) . method: (identifier) @name) @reference.call
