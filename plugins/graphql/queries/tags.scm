; Authored here: bkegley/tree-sitter-graphql ships no tags.scm.
; Object and input types are classes, interfaces are interfaces, enums,
; scalars and unions are types, operations and fragments are functions.
; A field selected in an operation is not a reference: which type it belongs
; to needs the schema.
(object_type_definition
  (name) @name) @definition.class

(input_object_type_definition
  (name) @name) @definition.class

(interface_type_definition
  (name) @name) @definition.interface

(enum_type_definition
  (name) @name) @definition.type

(scalar_type_definition
  (name) @name) @definition.type

(union_type_definition
  (name) @name) @definition.type

(directive_definition
  (name) @name) @definition.function

(field_definition
  (name) @name) @definition.field

(input_fields_definition
  (input_value_definition
    (name) @name) @definition.field)

(enum_value_definition
  (enum_value) @name) @definition.constant

(operation_definition
  (name) @name) @definition.function

(fragment_definition
  (fragment_name
    (name) @name)) @definition.function

(named_type
  (name) @name) @reference.type

(implements_interfaces
  (named_type
    (name) @name) @reference.implementation)

(fragment_spread
  (fragment_name
    (name) @name)) @reference.call
